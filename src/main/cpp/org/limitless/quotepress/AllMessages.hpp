// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <cassert>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <utility>
#include <vector>

#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/FlowClass.hpp"
#include "org/limitless/quotepress/Message.hpp"

namespace org::limitless::quotepress {

/** How many messages an AllMessages has room for. If it were a part of that, GCC 11 could not deduce the scheduler. */
struct MessageRoom
{
    std::size_t messages;                                         // for all flows together
    std::size_t perKey = std::numeric_limits<std::size_t>::max(); // no more than this for any
};

/**
 * For messages of which none may be left out. Those of a flow are sent one by one in the order they came, and between
 * flows the scheduler decides. Nothing is ever replaced or dropped: when there is no room, a message is refused, and it
 * is up to the caller to wait, to slow down its source or to give up.
 *
 * All flows share the room, which is allocated when this is made. A limit for each flow keeps one from taking all of
 * it.
 *
 * A message is copied into its place. If the messages are in a log already, it is better to keep their positions, and
 * use a scheduler alone.
 *
 * @tparam AnyScheduler DrrScheduler, ExactDrrScheduler, WheelScheduler or a Scheduler
 */
template<typename AnyScheduler = DrrScheduler>
class AllMessages
{
  public:
    using Room = MessageRoom;

    /**
     * It asks for room.messages * largest bytes, rounded up to 64 for each message. Most systems provide them only as
     * they are first used.
     *
     * @throws std::invalid_argument for no flows, no room, unusable settings or a largest size of 0 or above
     *                               MAX_MESSAGE_SIZE
     * @param others what else the scheduler takes, such as the rounds of DrrScheduler
     */
    template<typename... Others>
    AllMessages(const std::size_t keyCount, const std::size_t largest, const MessageRoom& room,
                const Settings& settings = {}, const Others&... others) :
      AllMessages(AnyScheduler(keyCount, settings, others...), keyCount, largest, room)
    {}

    /** For a Scheduler, whose flows are in classes. */
    AllMessages(const std::vector<FlowClass>& classes, const std::size_t largest, const MessageRoom& room)
        requires std::constructible_from<AnyScheduler, const std::vector<FlowClass>&>
      : AllMessages(AnyScheduler(classes), flowsIn(classes), largest, room)
    {}

    /**
     * Copies a message to the end of its flow's queue.
     *
     * @return false if there is no room: then the message was not taken
     * @throws std::length_error if it is empty or larger than the largest
     */
    [[nodiscard]] bool offer(const Key key, const std::span<const std::byte> bytes)
    {
        checkSize(bytes.size()); // also when there is no room
        return write(key, [&](const std::span<std::byte> place) {
            std::memcpy(place.data(), bytes.data(), bytes.size());
            return bytes.size();
        });
    }

    /**
     * Lets the caller write the message where it is kept.
     *
     * @param write called with the place, as std::span<std::byte> of the largest size, and returns the size. It must
     * not use this object. Not called if there is no room.
     * @return false if there is no room
     * @throws std::length_error if the size is 0 or larger than the largest. Then nothing was added.
     */
    template<typename Write>
    [[nodiscard]] bool write(const Key key, Write&& write)
    {
        assert(key < m_queues.size() && "there is no such flow");
        auto& queue = m_queues[key];
        if (m_messages == m_room.messages || queue.size >= m_room.perKey)
        {
            return false;
        }
        if (m_free == NONE)
        {
            m_places.push_back({}); // not all at first, so that memory is not touched before it is needed
            m_free = static_cast<std::uint32_t>(m_places.size() - 1);
        }
        const std::uint32_t place = m_free;
        const std::size_t size = write(std::span(bytesAt(place), m_largest));
        checkSize(size);
        m_free = m_places[place].next;
        m_places[place] = { NONE, static_cast<std::uint16_t>(size) };
        (queue.size == 0 ? queue.first : m_places[queue.last].next) = place;
        queue.last = place;
        ++queue.size;
        ++m_messages;
        if (queue.size == 1)
        {
            announceFirstOf(key);
        }
        m_scheduler.schedule(key);
        return true;
    }

    /** The message to send now, or nothing if none waits. The bytes are valid until pop(). */
    [[nodiscard]] std::optional<Message> front()
    {
        const auto key = m_scheduler.front();
        if (!key)
        {
            return std::nullopt;
        }
        m_front = *key;
        return firstOf(*key);
    }

    /**
     * To be called when the message that the last front() gave has been sent. Once for each front() that gave one.
     *
     * @param cost 1 to charge all alike, or the size for shares of the bytes. ExactDrrScheduler always charges the
     * size, as that is what it was told that the message would take.
     */
    void pop(const double cost = 1.0)
    {
        assert(m_queues[m_front].size != 0 && "pop() without front()");
        const double charge = chargeOf(m_front, cost);
        removeFirstOf(m_front);
        m_scheduler.pop(charge);
        if (m_queues[m_front].size != 0)
        {
            m_scheduler.schedule(m_front);
        }
    }

