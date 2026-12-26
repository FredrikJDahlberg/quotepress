// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <utility>
#include <vector>

#include "org/limitless/quotepress/Polling.hpp"
#include "org/limitless/quotepress/Popularity.hpp"
#include "org/limitless/quotepress/Wheel.hpp"

namespace org::limitless::quotepress {

/**
 * Decides which flow sends next when there is more to send than there is bandwidth for. It knows nothing of messages:
 * the application says which flows have something to send, and is asked for it when it is their turn.
 *
 * Each flow has a turn of its own and pays for what it sends itself: a flow that sends a large
 * message waits longer for its next, and no other does. The buckets of the Popularity only give the flows their
 * weights.
 *
 * Unlike in deficit round robin, there are no rounds and no quantums. After a message, a flow's turn moves on by cost /
 * weight, which does what the deficit counter does there. Turns are in a Wheel, which goes straight to the next flow
 * that waits, so nothing is left unused and no clock is needed. With all flows waiting, turns move by the cost of what
 * is sent. A flow that was idle waits for a part of its usual interval, so that popular flows go before it.
 */
class WheelScheduler : public Polling<WheelScheduler>
{
  public:
    /**
     * @param tick the smallest difference in cost that matters, such as 1/16 of a usual message
     * @throws std::invalid_argument for no flows or unusable settings
     */
    explicit WheelScheduler(const std::size_t keyCount, const Settings& settings = {}, const double tick = 1.0 / 16) :
      m_popularity(keyCount, settings),
      m_wheel(keyCount),
      m_tick(tick)
    {
        if (!(tick > 0.0))
        {
            throw std::invalid_argument("the tick must be above 0");
        }
        takeWeights();
    }

    /**
     * To be called when a flow has something to send. If it waits already, it keeps its turn.
     *
     * @return whether it did not wait already
     */
    bool schedule(const Key key)
    {
        assert(key < m_popularity.keyCount() && "there is no such flow");
        auto& slot = m_wheel.extraOf(key);
        if (slot.isWaiting)
        {
            return onScheduledAgain(key);
        }
        slot.isWaiting = true;
        const std::uint64_t now = m_wheel.now();
        const std::uint64_t interval = intervalOf(key, slot.cost);
        // What it owes is no more than an interval at its present weight, which may be higher than when it was sent.
        const std::uint64_t owed = slot.period == m_period ? std::min(m_wheel.turnOf(key), now + interval) : 0;
        m_wheel.add(key, std::max(owed, now + spread(interval)));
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
        if (onUnscheduled(key))
        {
            return true;
        }
        m_wheel.remove(key);
        m_wheel.extraOf(key).isWaiting = false;
        if (--m_waiting == 0)
        {
            startLevel();
        }
        return true;
    }

    /** The flow whose turn it is, or nothing if none waits. For when poll() and fill() do not suit. */
    [[nodiscard]] std::optional<Key> front()
    {
        assert(!isSending() && "a callback must not call poll(), fill(), front() or pop()");
        if (m_waiting == 0)
        {
            return std::nullopt;
        }
        m_front = m_wheel.first();
        return m_front;
    }

    /**
     * To be called when the flow that the last front() gave has sent. Once for each front() that gave one.
     *
     * @param cost what it took, above 0. The flow's next message is expected to cost the same until it is known.
     */
    void pop(const double cost = 1.0)
    {
        assert(!isSending() && "a callback must not call poll(), fill(), front() or pop()");
        assert(m_wheel.extraOf(m_front).isWaiting && "pop() without front()");
        assert(cost > 0.0 && "a message must cost something");
        auto& slot = m_wheel.extraOf(m_front);
        m_wheel.remove(m_front);
        slot.isWaiting = false;
        slot.cost = static_cast<float>(cost);
        m_wheel.setTurn(m_front, m_wheel.turnOf(m_front) + intervalOf(m_front, cost));
        slot.period = m_period;
        if (--m_waiting == 0)
        {
            startLevel();
        }
        else if (m_wheel.now() >= FAR)
        {
            startOver();
        }
    }

    [[nodiscard]] bool isWaiting(const Key key) const
    {
        assert(key < m_popularity.keyCount() && "there is no such flow");
        return m_wheel.extraOf(key).isWaiting && !isLeaving(key);
    }

    /** How many flows wait. */
    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_waiting - leaving();
    }

    /** Counts whatever makes a flow popular. If that takes it to a higher bucket, its turn comes sooner. */
    void count(const Key key, const double amount = 1.0)
    {
        assert(key < m_popularity.keyCount() && "there is no such flow");
        auto& slot = m_wheel.extraOf(key);
        const std::uint32_t before = m_popularity.bucketOfRange(slot.range);
        m_popularity.count(key, amount);
        slot.range = m_popularity.rangeOfKey(key);
        if (m_popularity.bucketOfRange(slot.range) != before && slot.isWaiting)
        {
            moveUp(key);
        }
    }

