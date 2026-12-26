// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <array>
#include <cassert>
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
 * Flows that take turns, one message each for every round, without weights, quantums or deficit counters. For flows of
 * which too little is counted to tell them apart, and whose messages are of about the same size. A flow waits for no
 * more than one message of each other flow, or two of them while flows are counted.
 */
class RoundRobin : public Polling<RoundRobin>
{
  public:
    /** @throws std::invalid_argument for no flows */
    explicit RoundRobin(const std::size_t keyCount) : m_slots(keyCount)
    {
        if (keyCount == 0 || keyCount >= NONE)
        {
            throw std::invalid_argument("there must be at least one key, and fewer than 2^32 - 1");
        }
    }

    /**
     * To be called when a flow has something to send. If it waits already, it keeps its place.
     *
     * @return whether it did not wait already
     */
    bool schedule(const Key key)
    {
        assert(key < m_slots.size() && "there is no such flow");
        if (m_slots[key].line != Line::NONE)
        {
            return onScheduledAgain(key);
        }
        append(key, Line::USUAL);
        ++m_waiting;
        return true;
    }

    /**
     * To be called when a flow has nothing to send after all. Not for the flow that front() gave, between front() and
     * pop(); poll() and fill() allow it.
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
        assert(!isSending() && "a callback must not call poll(), fill(), front() or pop()");
        if (m_waiting == 0)
        {
            return std::nullopt;
        }
        const Key counted = m_lines[index(Line::COUNTED)].first;
        const Key usual = m_lines[index(Line::USUAL)].first;
        m_isFrontCounted = counted != NONE && (usual == NONE || !m_wasCounted);
        m_front = m_isFrontCounted ? counted : usual;
        return m_front;
    }

    /** To be called when the flow that the last front() gave has sent. Once for each front() that gave one. */
    void pop(const double /* cost */ = 1.0)
    {
        assert(!isSending() && "a callback must not call poll(), fill(), front() or pop()");
        assert(m_slots[m_front].line != Line::NONE && "pop() without front()");
        m_wasCounted = m_isFrontCounted;
        leave(m_front);
    }

    [[nodiscard]] bool isWaiting(const Key key) const
    {
        assert(key < m_slots.size() && "there is no such flow");
        return m_slots[key].line != Line::NONE && !isLeaving(key);
    }

    /** How many flows wait. */
    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_waiting - leaving();
    }

    /**
     * If the flow waits, it goes before those that were not counted, as when somebody has just shown interest in it.
     * They still get every other turn, however much is counted. Nothing is remembered.
     */
    void count(const Key key, const double /* amount */ = 1.0)
    {
        assert(key < m_slots.size() && "there is no such flow");
        if (m_slots[key].line == Line::USUAL)
        {
            remove(key);
            append(key, Line::COUNTED);
        }
    }

  private:
    static constexpr Key NONE = std::numeric_limits<Key>::max();

    enum class Line : std::uint8_t
    {
        USUAL,
        COUNTED,
        NONE,
    };

    struct Slot
    {
        Key previous = RoundRobin::NONE;
        Key next = RoundRobin::NONE;
        Line line = Line::NONE;
    };

    struct Ends
    {
        Key first = NONE;
        Key last = NONE;
    };

    [[nodiscard]] static constexpr std::size_t index(const Line line) noexcept
    {
        return static_cast<std::size_t>(line);
    }

    void append(const Key key, const Line line)
    {
        auto& ends = m_lines[index(line)];
        m_slots[key] = { ends.last, NONE, line };
        (ends.last != NONE ? m_slots[ends.last].next : ends.first) = key;
        ends.last = key;
    }

    void remove(const Key key)
    {
        const auto& slot = m_slots[key];
        auto& ends = m_lines[index(slot.line)];
        (slot.previous != NONE ? m_slots[slot.previous].next : ends.first) = slot.next;
        (slot.next != NONE ? m_slots[slot.next].previous : ends.last) = slot.previous;
    }

    void leave(const Key key)
    {
        remove(key);
        m_slots[key].line = Line::NONE;
        --m_waiting;
    }

    std::vector<Slot> m_slots;
    std::array<Ends, 2> m_lines{};
    std::size_t m_waiting = 0;
    Key m_front = 0;
    bool m_isFrontCounted = false;
    bool m_wasCounted = false; // the last that was sent
};

} // namespace org::limitless::quotepress
