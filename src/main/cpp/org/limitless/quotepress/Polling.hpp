// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cassert>
#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>

#include "org/limitless/quotepress/Popularity.hpp"

namespace org::limitless::quotepress {

/**
 * How an application is called when it is a flow's turn: so that it can make the message then, from the latest data,
 * and write it where it is to be sent from. Common to the schedulers, which have front(), pop(), schedule(),
 * unschedule() and isWaiting().
 *
 * A callback may schedule, unschedule and count any flows. If it schedules the flow that it is called for, because
 * there is more to send, the flow goes last in its line, or with DrrScheduler stays first until its quantum is spent.
 * If it finds that the flow has nothing to send after all, it calls unschedule(key) and returns 0: the next flow is
 * then called at once, and nothing is charged. If it does both, the last counts. It must not call poll(), fill(),
 * front() or pop(), which an assert checks.
 *
 * The flow that a callback is called for keeps its place until the callback is done, so that it can be charged. What
 * the callback does with it is only noted, but isWaiting() and waiting() tell what will be.
 */
template<typename AnyScheduler>
class Polling
{
  public:
    /**
     * Lets flows send, in order of their turns, until nothing waits, one cannot send or `most` have: to leave time for
     * input and other work, in which newer data may come.
     *
     * @param send called with a flow, and returns what sending took, such as the bytes, or 1 to charge all alike. 0 if
     * it could not send, as when the output is full: then this ends, and the flow keeps its place.
     * @return how many were sent
     */
    template<typename Send>
    std::size_t poll(const std::size_t most, Send&& send)
    {
        rebalanceIfDue();
        std::size_t sent = 0;
        while (sent < most)
        {
            const Result result = callNext(send);
            if (result == Result::CANNOT_SEND)
            {
                break;
            }
            sent += result == Result::SENT ? 1 : 0;
        }
        return sent;
    }

    /**
     * Fills an output buffer, such as a packet, with the messages of as many flows as there is room for. Flows are
     * charged for their bytes.
     *
     * @param write called with a flow and what is left of the output, as std::span<std::byte>. It writes the message at
     * the start of it and returns the size. 0 if it does not fit: then this ends, and the flow keeps its place for the
     * next output. So a message must fit an empty output: of one that does not, write a part and schedule the flow
     * again.
     * @return how many bytes were written
     * @throws std::length_error if a size is larger than what was left. The flow keeps its place.
     */
    template<typename Write>
    std::size_t fill(const std::span<std::byte> output, Write&& write)
    {
        rebalanceIfDue();
        std::size_t used = 0;
        const auto writeNext = [&](const Key key) {
            const auto left = output.subspan(used);
            const std::size_t size = write(key, left);
            if (size > left.size())
            {
                throw std::length_error("a message is larger than what was left of the output");
            }
            used += size;
            return size;
        };
        while (used < output.size() && callNext(writeNext) != Result::CANNOT_SEND)
        {
        }
        return used;
    }

  protected:
    /** Whether a callback is being called. */
    [[nodiscard]] bool isSending() const noexcept
    {
        return m_sending != NONE;
    }

    /**
     * To be called when a flow is scheduled that has a place already.
     *
     * @return whether the callback had unscheduled it
     */
    bool onScheduledAgain(const Key key) noexcept
    {
        const bool wasLeaving = isLeaving(key);
        if (key == m_sending)
        {
            m_next = Next::SENDS_MORE;
        }
        return wasLeaving;
    }

    /**
     * To be called when a flow is unscheduled that waits.
     *
     * @return whether it keeps its place for now, because the callback is called for it
     */
    bool onUnscheduled(const Key key) noexcept
    {
        if (key != m_sending)
        {
            return false;
        }
        m_next = Next::LEAVES;
        return true;
    }

    /** Whether a flow that has a place no longer waits, because the callback has unscheduled it. */
    [[nodiscard]] bool isLeaving(const Key key) const noexcept
    {
        return key == m_sending && m_next == Next::LEAVES;
    }

    /** How many flows have a place but no longer wait: 0 or 1. */
    [[nodiscard]] std::size_t leaving() const noexcept
    {
        return m_sending != NONE && m_next == Next::LEAVES ? 1 : 0;
    }

  private:
    static constexpr Key NONE = std::numeric_limits<Key>::max();

    enum class Result
    {
        SENT,
        NOTHING_TO_SEND, // the flow has left
        CANNOT_SEND,     // or none waits
    };

    /** What the callback wants for the flow that it is called for. */
    enum class Next
    {
        UNCHANGED, // it leaves once it has sent
        SENDS_MORE,
        LEAVES,
    };

    /** While the callback is called. Also when it throws. */
    struct Sending
    {
        AnyScheduler& scheduler;
        Polling& polling;
        Key key;
        bool isSent = false;

        Sending(AnyScheduler& of, const Key sending) : scheduler(of), polling(of), key(sending)
        {
            polling.m_sending = key;
            polling.m_next = Next::UNCHANGED;
        }

        ~Sending()
        {
            const bool isLeaving = polling.isLeaving(key);
            polling.m_sending = NONE;
            if (isLeaving && !isSent)
            {
                scheduler.unschedule(key);
            }
        }

        Sending(const Sending&) = delete;
        Sending& operator=(const Sending&) = delete;
    };

    void rebalanceIfDue()
    {
        auto& scheduler = static_cast<AnyScheduler&>(*this);
        assert(!isSending() && "a callback must not call poll(), fill(), front() or pop()");
        if constexpr (requires { scheduler.rebalanceItself(); })
        {
            scheduler.rebalanceItself();
        }
        else if constexpr (requires { scheduler.rebalance(); })
        {
            if (scheduler.isRebalanceDue() && scheduler.popularity().rebalancesItself())
            {
                scheduler.rebalance();
            }
        }
    }

    template<typename Send>
    Result callNext(Send& send)
    {
        auto& scheduler = static_cast<AnyScheduler&>(*this);
        const auto key = scheduler.front();
        if (!key)
        {
            return Result::CANNOT_SEND;
        }
        double cost = 0.0;
        {
            Sending sending(scheduler, *key);
            cost = static_cast<double>(send(*key));
            sending.isSent = cost > 0.0;
        }
        if (!(cost > 0.0))
        {
            return scheduler.isWaiting(*key) ? Result::CANNOT_SEND : Result::NOTHING_TO_SEND;
        }
        scheduler.pop(cost);
        if (m_next == Next::SENDS_MORE)
        {
            scheduler.schedule(*key);
        }
        return Result::SENT;
    }

    Key m_sending = NONE;
    Next m_next = Next::UNCHANGED;
};

} // namespace org::limitless::quotepress
