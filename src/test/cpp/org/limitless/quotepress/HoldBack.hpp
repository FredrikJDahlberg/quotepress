// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <optional>
#include <stdexcept>
#include <vector>

#include "org/limitless/quotepress/Message.hpp"

namespace org::limitless::quotepress {

/**
 * Conflation with a fixed hold-back time, alike for all keys, to compare the schedulers with. Time is divided into
 * periods of the same length, the same for all keys. The first update of a key in a period is let through at once.
 * Those that follow in the period are held back, and leave as one message at its end. So a key has at most two messages
 * for each period, however popular it is.
 *
 * What was let through is sent in the order it came and is not merged any more: the period has to be long enough for
 * the output to keep up.
 */
class HoldBack
{
  public:
    /** @throws std::invalid_argument for no keys, or a period that is not above 0 */
    HoldBack(const std::size_t keyCount, const double period) : m_period(period), m_states(keyCount, State::IDLE)
    {
        if (keyCount == 0 || !(period > 0.0))
        {
            throw std::invalid_argument("there must be at least one key, and the period must be above 0");
        }
    }

    /** @return whether this makes a new message, instead of being merged into the one that is held back */
    bool update(const Key key, const double now)
    {
        assert(now <= nextEnd() && "a period that has ended must be ended first");
        auto& state = m_states[key];
        switch (state)
        {
            case State::IDLE:
                state = State::OPEN;
                m_periods.push_back({ (std::floor(now / m_period) + 1.0) * m_period, key });
                m_ready.push_back(key);
                return true;
            case State::OPEN:
                state = State::HOLDING;
                return true;
            case State::HOLDING:
                break;
        }
        return false;
    }

    /** When the period ends of the next key that had an update in it; infinity if there is none. */
    [[nodiscard]] double nextEnd() const
    {
        return m_periods.empty() ? std::numeric_limits<double>::infinity() : m_periods.front().end;
    }

    /** Ends the period for that key, and lets through what was held back of it. */
    void endPeriod()
    {
        const Key key = m_periods.front().key;
        m_periods.pop_front();
        if (m_states[key] == State::HOLDING)
        {
            m_ready.push_back(key);
        }
        m_states[key] = State::IDLE;
    }

    /** The key of the next message to send, or nothing if none was let through. */
    [[nodiscard]] std::optional<Key> front() const
    {
        return m_ready.empty() ? std::nullopt : std::optional(m_ready.front());
    }

    void pop()
    {
        m_ready.pop_front();
    }

    /** How many messages were let through and not sent. */
    [[nodiscard]] std::size_t waiting() const noexcept
    {
        return m_ready.size();
    }

  private:
    enum class State : std::uint8_t
    {
        IDLE,
        OPEN, // in a period, with nothing held back
        HOLDING,
    };

    struct Period
    {
        double end;
        Key key;
    };

    double m_period;
    std::vector<State> m_states;
    std::deque<Period> m_periods; // by when they end, as updates come in the order of time
    std::deque<Key> m_ready;
};

} // namespace org::limitless::quotepress
