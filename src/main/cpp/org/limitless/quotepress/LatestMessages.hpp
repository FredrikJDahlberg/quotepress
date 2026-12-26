// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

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

#include "org/limitless/quotepress/FlowClass.hpp"
#include "org/limitless/quotepress/Message.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace org::limitless::quotepress {

/**
 * Conflates: a newer message of a flow replaces one that waits, which is then never sent. For messages that are useless
 * when late and complete by themselves. Not for those that carry only changes, unless write() merges them, nor for
 * those of which none may be left out: see AllMessages.
 *
 * Each flow has a place for its bytes, allocated when this is made. A message is copied into it, so an application that
 * can make its messages when it is their turn, from data that it has, does better with a scheduler alone.
 *
 * @tparam AnyScheduler WheelScheduler, DrrScheduler or a Scheduler
 */
template<typename AnyScheduler = WheelScheduler>
class LatestMessages
{
    static_assert(
        !requires(AnyScheduler scheduler) { scheduler.announce(0, 1.0); },
        "this scheduler must be told what messages cost before they are sent: use AllMessages");

  public:
    /**
     * It asks for keyCount * largest bytes, rounded up to 64 for each flow. Most systems provide them only as they are
     * first used.
     *
     * @throws std::invalid_argument for no flows, unusable settings or a largest size of 0 or above MAX_MESSAGE_SIZE
     */
    LatestMessages(const std::size_t keyCount, const std::size_t largest, const Settings& settings = {}) :
      LatestMessages(AnyScheduler(keyCount, settings), keyCount, largest)
    {}

    /** For a Scheduler, whose flows are in classes. */
    LatestMessages(const std::vector<FlowClass>& classes, const std::size_t largest)
        requires std::constructible_from<AnyScheduler, const std::vector<FlowClass>&>
      : LatestMessages(AnyScheduler(classes), flowsIn(classes), largest)
    {}

    /**
     * Copies a message, in place of one that waits. After an empty one, the flow has nothing to send.
     *
     * @return whether there was one
     * @throws std::length_error if it is larger than the largest. What waits is left as it was.
     */
    bool offer(const Key key, const std::span<const std::byte> bytes)
    {
        assert(key < m_sizes.size() && "there is no such flow");
        checkSize(bytes.size());
        if (!bytes.empty())
        {
            std::memcpy(placeOf(key), bytes.data(), bytes.size());
        }
        return keep(key, bytes.size());
    }

    /**
     * Lets the caller write the message where it is kept: to encode it there, or to merge changes into what waits.
     *
     * @param write called with the place, as std::span<std::byte> of the largest size, and the size of the message that
     *              waits there, 0 for none. It returns the new size, 0 if nothing is
     *              to be sent any more.
     * @return whether there was a message waiting
     * @throws std::length_error if the new size is larger than the largest
     */
    template<typename Write>
    bool write(const Key key, Write&& write)
    {
        const std::size_t waiting = m_scheduler.isWaiting(key) ? m_sizes[key] : 0;
        const std::size_t size = write(std::span(placeOf(key), m_largest), waiting);
        checkSize(size);
        return keep(key, size);
    }

    /**
     * The message to send now, or nothing if none waits. It stays until pop(), so if the output cannot take it, a newer
     * one can still replace it. The bytes are valid until then, or until the next message of the same flow.
     */
    [[nodiscard]] std::optional<Message> front()
    {
        const auto front = m_scheduler.front();
        if (!front)
        {
            return std::nullopt;
        }
        return messageOf(*front);
    }

    /**
     * Lets messages be sent, as Polling::poll() does for flows.
     *
     * @param send called with a Message, and returns what sending took, or 0 if it could not
     */
    template<typename Send>
    std::size_t poll(const std::size_t most, Send&& send)
    {
        return m_scheduler.poll(most, [&](const Key key) {
            Sending sending(*this, key);
            const auto cost = static_cast<double>(send(messageOf(key)));
            sending.isSent = cost > 0.0;
            return cost;
        });
    }

    /**
     * Removes the message that the last front() gave, or a newer one of the same flow.
     *
     * @param cost 1 to charge all alike, or the size for shares of the bytes
     */
    void pop(const double cost = 1.0)
    {
        m_scheduler.pop(cost);
    }

    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_scheduler.waiting();
    }

    /**
     * How many messages of a flow were never sent as they were, because a newer one replaced them or was merged into
     * them. Those that are replaced between front() and pop() count, although they may have been sent.
     */
    [[nodiscard]] std::uint64_t replacedOf(const Key key) const
    {
        assert(key < m_sizes.size() && "there is no such flow");
        return m_replacedOf[key];
    }

    /** The same for all flows together. */
    [[nodiscard]] std::uint64_t replaced() const noexcept
    {
        return m_replaced;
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
    static constexpr Key NONE = std::numeric_limits<Key>::max(); // no flow has it

    LatestMessages(AnyScheduler&& scheduler, const std::size_t keyCount, const std::size_t largest) :
      m_scheduler(std::move(scheduler)),
      m_sizes(keyCount),
      m_replacedOf(keyCount),
      m_largest(largest),
      m_stride((largest + 63) / 64 * 64)
    {
        if (largest == 0 || largest > MAX_MESSAGE_SIZE || m_stride > std::numeric_limits<std::size_t>::max() / keyCount)
        {
            throw std::invalid_argument("the largest size is out of range");
        }
        m_bytes = std::make_unique_for_overwrite<std::byte[]>(keyCount * m_stride);
    }

    [[nodiscard]] Message messageOf(const Key key) const
    {
        return { key, { placeOf(key), m_sizes[key] } };
    }

    [[nodiscard]] std::byte* placeOf(const Key key) const noexcept
    {
        return m_bytes.get() + key * m_stride;
    }

    void checkSize(const std::size_t size) const
    {
        if (size > m_largest)
        {
            throw std::length_error("a message is larger than the largest");
        }
    }

    bool keep(const Key key, const std::size_t size)
    {
        const bool isWaiting = m_scheduler.isWaiting(key);
        if (key == m_sending)
        {
            m_sending = NONE; // whether the one before is left out depends on whether it can be sent
        }
        else if (isWaiting)
        {
            addReplaced(key);
        }
        if (size == 0)
        {
            m_scheduler.unschedule(key);
            return isWaiting;
        }
        m_sizes[key] = static_cast<std::uint16_t>(size);
        m_scheduler.schedule(key);
        return isWaiting;
    }

    void addReplaced(const Key key)
    {
        ++m_replacedOf[key];
        ++m_replaced;
    }

    /** While a message is being sent. Also when the callback throws. */
    struct Sending
    {
        LatestMessages& messages;
        Key key;
        bool isSent = false;

        Sending(LatestMessages& of, const Key sent) : messages(of), key(sent)
        {
            messages.m_sending = key;
        }

        ~Sending()
        {
            if (!isSent && messages.m_sending == NONE)
            {
                messages.addReplaced(key); // there is a newer one
            }
            messages.m_sending = NONE;
        }

        Sending(const Sending&) = delete;
        Sending& operator=(const Sending&) = delete;
    };

    AnyScheduler m_scheduler;
    std::vector<std::uint16_t> m_sizes;
    std::vector<std::uint64_t> m_replacedOf;
    std::uint64_t m_replaced = 0;
    Key m_sending = NONE; // by poll(), until there is a newer one of the same flow
    std::size_t m_largest;
    std::size_t m_stride;
    std::unique_ptr<std::byte[]> m_bytes;
};

} // namespace org::limitless::quotepress
