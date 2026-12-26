// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <limits>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/FlowClass.hpp"
#include "org/limitless/quotepress/Polling.hpp"
#include "org/limitless/quotepress/Popularity.hpp"
#include "org/limitless/quotepress/RecentLargest.hpp"
#include "org/limitless/quotepress/RoundRobin.hpp"

namespace org::limitless::quotepress {

/**
 * Flows in one or more classes, each with a share of the bandwidth. In a class, the flows are weighted or take turns.
 * However many flows a class has and however often they change, the others keep their shares. What a class does not
 * use, the others get, in proportion to theirs.
 *
 * The keys are numbered through the classes: with 1,000 flows in the first and 60,000 in the second, those of the
 * second are from 1,000 to 60,999.
 *
 * Between the classes it is deficit round robin, with each class as a flow, and quantums of less than a message, so
 * that they alternate. What one class does not use is not saved up or owed.
 *
 * @tparam Weighted DrrScheduler or WheelScheduler, for the classes that are weighted
 */
template<typename Weighted = DrrScheduler>
class Scheduler : public Polling<Scheduler<Weighted>>
{
    static_assert(
        !requires(Weighted scheduler) { scheduler.announce(0, 1.0); },
        "this scheduler must be told what messages cost before they are sent: use AllMessages");

  public:
    /**
     * @param classes with all flows that there will be
     * @param others what else the weighted scheduler takes, such as the rounds of DrrScheduler
     * @throws std::invalid_argument for no flows, a share that is not above 0 or is less than a thousandth of all, or
     *                               unusable settings
     */
    template<typename... Others>
    explicit Scheduler(const std::vector<FlowClass>& classes, const Others&... others) : m_largest(roundsFor(classes))
    {
        const double all = sumOfShares(classes);
        std::size_t end = 0;
        m_classes.reserve(classes.size());
        for (const auto& [flows, share, isWeighted, settings] : classes)
        {
            const std::size_t first = end;
            if (flows >= std::numeric_limits<Key>::max() - first)
            {
                throw std::invalid_argument("there must be fewer than 2^32 - 1 flows");
            }
            end += flows;
            m_classes.push_back({ .first = static_cast<Key>(first),
                                  .end = static_cast<Key>(end),
                                  .index = isWeighted ? m_weighted.size() : m_even.size(),
                                  .isWeighted = isWeighted,
                                  .quantum = share / all });
            if (flows != 0 && isWeighted)
            {
                m_weighted.emplace_back(flows, settings, others...);
            }
            else if (flows != 0)
            {
                m_even.emplace_back(flows);
            }
        }
        m_class = m_classes.size() - 1;
    }

    /** The same for classes in braces, which GCC 11 cannot tell from a copy of a scheduler if there is only one. */
    template<typename... Others>
    explicit Scheduler(const std::initializer_list<FlowClass> classes, const Others&... others) :
      Scheduler(std::vector<FlowClass>(classes), others...)
    {}

    /**
     * To be called when a flow has something to send. If it waits already, it keeps its place.
     *
     * @return whether it did not wait already
     */
    bool schedule(const Key key)
    {
        Class& of = classOf(key);
        if (!in(of, [&](auto& scheduler) { return scheduler.schedule(key - of.first); }))
        {
            return this->onScheduledAgain(key);
        }
        m_waitingClasses += of.waiting++ == 0 ? 1 : 0;
        ++m_waiting;
        return true;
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
        Class& of = classOf(key);
        in(of, [&](auto& scheduler) { return scheduler.unschedule(key - of.first); });
        leave(of);
        return true;
    }

    /** The flow whose turn it is, or nothing if none waits. For when poll() and fill() do not suit. */
    [[nodiscard]] std::optional<Key> front()
    {
        assert(!this->isSending() && "a callback must not call poll(), fill(), front() or pop()");
        if (m_waiting == 0)
        {
            return std::nullopt;
        }
        if (m_waitingClasses != m_classes.size())
        {
            for (Class& each : m_classes)
            {
                each.deficit = each.waiting == 0 ? std::min(each.deficit, 0.0) : each.deficit; // it saves nothing up
            }
        }
        m_isContested = m_waitingClasses > 1;
        while (m_classes[m_class].waiting == 0 || (m_isContested && !(m_classes[m_class].deficit > 0.0)))
        {
            m_class = m_class + 1 == m_classes.size() ? 0 : m_class + 1;
            if (!m_isContested)
            {
                continue;
            }
            if (m_class == 0)
            {
                m_largest.startRound();
            }
            Class& next = m_classes[m_class];
            if (next.waiting != 0)
            {
                next.deficit += next.quantum * m_largest.value();
            }
        }
        const Class& of = m_classes[m_class];
        return in(of, [&](auto& scheduler) { return *scheduler.front() + of.first; });
    }

    /**
     * To be called when the flow that the last front() gave has sent. Once for each front() that gave one.
     *
     * @param cost what it took, relative to others; above 0
     */
    void pop(const double cost = 1.0)
    {
        m_largest.see(cost);
        Class& of = m_classes[m_class];
        of.deficit -= m_isContested ? cost : 0.0;
        in(of, [&](auto& scheduler) { scheduler.pop(cost); });
        leave(of);
    }

    [[nodiscard]] bool isWaiting(const Key key) const
    {
        const Class& of = classOf(key);
        return in(of, [&](const auto& scheduler) { return scheduler.isWaiting(key - of.first); }) &&
               !this->isLeaving(key);
    }

