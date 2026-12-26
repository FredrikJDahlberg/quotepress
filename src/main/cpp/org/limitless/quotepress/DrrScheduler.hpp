#pragma once

#include <algorithm>
#include <bit>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include "org/limitless/quotepress/Polling.hpp"
#include "org/limitless/quotepress/Popularity.hpp"

namespace org::limitless::quotepress {

/** When a flow may send, by its deficit counter. */
enum class DrrRule
{
    MAY_OWE, // while it is above 0. What a message costs need not be known before it is sent
    COVERED, // while it covers the next message, as published. That must be announced
};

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
 *
 * With DrrRule::COVERED it is as in the paper, but for the weights: a flow sends only what its deficit counter covers,
 * keeps the rest for its next turn, and loses it when its queue empties. This needs announce(), which AllMessages
 * calls.
 */
template<DrrRule RULE>
class BasicDrrScheduler : public Polling<BasicDrrScheduler<RULE>>
{
  public:
    /**
     * @param rounds in how many turns the least popular flow can pay for the most costly message so far. More make for
     * shorter bursts of the popular flows, so that they wait less for each other, but a send can take the time to go
     * past each waiting flow as often. With 1, a quantum covers any message, as the paper has it.
     * @throws std::invalid_argument for no flows, no rounds or unusable settings
     */
    explicit BasicDrrScheduler(const std::size_t keyCount, const Settings& settings = {},
                               const std::uint32_t rounds = RULE == DrrRule::COVERED ? 1 : 16) :
      m_popularity(keyCount, settings),
      m_slots(keyCount),
      m_line(std::bit_ceil(2 * std::max<std::size_t>(keyCount, 1))),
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
        assert(key < m_slots.size() && "there is no such flow");
        auto& slot = m_slots[key];
        if (slot.isWaiting)
        {
            return this->onScheduledAgain(key);
        }
        slot.isWaiting = true;
        ++m_waiting;
        if (key == m_turn && maySend(slot))
        {
            insertFirst(key);
            return true;
        }
        if constexpr (RULE == DrrRule::COVERED)
        {
            m_turn = key == m_turn ? NONE : m_turn; // its turn is over, and it keeps what is left
            insertLast(key);
            return true;
        }
        // Nothing is saved up while idle. What it owes stays, unless there was nobody to owe it to.
        slot.deficit = slot.period == m_period ? std::min(slot.deficit, 0.0) : 0.0;
        insertLast(key);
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
        leave(key);
        m_turn = key == m_turn ? NONE : m_turn;
        if constexpr (RULE == DrrRule::COVERED)
        {
            m_slots[key].deficit = 0.0;
        }
        return true;
    }

    /**
     * To be called whenever a flow has another message as its next: before it is scheduled, and after a message was
     * sent, before pop() or before the callback returns.
     *
     * @param cost what that message will take, or 0 if the flow's queue is empty now
     */
    void announce(const Key key, const double cost)
        requires(RULE == DrrRule::COVERED)
    {
        m_slots[key].nextCost = cost;
        m_largest = std::max(m_largest, cost);
    }

    /** The flow whose turn it is, or nothing if none waits. For when poll() and fill() do not suit. */
    [[nodiscard]] std::optional<Key> front()
    {
        assert(!this->isSending() && "a callback must not call poll(), fill(), front() or pop()");
        if (m_waiting == 0)
        {
            m_turn = NONE;
            return std::nullopt;
        }
        Key first = skipHoles();
        if (first != m_turn)
        {
            startTurn(first);
        }
        while (!maySend(m_slots[first]))
        {
            ++m_head;
            insertLast(first);
            first = skipHoles();
            startTurn(first);
        }
        m_front = first;
        return m_front;
    }

    /**
     * To be called when the flow that the last front() gave has sent. Once for each front() that gave one.
     *
     * @param cost what it took, relative to others; above 0
     */
    void pop(const double cost = 1.0)
    {
        assert(!this->isSending() && "a callback must not call poll(), fill(), front() or pop()");
        assert(m_slots[m_front].isWaiting && "pop() without front()");
        assert(cost > 0.0 && "a message must cost something");
        m_largest = std::max(m_largest, cost);
        auto& slot = m_slots[m_front];
        slot.deficit -= cost;
        if constexpr (RULE == DrrRule::COVERED)
        {
            if (slot.nextCost == 0.0)
            {
                slot.deficit = 0.0;
                m_turn = NONE;
            }
        }
        leave(m_front);
    }

    [[nodiscard]] bool isWaiting(const Key key) const
    {
        assert(key < m_slots.size() && "there is no such flow");
        return m_slots[key].isWaiting && !this->isLeaving(key);
    }

