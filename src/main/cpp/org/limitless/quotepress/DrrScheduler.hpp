#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

#include "org/limitless/quotepress/Polling.hpp"
#include "org/limitless/quotepress/Popularity.hpp"

namespace org::limitless::quotepress {

/**
 * Deficit round robin (Shreedhar and Varghese, 1995), with weights that follow the counts. Each key is a flow. Those
 * that have something to send are on the active list. At its turn, a flow's quantum, which is in proportion to its
 * weight, is added to its deficit counter, and it sends while that is above 0.
 *
 * What a message costs is known only once it is sent, so unlike in the paper, the deficit counter need not cover it: it
 * can go below 0, by less than one message, and the flow pays that debt back from its next quantums. The debt also
 * stays when the flow's queue empties. Between two flows that stay active, with weights that stay the same, what they
 * have sent in relation to their quantums differs by less than 1 + largest cost / quantum, however long it takes.
 *
 * A flow with a single message at a time, as when newer ones replace it, sends at most once for each round. It can
 * still be favored, as those with quantums of less than a message miss rounds, but by no more than about `rounds`
 * times. WheelScheduler has no such limit.
 */
class DrrScheduler : public Polling<DrrScheduler>
{
  public:
    /**
     * @param rounds in how many turns the least popular flow can pay for the most costly message so far. More make for
     * shorter bursts of the popular flows, so that they wait less for each other, but a send can take the time to go
     * past each waiting flow as often.
     * @throws std::invalid_argument for no flows, no rounds or unusable settings
     */
    explicit DrrScheduler(const std::size_t keyCount, const Settings& settings = {}, const std::uint32_t rounds = 16) :
      m_popularity(keyCount, settings),
      m_slots(keyCount),
      m_rounds(rounds)
    {
        if (rounds == 0)
        {
            throw std::invalid_argument("there must be at least one round");
        }
        takeWeights();
    }

    /**
     * To be called when a flow has something to send. If it waits already, it keeps its place. If it was the last to
     * send and has some of its quantum left, its turn goes on.
     *
     * @return whether it did not wait already
     */
    bool schedule(const Key key)
    {
        auto& slot = m_slots[key];
        if (slot.isWaiting)
        {
            return onScheduledAgain(key);
        }
        slot.isWaiting = true;
        ++m_waiting;
        if (key == m_turn && slot.deficit > 0.0)
        {
            insert(key, NONE, m_first);
            return true;
        }
        // Nothing is saved up while idle. What it owes stays, unless there was nobody to owe it to.
        slot.deficit = slot.period == m_period ? std::min(slot.deficit, 0.0) : 0.0;
        insert(key, m_last, NONE);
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
        leave(key);
        m_turn = key == m_turn ? NONE : m_turn;
        return true;
    }

    /** The flow whose turn it is, or nothing if none waits. For when poll() and fill() do not suit. */
    [[nodiscard]] std::optional<Key> front()
    {
        if (m_waiting == 0)
        {
            m_turn = NONE;
            return std::nullopt;
        }
        if (m_first != m_turn)
        {
            startTurn();
        }
        while (!(m_slots[m_first].deficit > 0.0))
        {
            const Key key = m_first;
            remove(key);
            insert(key, m_last, NONE);
            startTurn();
        }
        m_front = m_first;
        return m_front;
    }

    /**
     * To be called when the flow that the last front() gave has sent. Once for each front() that gave one.
     *
     * @param cost what it took, relative to others; above 0
     */
    void pop(const double cost = 1.0)
    {
        m_largest = std::max(m_largest, cost);
        auto& slot = m_slots[m_front];
        slot.deficit -= cost;
        leave(m_front);
    }

    [[nodiscard]] bool isWaiting(const Key key) const
    {
        return m_slots[key].isWaiting && !isLeaving(key);
    }

    /** How many flows wait. */
    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_waiting - leaving();
    }

    /** Counts whatever makes a flow popular. If that takes it to a higher bucket, its next quantum is larger. */
    void count(const Key key, const double amount = 1.0)
    {
        m_popularity.count(key, amount);
    }

    [[nodiscard]] bool isRebalanceDue() const noexcept
    {
        return m_popularity.isRebalanceDue();
    }

    /** What waits keeps its place. */
    void rebalance()
    {
        m_popularity.rebalance();
        takeWeights();
    }

    /** Lets the counts so far weigh less: see Popularity::fade(). What waits keeps its place. */
    void fade(const double factor)
    {
        m_popularity.fade(factor);
        takeWeights();
    }

    [[nodiscard]] const Popularity& popularity() const noexcept
    {
        return m_popularity;
    }

    /** What the flow would be given if its turn started now. */
    [[nodiscard]] double quantumOf(const Key key) const
    {
        return m_quantums[m_popularity.bucketOf(key)] * m_largest;
    }

  private:
    static constexpr Key NONE = std::numeric_limits<Key>::max();

    struct Slot
    {
        double deficit = 0.0; // the deficit counter: what it may still send; below 0 what it owes
        Key previous = NONE;
        Key next = NONE;
        std::uint32_t period = 0; // that the deficit is from
        bool isWaiting = false;
    };

    void startTurn()
    {
        m_turn = m_first;
        m_slots[m_first].deficit += quantumOf(m_first);
    }

    void insert(const Key key, const Key previous, const Key next)
    {
        auto& slot = m_slots[key];
        slot.previous = previous;
        slot.next = next;
        (previous != NONE ? m_slots[previous].next : m_first) = key;
        (next != NONE ? m_slots[next].previous : m_last) = key;
    }

    void remove(const Key key)
    {
        const auto& slot = m_slots[key];
        (slot.previous != NONE ? m_slots[slot.previous].next : m_first) = slot.next;
        (slot.next != NONE ? m_slots[slot.next].previous : m_last) = slot.previous;
    }

    void leave(const Key key)
    {
        remove(key);
        m_slots[key].isWaiting = false;
        m_slots[key].period = m_period;
        if (--m_waiting == 0)
        {
            ++m_period; // nobody owes for sends that no other flow wanted
        }
    }

    void takeWeights()
    {
        double least = std::numeric_limits<double>::infinity();
        for (std::uint32_t bucket = 0; bucket < m_popularity.bucketCount(); ++bucket)
        {
            const auto keys = static_cast<double>(std::max<std::size_t>(m_popularity.keysIn(bucket), 1));
            m_quantums[bucket] = m_popularity.shareOf(bucket) / keys;
            least = std::min(least, m_quantums[bucket]);
        }
        for (double& quantum : m_quantums)
        {
            quantum /= least * m_rounds;
        }
    }

    Popularity m_popularity;
    std::vector<Slot> m_slots;
    std::array<double, MAX_BUCKETS> m_quantums{}; // of a flow of the bucket, in units of the largest cost
    double m_rounds;
    double m_largest = 1.0; // cost so far
    std::size_t m_waiting = 0;
    std::uint32_t m_period = 1; // of having something waiting
    Key m_first = NONE;         // of the active list
    Key m_last = NONE;
    Key m_turn = NONE; // whose turn has started
    Key m_front = 0;
};

} // namespace org::limitless::quotepress