    /** How many flows wait. */
    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_waiting - this->leaving();
    }

    /**
     * Makes a weighted flow more popular. One that takes turns, if it waits, goes before those of its class that were
     * not counted.
     */
    void count(const Key key, const double amount = 1.0)
    {
        const Class& of = classOf(key);
        in(of, [&](auto& scheduler) { scheduler.count(key - of.first, amount); });
    }

    /** Whether it is for any class. */
    [[nodiscard]] bool isRebalanceDue() const noexcept
    {
        return std::ranges::any_of(m_weighted, [](const Weighted& each) { return each.isRebalanceDue(); });
    }

    /** Of all classes. What waits keeps its place. */
    void rebalance()
    {
        for (Weighted& each : m_weighted)
        {
            each.rebalance();
        }
    }

    /** What poll() and fill() start with: rebalances each class for which it is due and whose settings let it. */
    void rebalanceItself()
    {
        for (Weighted& each : m_weighted)
        {
            if (each.isRebalanceDue() && each.popularity().rebalancesItself())
            {
                each.rebalance();
            }
        }
    }

    /**
     * Gives the flows of a class these weights from now on, in place of the counts: see Popularity::setWeights().
     *
     * @param number that of the class, from 0 on
     * @throws std::invalid_argument if the class is not weighted or has no flows, or for unusable weights
     */
    void setWeights(const std::size_t number, const std::vector<double>& weights)
    {
        m_weighted[indexOfWeighted(number)].setWeights(weights);
    }

    /** Lets the counts so far weigh less, in all classes: see Popularity::fade(). */
    void fade(const double factor)
    {
        for (Weighted& each : m_weighted)
        {
            each.fade(factor);
        }
    }

    /**
     * Of a class, in which the first flow has key 0.
     *
     * @param number that of the class, from 0 on
     * @throws std::invalid_argument if the class is not weighted or has no flows
     */
    [[nodiscard]] const Popularity& popularity(const std::size_t number) const
    {
        return m_weighted[indexOfWeighted(number)].popularity();
    }

  private:
    struct Class
    {
        Key first;
        Key end;           // after the last
        std::size_t index; // in m_weighted or m_even
        bool isWeighted;
        double quantum;       // in units of the largest cost of late
        double deficit = 0.0; // the deficit counter: what the class may still send; below 0 what it owes
        std::size_t waiting = 0;
    };

    [[nodiscard]] static double sumOfShares(const std::vector<FlowClass>& classes) noexcept
    {
        double sum = 0.0;
        for (const FlowClass& each : classes)
        {
            sum += each.share;
        }
        return sum;
    }

    /** In how many turns the class with the smallest share can pay for the most costly message. */
    [[nodiscard]] static std::uint32_t roundsFor(const std::vector<FlowClass>& classes)
    {
        if (std::ranges::all_of(classes, [](const FlowClass& each) { return each.flows == 0; }))
        {
            throw std::invalid_argument("there must be at least one flow");
        }
        const double all = sumOfShares(classes);
        double least = 1.0;
        for (const FlowClass& each : classes)
        {
            if (!(each.share > 0.0 && each.share / all >= 0.001))
            {
                throw std::invalid_argument("a share must be above 0, and at least a thousandth of all");
            }
            least = std::min(least, each.share / all);
        }
        return static_cast<std::uint32_t>(std::ceil(1.0 / least));
    }

    [[nodiscard]] const Class& classOf(const Key key) const
    {
        assert(key < m_classes.back().end && "there is no such flow");
        const Class* of = m_classes.data();
        while (key >= of->end)
        {
            ++of;
        }
        return *of;
    }

    [[nodiscard]] Class& classOf(const Key key)
    {
        return const_cast<Class&>(std::as_const(*this).classOf(key));
    }

    template<typename Call>
    decltype(auto) in(const Class& of, Call&& call)
    {
        return of.isWeighted ? call(m_weighted[of.index]) : call(m_even[of.index]);
    }

    template<typename Call>
    decltype(auto) in(const Class& of, Call&& call) const
    {
        return of.isWeighted ? call(m_weighted[of.index]) : call(m_even[of.index]);
    }

    void leave(Class& of) noexcept
    {
        m_waitingClasses -= --of.waiting == 0 ? 1 : 0;
        --m_waiting;
    }

    [[nodiscard]] std::size_t indexOfWeighted(const std::size_t number) const
    {
        if (number >= m_classes.size() || !m_classes[number].isWeighted ||
            m_classes[number].first == m_classes[number].end)
        {
            throw std::invalid_argument("there is no such class that is weighted");
        }
        return m_classes[number].index;
    }

    std::vector<Class> m_classes;
    std::vector<Weighted> m_weighted;
    std::vector<RoundRobin> m_even;
    RecentLargest m_largest;          // cost
    std::size_t m_class = 0;          // whose turn it is
    std::size_t m_waiting = 0;        // flows
    std::size_t m_waitingClasses = 0; // those with flows that wait
    bool m_isContested = false;       // whether more than one had something waiting at the last front()
};

template<typename... Others>
Scheduler(const std::vector<FlowClass>&, const Others&...) -> Scheduler<DrrScheduler>;

template<typename... Others>
Scheduler(std::initializer_list<FlowClass>, const Others&...) -> Scheduler<DrrScheduler>;

} // namespace org::limitless::quotepress
