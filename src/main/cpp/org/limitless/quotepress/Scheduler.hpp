#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <vector>

#include "org/limitless/quotepress/Polling.hpp"
#include "org/limitless/quotepress/Popularity.hpp"

namespace org::limitless::quotepress {

/**
 * Decides which flow sends next when there is more to send than there is bandwidth for. It knows nothing of messages:
 * the application says which flows have something to send, and is asked for it when it is their turn. Whether what has
 * come meanwhile is then merged, or sent one by one, is up to the application.
 *
 * It is weighted fair queueing over the buckets of a Popularity, and round robin over the active flows of a bucket.
 * Unlike DrrScheduler, it has no quantums and no deficit counters, so it is not fair between flows. A waiting flow is
 * sent within about flows / reserve sends if all cost the same. While many flows change bucket it can take two to three
 * times as long, because the share of a bucket shrinks with what is left in it. No call takes longer for more flows,
 * but for what the processor's caches make of it.
 *
 * It has no clock, and allocates only when it is made: the same calls give the same result. Not for use by several
 * threads at once.
 */
class Scheduler : public Polling<Scheduler>
{
  public:
    /** @throws std::invalid_argument for no flows or unusable settings */
    explicit Scheduler(const std::size_t keyCount, const Settings& settings = {}) :
      m_popularity(keyCount, settings),
      m_slots(keyCount)
    {
        takeShares();
    }

    /**
     * To be called when a flow has something to send. If it waits already, it keeps its place.
     *
     * @return whether it did not wait already
     */
    bool schedule(const Key key)
    {
        if (m_slots[key].bucket != NO_BUCKET)
        {
            return onScheduledAgain(key);
        }
        append(key);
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
        leave(key);
        return true;
    }

    /** The flow whose turn it is, or nothing if none waits. For when poll() and fill() do not suit. */
    [[nodiscard]] std::optional<Key> front()
    {
        if (m_active == 0)
        {
            return std::nullopt;
        }
        m_frontBucket = earliest();
        m_front = m_queues[m_frontBucket].first;
        return m_front;
    }

    /**
     * To be called when the flow that the last front() gave has sent, also if others were scheduled or counted or there
     * was a rebalance since. Once for each front() that gave one.
     *
     * @param cost what it took, relative to others; above 0
     */
    void pop(const double cost = 1.0)
    {
        m_now = std::max(m_now, m_turn[m_frontBucket]);
        m_turn[m_frontBucket] += cost * m_step[m_frontBucket];
        m_latest = std::max(m_latest, m_turn[m_frontBucket]);
        leave(m_front);
    }

    [[nodiscard]] bool isWaiting(const Key key) const
    {
        return m_slots[key].bucket != NO_BUCKET && !isLeaving(key);
    }

    /** How many flows wait. */
    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_waiting - leaving();
    }

    /**
     * Counts whatever makes a flow popular, such as messages, requests or readers. If that takes it to a higher bucket
     * while it waits, it goes there at once, unless it is so far ahead in its line that it is sent sooner where it is.
     * When everything starts at once, it would else be in line with all others.
     */
    void count(const Key key, const double amount = 1.0)
    {
        m_popularity.count(key, amount);
        const auto& slot = m_slots[key];
        if (slot.bucket == NO_BUCKET)
        {
            return;
        }
        const std::uint32_t bucket = m_popularity.bucketOf(key);
        if (bucket > slot.bucket &&
            waitBehind(bucket, m_queues[bucket].size) < waitBehind(slot.bucket, slot.place - placeOfFirst(slot.bucket)))
        {
            remove(key);
            append(key);
        }
    }

    [[nodiscard]] bool isRebalanceDue() const noexcept
    {
        return m_popularity.isRebalanceDue();
    }

    /** What waits stays in the bucket it was put in. */
    void rebalance()
    {
        m_popularity.rebalance();
        takeShares();
    }

    /** Lets the counts so far weigh less: see Popularity::fade(). What waits stays in the bucket it was put in. */
    void fade(const double factor)
    {
        m_popularity.fade(factor);
        takeShares();
    }

    [[nodiscard]] const Popularity& popularity() const noexcept
    {
        return m_popularity;
    }

  private:
    static constexpr Key NONE = std::numeric_limits<Key>::max();
    static constexpr std::uint8_t NO_BUCKET = 255;

