// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace org::limitless::quotepress {

/**
 * Keeps to a number of bytes per second, for an output that would not hold the sender back itself: an agreed rate, or
 * multicast. What is not used is lost, except for a burst. It has no clock of its own: times are given to it, in
 * nanoseconds from any start.
 *
 * The size of a message need not be known before it is taken from a scheduler: one may be sent as soon as those before
 * it are paid for. So in any time, at most rate * time + burst + one message is sent.
 */
class RateLimit
{
  public:
    /**
     * @param burst how many bytes may be made up for after a pause, and sent at once at the start. At least what the
     *              rate gives between two looks at the limit, or the rate is not reached.
     * @throws std::invalid_argument for no rate, or if the burst is worth more than an hour
     */
    RateLimit(const std::uint64_t bytesPerSecond, const std::uint64_t burst) : m_rate(bytesPerSecond)
    {
        if (bytesPerSecond == 0 || burst / bytesPerSecond >= 3'600)
        {
            throw std::invalid_argument("there must be a rate, and a burst of less than an hour");
        }
        m_burstNanos = static_cast<std::int64_t>(burst / m_rate * SECOND + burst % m_rate * SECOND / m_rate);
    }

    [[nodiscard]] bool hasRoom(const std::int64_t now) const noexcept
    {
        return m_paidAt <= now;
    }

    /** When there is room again, or was: until then the sender may idle, or better, take input. */
    [[nodiscard]] std::int64_t nextRoom() const noexcept
    {
        return m_paidAt;
    }

    /** @param bytes with all headers, if the rate counts them; below 10^10 */
    void onSent(const std::uint64_t bytes, const std::int64_t now) noexcept
    {
        if (m_paidAt < now - m_burstNanos)
        {
            m_paidAt = now - m_burstNanos;
            m_remainder = 0;
        }
        const std::uint64_t owed = bytes * SECOND + m_remainder; // so that no rounding adds up
        m_paidAt += static_cast<std::int64_t>(owed / m_rate);
        m_remainder = owed % m_rate;
    }

  private:
    static constexpr std::uint64_t SECOND = 1'000'000'000;

    std::uint64_t m_rate;
    std::int64_t m_burstNanos = 0;
    std::int64_t m_paidAt = std::numeric_limits<std::int64_t>::min(); // all that was sent is within the rate by then
    std::uint64_t m_remainder = 0;                                    // of a nanosecond, in units of 1 / m_rate
};

} // namespace org::limitless::quotepress
