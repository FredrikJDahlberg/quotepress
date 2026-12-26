// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <cstdint>

namespace org::limitless::quotepress {

/**
 * The largest cost of late, which quantums are in proportion to. One large message then makes for long bursts only for
 * a while.
 *
 * It changes only where a round starts, so that all flows have their quantums of a round from the same cost, and no
 * flow gains or loses by where it is in the round. A cost counts for at least the given number of rounds after it was
 * seen, in which the flow can pay for it, and for no more than about twice as many.
 */
class RecentLargest
{
  public:
    /** @param rounds above 0 */
    explicit RecentLargest(const std::uint32_t rounds) noexcept : m_rounds(rounds)
    {}

    void see(const double cost) noexcept
    {
        m_seen = std::max(m_seen, cost);
    }

    void startRound() noexcept
    {
        const double largest = std::max(m_seen, m_before);
        m_value = largest > 0.0 ? largest : m_value; // if nothing was sent, it stays
        if (++m_started >= m_rounds)
        {
            m_before = m_seen;
            m_seen = 0.0;
            m_started = 0;
        }
    }

    /** For this round. */
    [[nodiscard]] double value() const noexcept
    {
        return m_value;
    }

    /** Also with what was seen in this round. */
    [[nodiscard]] double latest() const noexcept
    {
        return std::max({ m_value, m_seen, m_before });
    }

  private:
    double m_value = 1.0;
    double m_seen = 0.0;   // since the last m_rounds rounds were over
    double m_before = 0.0; // in those
    std::uint32_t m_rounds;
    std::uint32_t m_started = 0;
};

} // namespace org::limitless::quotepress