    /** How many flows wait. */
    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_waiting - this->leaving();
    }

    /** Counts whatever makes a flow popular. If that takes it to a higher bucket, its next quantum is larger. */
    void count(const Key key, const double amount = 1.0)
    {
        assert(key < m_slots.size() && "there is no such flow");
        m_popularity.count(key, amount);
        m_slots[key].range = m_popularity.rangeOfKey(key);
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

    /**
     * Gives the flows these weights from now on, in place of the counts: see Popularity::setWeights(). What waits
     * keeps its place.
     */
    void setWeights(const std::vector<double>& weights)
    {
        m_popularity.setWeights(weights);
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
        return m_quantums[m_popularity.bucketOfRange(m_slots[key].range)] * m_largest;
    }

  private:
    static constexpr Key NONE = std::numeric_limits<Key>::max();

    struct Nothing
    {};

    struct Slot
    {
        double deficit = 0.0;     // the deficit counter: what it may still send; below 0 what it owes
        std::uint32_t at = 0;     // its place in the line, if it waits
        std::uint32_t period = 0; // that the deficit is from
        std::uint16_t range = 0;  // of its count in the Popularity
        bool isWaiting = false;
        [[no_unique_address]] std::conditional_t<RULE == DrrRule::COVERED, double, Nothing> nextCost{};
    };

    [[nodiscard]] static bool maySend(const Slot& slot) noexcept
    {
        if constexpr (RULE == DrrRule::COVERED)
        {
            return slot.deficit >= slot.nextCost;
        }
        else
        {
            return slot.deficit > 0.0;
        }
    }

    void startTurn(const Key first)
    {
        m_turn = first;
        m_slots[first].deficit += quantumOf(first);
    }

    [[nodiscard]] Key& lineAt(const std::uint32_t place)
    {
        return m_line[place & (m_line.size() - 1)];
    }

    /** The first flow that waits; at least one must. Those that were unscheduled have left holes. */
    [[nodiscard]] Key skipHoles()
    {
        while (true)
        {
            const Key key = lineAt(m_head);
            if (m_slots[key].isWaiting && m_slots[key].at == m_head)
            {
                return key;
            }
            ++m_head;
        }
    }

    void insertLast(const Key key)
    {
        makeRoom();
        m_slots[key].at = m_tail;
        lineAt(m_tail++) = key;
    }

    void insertFirst(const Key key)
    {
        makeRoom();
        m_slots[key].at = --m_head;
        lineAt(m_head) = key;
    }

    /**
     * Closes the holes when the line is full. That takes as long as the line is, but at most half of the line is flows
     * that wait, so at least as many can be added before the next time as there are flows.
     */
    void makeRoom()
    {
        if (m_tail - m_head < m_line.size())
        {
            return;
        }
        std::uint32_t to = m_head;
        for (std::uint32_t from = m_head; from != m_tail; ++from)
        {
            const Key key = lineAt(from);
            if (m_slots[key].at == from && m_slots[key].isWaiting)
            {
                m_slots[key].at = to;
                lineAt(to++) = key;
            }
        }
        m_tail = to;
    }

    void remove(const Key key)
    {
        m_head += m_slots[key].at == m_head ? 1 : 0;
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
        if (m_rescales != m_popularity.rescales())
        {
            m_rescales = m_popularity.rescales();
            for (Key key = 0; key < m_slots.size(); ++key)
            {
                m_slots[key].range = m_popularity.rangeOfKey(key);
            }
        }
        m_quantums.resize(m_popularity.bucketCount());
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
    std::vector<Key> m_line;        // the active list, circular, with holes; its size is a power of 2
    std::uint32_t m_head = 0;       // of the line; places are counted on and on, and wrap around
    std::uint32_t m_tail = 0;       // after the last
    std::vector<double> m_quantums; // of a flow of the bucket, in units of the largest cost
    double m_rounds;
    std::uint32_t m_rescales = 0; // of the Popularity, that the ranges are from
    double m_largest = 1.0;       // cost so far
    std::size_t m_waiting = 0;
    std::uint32_t m_period = 1; // of having something waiting
    Key m_turn = NONE;          // whose turn has started
    Key m_front = 0;
};

/** For any use. */
using DrrScheduler = BasicDrrScheduler<DrrRule::MAY_OWE>;

/** For AllMessages, when the callback returns the size of the message. */
using ExactDrrScheduler = BasicDrrScheduler<DrrRule::COVERED>;

} // namespace org::limitless::quotepress