    /**
     * Lets messages be sent, as Polling::poll() does for flows. A message is kept until it has been sent, also if the
     * callback throws.
     *
     * @param send called with a Message, and returns what sending took, or 0 if it could not. It may offer and count.
     * With ExactDrrScheduler, whatever is above 0 charges the size: see pop().
     * @return how many were sent
     */
    template<typename Send>
    std::size_t poll(const std::size_t most, Send&& send)
    {
        return m_scheduler.poll(most, [&](const Key key) {
            const auto cost = static_cast<double>(send(firstOf(key)));
            if (cost > 0.0)
            {
                const double charge = chargeOf(key, cost);
                removeFirstOf(key);
                if (m_queues[key].size != 0)
                {
                    m_scheduler.schedule(key);
                }
                return charge;
            }
            return 0.0;
        });
    }

    /** How many messages wait. */
    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_messages;
    }

    /** How many messages of a flow wait. */
    [[nodiscard]] std::size_t waitingOf(const Key key) const
    {
        assert(key < m_queues.size() && "there is no such flow");
        return m_queues[key].size;
    }

    void count(const Key key, const double amount = 1.0)
    {
        m_scheduler.count(key, amount);
    }

    [[nodiscard]] bool isRebalanceDue() const noexcept
    {
        return m_scheduler.isRebalanceDue();
    }

    void rebalance()
    {
        m_scheduler.rebalance();
    }

    /** Gives the flows these weights from now on, in place of the counts: see Popularity::setWeights(). */
    void setWeights(const std::vector<double>& weights)
    {
        m_scheduler.setWeights(weights);
    }

    /** The same for one class of a Scheduler, by its number: see Scheduler::setWeights(). */
    void setWeights(const std::size_t number, const std::vector<double>& weights)
    {
        m_scheduler.setWeights(number, weights);
    }

    /** Lets the counts so far weigh less: see Popularity::fade(). */
    void fade(const double factor)
    {
        m_scheduler.fade(factor);
    }

    [[nodiscard]] const Popularity& popularity() const noexcept
    {
        return m_scheduler.popularity();
    }

    /** Of one class of a Scheduler, by its number: see Scheduler::popularity(). */
    [[nodiscard]] const Popularity& popularity(const std::size_t number) const
    {
        return m_scheduler.popularity(number);
    }

  private:
    AllMessages(AnyScheduler&& scheduler, const std::size_t keyCount, const std::size_t largest,
                const MessageRoom& room) :
      m_scheduler(std::move(scheduler)),
      m_queues(keyCount),
      m_room(room),
      m_largest(largest),
      m_stride((largest + 63) / 64 * 64)
    {
        if (largest == 0 || largest > MAX_MESSAGE_SIZE)
        {
            throw std::invalid_argument("the largest size is out of range");
        }
        if (room.messages == 0 || room.perKey == 0 || room.messages >= NONE ||
            m_stride > std::numeric_limits<std::size_t>::max() / room.messages)
        {
            throw std::invalid_argument("the room is out of range");
        }
        m_places.reserve(room.messages);
        m_bytes = std::make_unique_for_overwrite<std::byte[]>(room.messages * m_stride);
    }

    static constexpr std::uint32_t NONE = std::numeric_limits<std::uint32_t>::max();
    /** Whether the scheduler has to know what a message costs before it is sent. */
    static constexpr bool IS_ANNOUNCED = requires(AnyScheduler& scheduler) { scheduler.announce(0, 1.0); };

    struct Place
    {
        std::uint32_t next = NONE; // in the queue of its flow, or of the free ones
        std::uint16_t size = 0;
    };

    struct Queue
    {
        std::uint32_t first = NONE;
        std::uint32_t last = NONE;
        std::size_t size = 0;
    };

    [[nodiscard]] std::byte* bytesAt(const std::uint32_t place) const noexcept
    {
        return m_bytes.get() + place * m_stride;
    }

    [[nodiscard]] Message firstOf(const Key key) const
    {
        const std::uint32_t place = m_queues[key].first;
        return { key, { bytesAt(place), m_places[place].size } };
    }

    /** What the first message of the flow is charged, if the application says that it cost this. */
    [[nodiscard]] double chargeOf(const Key key, const double cost) const
    {
        if constexpr (IS_ANNOUNCED)
        {
            return static_cast<double>(m_places[m_queues[key].first].size);
        }
        else
        {
            return cost;
        }
    }

    void removeFirstOf(const Key key)
    {
        auto& queue = m_queues[key];
        const std::uint32_t place = queue.first;
        queue.first = m_places[place].next;
        --queue.size;
        --m_messages;
        m_places[place].next = m_free;
        m_free = place;
        announceFirstOf(key);
    }

    void announceFirstOf(const Key key)
    {
        if constexpr (IS_ANNOUNCED)
        {
            const auto& queue = m_queues[key];
            m_scheduler.announce(key, queue.size == 0 ? 0.0 : static_cast<double>(m_places[queue.first].size));
        }
    }

    void checkSize(const std::size_t size) const
    {
        if (size == 0 || size > m_largest)
        {
            throw std::length_error("a message is empty or larger than the largest");
        }
    }

    AnyScheduler m_scheduler;
    std::vector<Queue> m_queues;
    std::vector<Place> m_places; // those used so far
    std::uint32_t m_free = NONE;
    Room m_room;
    std::size_t m_messages = 0;
    std::size_t m_largest;
    std::size_t m_stride;
    std::unique_ptr<std::byte[]> m_bytes;
    Key m_front = 0;
};

} // namespace org::limitless::quotepress
