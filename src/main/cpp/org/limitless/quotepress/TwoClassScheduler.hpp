// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <vector>

#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/Polling.hpp"
#include "org/limitless/quotepress/Popularity.hpp"
#include "org/limitless/quotepress/RecentLargest.hpp"
#include "org/limitless/quotepress/RoundRobin.hpp"

namespace org::limitless::quotepress {

/**
 * Flows in two classes, each with a fixed share of the bandwidth. The first flows are weighted by their counts. The
 * others take turns: for flows that change all the time but are seldom counted, such as the books of warrants that a
 * market maker quotes. However many those are and however often they change, the weighted flows keep their share.
 *
 * Between the classes it is deficit round robin, with each class as a flow, and quantums of less than a message, so
 * that they alternate. What one class does not use, the other gets, and nothing is saved up or owed for that.
 *
 * @tparam Weighted DrrScheduler or WheelScheduler
 */
template<typename Weighted = DrrScheduler>
class TwoClassScheduler : public Polling<TwoClassScheduler<Weighted>>
{
    static_assert(
        !requires(Weighted scheduler) { scheduler.announce(0, 1.0); },
        "this scheduler must be told what messages cost before they are sent: use AllMessages");

  public:
    /**
     * @param weightedCount how many flows are weighted: from 0 on
     * @param evenCount how many take turns: from weightedCount on
     * @param weightedShare of the bandwidth, for the weighted flows while both classes have something waiting
     * @throws std::invalid_argument for a class without flows, a share that is not between 0.001 and 0.999 or unusable
     * settings
     */
    TwoClassScheduler(const std::size_t weightedCount, const std::size_t evenCount, const double weightedShare,
                      const Settings& settings = {}) :
      m_weighted(weightedCount, settings),
      m_even(evenCount),
      m_first(static_cast<Key>(weightedCount)),
      m_quantums{ weightedShare, 1.0 - weightedShare },
      m_largest(roundsFor(weightedShare))
    {}

    /**
     * To be called when a flow has something to send. If it waits already, it keeps its place.
     *
     * @return whether it did not wait already
     */
    bool schedule(const Key key)
    {
        const bool isNew = isWeighted(key) ? m_weighted.schedule(key) : m_even.schedule(key - m_first);
        return isNew || this->onScheduledAgain(key);
    }

    /**
     * To be called when a flow has nothing to send after all. Nothing is charged. Not for the flow that front() gave,
     * between front() and pop(); poll() and fill() allow it.
     *
     * @return whether it waited
     */
    bool unschedule(const Key key)
    {
        if (!isWaiting(key))
        {
            return false;
        }
        if (this->onUnscheduled(key))
        {
            return true;
        }
        return isWeighted(key) ? m_weighted.unschedule(key) : m_even.unschedule(key - m_first);
    }

    /** The flow whose turn it is, or nothing if none waits. For when poll() and fill() do not suit. */
    [[nodiscard]] std::optional<Key> front()
    {
        const bool isWeightedWaiting = m_weighted.waiting() != 0;
        const bool isEvenWaiting = m_even.waiting() != 0;
        if (!isWeightedWaiting && !isEvenWaiting)
        {
            return std::nullopt;
        }
        m_isContested = isWeightedWaiting && isEvenWaiting;
        if (m_isContested)
        {
            while (!(m_deficits[m_class] > 0.0))
            {
                m_class = 1 - m_class;
                if (m_class == WEIGHTED)
                {
                    m_largest.startRound();
                }
                m_deficits[m_class] += m_quantums[m_class] * m_largest.value();
            }
        }
        else
        {
            m_class = isWeightedWaiting ? WEIGHTED : EVEN;
            m_deficits[1 - m_class] = std::min(m_deficits[1 - m_class], 0.0); // it saves nothing up
        }
        return m_class == WEIGHTED ? *m_weighted.front() : *m_even.front() + m_first;
    }

    /**
     * To be called when the flow that the last front() gave has sent. Once for each front() that gave one.
     *
     * @param cost what it took, relative to others; above 0
     */
    void pop(const double cost = 1.0)
    {
        m_largest.see(cost);
        if (m_isContested)
        {
            m_deficits[m_class] -= cost;
        }
        if (m_class == WEIGHTED)
        {
            m_weighted.pop(cost);
        }
        else
        {
            m_even.pop(cost);
        }
    }

    [[nodiscard]] bool isWaiting(const Key key) const
    {
        return (isWeighted(key) ? m_weighted.isWaiting(key) : m_even.isWaiting(key - m_first)) && !this->isLeaving(key);
    }

    /** How many flows wait. */
    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_weighted.waiting() + m_even.waiting() - this->leaving();
    }

    /** Makes a weighted flow more popular. One of the others, if it waits, goes before those that were not counted. */
    void count(const Key key, const double amount = 1.0)
    {
        if (isWeighted(key))
        {
            m_weighted.count(key, amount);
        }
        else
        {
            m_even.count(key - m_first, amount);
        }
    }

    [[nodiscard]] bool isRebalanceDue() const noexcept
    {
        return m_weighted.isRebalanceDue();
    }

    /** What waits keeps its place. */
    void rebalance()
    {
        m_weighted.rebalance();
    }

    /** Gives the weighted flows these weights from now on, in place of the counts: see Popularity::setWeights(). */
    void setWeights(const std::vector<double>& weights)
    {
        m_weighted.setWeights(weights);
    }

    /** Lets the counts so far weigh less: see Popularity::fade(). */
    void fade(const double factor)
    {
        m_weighted.fade(factor);
    }

    /** Of the weighted flows only. */
    [[nodiscard]] const Popularity& popularity() const noexcept
    {
        return m_weighted.popularity();
    }

  private:
    static constexpr std::size_t WEIGHTED = 0;
    static constexpr std::size_t EVEN = 1;

    /** In how many turns the class with the smaller share can pay for the most costly message. */
    [[nodiscard]] static std::uint32_t roundsFor(const double weightedShare)
    {
        if (!(weightedShare >= 0.001 && weightedShare <= 0.999))
        {
            throw std::invalid_argument("the share must be from 0.001 to 0.999");
        }
        return static_cast<std::uint32_t>(std::ceil(1.0 / std::min(weightedShare, 1.0 - weightedShare)));
    }

    [[nodiscard]] bool isWeighted(const Key key) const noexcept
    {
        return key < m_first;
    }

    Weighted m_weighted;
    RoundRobin m_even;
    Key m_first;                        // of those that take turns
    std::array<double, 2> m_quantums;   // of each class, in units of the largest cost of late
    std::array<double, 2> m_deficits{}; // the deficit counters: what a class may still send; below 0 what it owes
    RecentLargest m_largest;            // cost
    std::size_t m_class = EVEN;         // whose turn it is
    bool m_isContested = false;         // whether both had something waiting at the last front()
};

} // namespace org::limitless::quotepress
