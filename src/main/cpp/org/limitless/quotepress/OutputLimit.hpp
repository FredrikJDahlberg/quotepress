// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <cstddef>

namespace org::limitless::quotepress {

/**
 * How many bytes may be on their way out at once. What is in the output queue can no longer be replaced, so the queue
 * should be short, but never empty while messages wait. This finds the length by itself: it grows when the output ran
 * dry, and shrinks by what was never used, as Linux does for network cards (byte queue limits). A
 * message may be sent while there is any room, so the last one can go beyond the limit.
 */
class OutputLimit
{
  public:
    [[nodiscard]] bool hasRoom() const noexcept
    {
        return m_inFlight < m_limit;
    }

    void onSent(const std::size_t bytes) noexcept
    {
        m_inFlight += bytes;
        m_wasFull = m_wasFull || !hasRoom();
    }

    /**
     * @param bytes     how many the output has finished since the last call; not more than are on their way
     * @param isWaiting whether there are more to send
     */
    void onCompleted(const std::size_t bytes, const bool isWaiting) noexcept
    {
        m_inFlight -= std::min(bytes, m_inFlight);
        m_lowest = std::min(m_lowest, m_inFlight);
        if (m_inFlight == 0 && isWaiting && m_wasFull)
        {
            m_limit += std::max<std::size_t>(bytes, 1); // the limit held back what the output had time for
            restart();
        }
        else if (++m_calls == WINDOW)
        {
            m_limit -= std::min(m_lowest, m_limit - 1);
            restart();
        }
        m_wasFull = !hasRoom();
    }

    [[nodiscard]] std::size_t limit() const noexcept
    {
        return m_limit;
    }

    [[nodiscard]] std::size_t inFlight() const noexcept
    {
        return m_inFlight;
    }

  private:
    static constexpr std::size_t WINDOW = 100; // calls to look back before shrinking

    void restart() noexcept
    {
        m_calls = 0;
        m_lowest = m_limit;
    }

    std::size_t m_limit = 1;
    std::size_t m_inFlight = 0;
    std::size_t m_lowest = 1; // of what was left on its way, in this window
    std::size_t m_calls = 0;
    bool m_wasFull = false;
};

} // namespace org::limitless::quotepress