    struct Slot
    {
        Key next = NONE; // in the bucket's queue
        Key previous = NONE;
        std::uint32_t place = 0;         // the later it joined, the higher
        std::uint8_t bucket = NO_BUCKET; // that it waits in, which may not be the one it would join now
    };

    struct Queue
    {
        Key first = NONE;
        Key last = NONE;
        std::size_t size = 0;
        std::uint32_t joined = 0; // ever, for the places in it
    };

    // Without a branch on the turns, which no processor could predict.
    [[nodiscard]] std::uint32_t earliest() const
    {
        auto chosen = static_cast<std::uint32_t>(std::countr_zero(m_active));
        double turn = m_turn[chosen];
        for (std::uint64_t others = m_active & (m_active - 1); others != 0; others &= others - 1)
        {
            const auto bucket = static_cast<std::uint32_t>(std::countr_zero(others));
            const double other = m_turn[bucket];
            const bool isEarlier = other < turn;
            chosen = isEarlier ? bucket : chosen;
            turn = isEarlier ? other : turn;
        }
        return chosen;
    }

    void append(const Key key)
    {
        const std::uint32_t bucket = m_popularity.bucketOf(key);
        const std::uint64_t bit = std::uint64_t{ 1 } << bucket;
        auto& queue = m_queues[bucket];
        auto& slot = m_slots[key];
        slot = { NONE, queue.last, queue.joined++, static_cast<std::uint8_t>(bucket) };
        if ((m_active & bit) != 0)
        {
            m_slots[queue.last].next = key;
        }
        else
        {
            queue.first = key;
            m_active |= bit;
            // It may not make up for the time in which it had nothing to send.
            m_turn[bucket] = std::max(m_turn[bucket], m_now);
        }
        queue.last = key;
        ++queue.size;
    }

    void leave(const Key key)
    {
        remove(key);
        m_slots[key].bucket = NO_BUCKET;
        --m_waiting;
        if (m_active == 0)
        {
            m_now = m_latest; // all start level again: nobody owes for sends that no other bucket wanted
        }
    }

    void remove(const Key key)
    {
        const auto& slot = m_slots[key];
        auto& queue = m_queues[slot.bucket];
        (slot.previous != NONE ? m_slots[slot.previous].next : queue.first) = slot.next;
        (slot.next != NONE ? m_slots[slot.next].previous : queue.last) = slot.previous;
        if (--queue.size == 0)
        {
            m_active &= ~(std::uint64_t{ 1 } << slot.bucket);
        }
    }

    [[nodiscard]] std::uint32_t placeOfFirst(const std::uint32_t bucket) const
    {
        return m_slots[m_queues[bucket].first].place;
    }

    /** About how long, in turns, until a flow is sent that has this many before it in a bucket. */
    [[nodiscard]] double waitBehind(const std::uint32_t bucket, const std::size_t before) const
    {
        return std::max(m_turn[bucket] - m_now, 0.0) + static_cast<double>(before) * m_step[bucket];
    }

    void takeShares()
    {
        for (std::uint32_t bucket = 0; bucket < m_popularity.bucketCount(); ++bucket)
        {
            // More may wait than the bucket has flows now, as flows have moved. They keep their part of the reserve.
            const std::size_t keys = m_popularity.keysIn(bucket);
            const std::size_t moved = m_queues[bucket].size > keys ? m_queues[bucket].size - keys : 0;
            const double share = m_popularity.shareOf(bucket) + static_cast<double>(moved) * m_popularity.leastShare();
            const double step = 1.0 / share;
            if (m_turn[bucket] > m_now)
            {
                m_turn[bucket] = m_now + (m_turn[bucket] - m_now) * step / m_step[bucket];
            }
            m_step[bucket] = step;
        }
        m_latest = std::max(m_now, *std::ranges::max_element(m_turn));
    }

    Popularity m_popularity;
    std::vector<Slot> m_slots;
    std::array<Queue, MAX_BUCKETS> m_queues{};
    std::array<double, MAX_BUCKETS> m_turn{}; // the active bucket with the lowest sends next
    std::array<double, MAX_BUCKETS> m_step{}; // how far a send of cost 1 moves it
    std::uint64_t m_active = 0;               // a bit for each bucket with something waiting
    double m_now = 0.0;                       // the turn of the last send
    double m_latest = 0.0;                    // the highest turn of any bucket
    Key m_front = 0;                          // that front() gave
    std::uint32_t m_frontBucket = 0;          // that it was chosen from
    std::size_t m_waiting = 0;
};

} // namespace org::limitless::quotepress