    [[nodiscard]] bool isRebalanceDue() const noexcept
    {
        return m_popularity.isRebalanceDue();
    }

    /** What waits keeps its turn. */
    void rebalance()
    {
        m_popularity.rebalance();
        takeWeights();
    }

    /**
     * Gives the flows these weights from now on, in place of the counts: see Popularity::setWeights(). A flow
     * that waits for longer than its usual interval now is has its turn after that. The others keep their turns.
     */
    void setWeights(const std::vector<double>& weights)
    {
        m_popularity.setWeights(weights);
        takeWeights();
        for (Key key = 0; key < m_popularity.keyCount(); ++key)
        {
            if (m_wheel.extraOf(key).isWaiting)
            {
                moveUp(key);
            }
        }
    }

    /** Lets the counts so far weigh less: see Popularity::fade(). What waits keeps its turn. */
    void fade(const double factor)
    {
        m_popularity.fade(factor);
        takeWeights();
    }

    [[nodiscard]] const Popularity& popularity() const noexcept
    {
        return m_popularity;
    }

  private:
    static constexpr std::uint64_t FAR = std::uint64_t{ 1 } << 62;
    static constexpr double LONGEST = 0x1.0p60;

    /** Kept in the Wheel, whose turn of a flow that does not wait is when its next message is within its weight. */
    struct Slot
    {
        std::uint32_t period = 0; // that the turn is from
        float cost = 1.0F;        // of the last message
        std::uint16_t range = 0;  // of its count in the Popularity
        bool isWaiting = false;
    };

    [[nodiscard]] std::uint64_t intervalOf(const Key key, const double cost) const
    {
        const std::uint32_t bucket = m_popularity.bucketOfRange(m_wheel.extraOf(key).range);
        return static_cast<std::uint64_t>(std::clamp(cost * m_ticks[bucket], 1.0, LONGEST));
    }

    /** A flow that waits does so for no more than an interval at its present weight, from now on. */
    void moveUp(const Key key)
    {
        const std::uint64_t soonest = m_wheel.now() + intervalOf(key, m_wheel.extraOf(key).cost);
        if (soonest < m_wheel.turnOf(key))
        {
            m_wheel.remove(key);
            m_wheel.add(key, soonest);
        }
    }

    // A part of the interval, evenly over all parts from one call to the next. If many flows are scheduled at once,
    // their turns are then as far apart as if they had been waiting all along, and leave room for the popular ones.
    [[nodiscard]] std::uint64_t spread(const std::uint64_t interval) noexcept
    {
        m_spread += 0x9E37'79B9'7F4A'7C15; // the golden ratio
        return static_cast<std::uint64_t>(static_cast<double>(interval) *
                                          (static_cast<double>(m_spread >> 11) * 0x1.0p-53));
    }

    void takeWeights()
    {
        if (m_rescales != m_popularity.rescales())
        {
            m_rescales = m_popularity.rescales();
            for (Key key = 0; key < m_popularity.keyCount(); ++key)
            {
                m_wheel.extraOf(key).range = m_popularity.rangeOfKey(key);
            }
        }
        m_ticks.resize(m_popularity.bucketCount());
        for (std::uint32_t bucket = 0; bucket < m_popularity.bucketCount(); ++bucket)
        {
            const auto keys = static_cast<double>(std::max<std::size_t>(m_popularity.keysIn(bucket), 1));
            m_ticks[bucket] = keys / m_popularity.shareOf(bucket) / m_tick;
        }
    }

    /** Nobody owes for sends that no other flow wanted. */
    void startLevel()
    {
        ++m_period;
        m_wheel.start(0);
    }

    /** Before the turns run out of bits, which takes years. */
    void startOver()
    {
        const std::uint64_t passed = m_wheel.now();
        std::vector<std::pair<std::uint64_t, Key>> turns;
        for (Key key = 0; key < m_popularity.keyCount(); ++key)
        {
            const std::uint64_t turn = m_wheel.turnOf(key);
            if (m_wheel.extraOf(key).isWaiting)
            {
                turns.emplace_back(turn - passed, key);
                m_wheel.remove(key);
            }
            m_wheel.setTurn(key, turn - std::min(turn, passed));
        }
        m_wheel.start(0);
        for (const auto& [turn, key] : turns)
        {
            m_wheel.add(key, turn);
        }
    }

    Popularity m_popularity;
    BasicWheel<Slot> m_wheel;
    std::uint32_t m_rescales = 0; // of the Popularity, that the ranges are from
    std::vector<double> m_ticks;  // that a message of cost 1 takes a flow of the bucket
    double m_tick;
    std::size_t m_waiting = 0;
    std::uint32_t m_period = 1; // of having something waiting
    std::uint64_t m_spread = 0;
    Key m_front = 0;
};

} // namespace org::limitless::quotepress
