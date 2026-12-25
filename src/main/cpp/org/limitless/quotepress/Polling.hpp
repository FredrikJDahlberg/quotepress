#pragma once

#include <cstddef>
#include <limits>
#include <span>
#include <stdexcept>

#include "org/limitless/quotepress/Popularity.hpp"

namespace org::limitless::quotepress {

/**
 * How an application is called when it is a key's turn: so that it can make the message then, from the latest data, and
 * write it where it is to be sent from. Common to the schedulers, which have front(), pop(), schedule(), unschedule()
 * and isWaiting().
 *
 * A callback may schedule and count any keys. If it schedules the key that it is called for, because there is more to
 * send, the key goes last in its line, or with DrrScheduler stays first until its quantum is spent. If it finds that
 * the key has nothing to send after all, it calls unschedule(key) and returns 0: the next key is then called at once,
 * and nothing is charged. It must not call poll(), fill(), front() or pop().
 */
template<typename AnyScheduler>
class Polling
{
  public:
    /**
     * Lets keys send, in order of their turns, until nothing waits, one cannot send or `most` have: to leave time for
     * input and other work, in which newer data may come.
     *
     * @param send called with a key, and returns what sending took, such as the bytes, or 1 to charge all alike. 0 if
     * it could not send, as when the output is full: then this ends, and the key keeps its place.
     * @return how many were sent
     */
    template<typename Send>
    std::size_t poll(const std::size_t most, Send&& send)
    {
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
     * Fills an output buffer, such as a packet, with the messages of as many keys as there is room for. Keys are
     * charged for their bytes.
     *
     * @param write called with a key and what is left of the output, as std::span<std::byte>. It writes the message at
     * the start of it and returns the size. 0 if it does not fit: then this ends, and the key keeps its place for the
     * next output. So a message must fit an empty output: of one that does not, write a part and schedule the key
     * again.
     * @return how many bytes were written
     * @throws std::length_error if a size is larger than what was left. The key keeps its place.
     */
    template<typename Write>
    std::size_t fill(const std::span<std::byte> output, Write&& write)
    {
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
    /** To be called when a key is scheduled that waits already. */
    void onScheduledAgain(const Key key) noexcept
    {
        m_hasMore = m_hasMore || key == m_sending;
    }

  private:
    static constexpr Key NONE = std::numeric_limits<Key>::max();

    enum class Result
    {
        SENT,
        NOTHING_TO_SEND, // the key has left
        CANNOT_SEND,     // or none waits
    };

    /** Also when the callback throws. */
    struct Sending
    {
        Key& key;

        ~Sending()
        {
            key = NONE;
        }
    };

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
            const Sending sending{ m_sending = *key };
            m_hasMore = false;
            cost = static_cast<double>(send(*key));
        }
        if (!scheduler.isWaiting(*key))
        {
            return cost > 0.0 ? Result::SENT : Result::NOTHING_TO_SEND;
        }
        if (!(cost > 0.0))
        {
            return Result::CANNOT_SEND;
        }
        scheduler.pop(cost);
        if (m_hasMore)
        {
            scheduler.schedule(*key);
        }
        return Result::SENT;
    }

    Key m_sending = NONE;
    bool m_hasMore = false;
};

} // namespace org::limitless::quotepress
