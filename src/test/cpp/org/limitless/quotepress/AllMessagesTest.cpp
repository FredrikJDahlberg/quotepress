#include "org/limitless/quotepress/AllMessages.hpp"

#include <gtest/gtest.h>

#include <cstddef>
#include <deque>
#include <random>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/Scheduler.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace org::limitless::quotepress {
namespace {

std::span<const std::byte> bytesOf(const std::string_view text)
{
    return std::as_bytes(std::span(text));
}

std::string textOf(const Message& message)
{
    return { reinterpret_cast<const char*>(message.bytes.data()), message.bytes.size() };
}

template<typename AnyScheduler>
class EveryMessage : public testing::Test
{};

using Schedulers = testing::Types<Scheduler, WheelScheduler, DrrScheduler>;
TYPED_TEST_SUITE(EveryMessage, Schedulers);

TYPED_TEST(EveryMessage, IsSentInOrder)
{
    AllMessages<TypeParam> messages(2, 10, { .messages = 5 });
    EXPECT_FALSE(messages.front());
    for (const char* const text : { "first", "2nd", "third" })
    {
        EXPECT_TRUE(messages.offer(1, bytesOf(text)));
    }
    EXPECT_EQ(messages.waitingOf(1), 3u);
    std::vector<std::string> sent;
    while (const auto message = messages.front())
    {
        EXPECT_EQ(message->key, 1u);
        sent.push_back(textOf(*message));
        messages.pop();
    }
    EXPECT_EQ(sent, (std::vector<std::string>{ "first", "2nd", "third" }));
    EXPECT_EQ(messages.waiting(), 0u);
}

TYPED_TEST(EveryMessage, IsRefusedWithoutRoomAndNoneIsLost)
{
    AllMessages<TypeParam> messages(2, 10, { .messages = 3, .perKey = 2 });
    EXPECT_TRUE(messages.offer(0, bytesOf("a")));
    EXPECT_TRUE(messages.offer(0, bytesOf("b")));
    EXPECT_FALSE(messages.offer(0, bytesOf("c"))); // its own limit
    EXPECT_TRUE(messages.offer(1, bytesOf("d")));
    EXPECT_FALSE(messages.offer(1, bytesOf("e"))); // that of all
    EXPECT_FALSE(messages.write(1, [](std::span<std::byte>) -> std::size_t { throw std::logic_error("no place"); }));
    std::vector<std::string> sent(2);
    const auto send = [&](const Message& message) {
        sent[message.key] += textOf(message);
        return 1;
    };
    EXPECT_EQ(messages.poll(1, send), 1u);
    EXPECT_TRUE(messages.offer(sent[0].empty() ? 1 : 0, bytesOf("f")));
    EXPECT_EQ(messages.poll(10, send), 3u);
    EXPECT_TRUE(sent == (std::vector<std::string>{ "abf", "d" }) || sent == (std::vector<std::string>{ "ab", "df" }));
}

TYPED_TEST(EveryMessage, StaysUntilItIsSent)
{
    AllMessages<TypeParam> messages(1, 10, { .messages = 2 });
    ASSERT_TRUE(messages.offer(0, bytesOf("a")));
    EXPECT_EQ(messages.poll(5, [](const Message&) { return 0; }), 0u);
    EXPECT_THROW(messages.poll(5, [](const Message&) -> int { throw std::runtime_error("no connection"); }),
                 std::runtime_error);
    EXPECT_THROW((void)messages.write(0, [](std::span<std::byte>) { return std::size_t{ 11 }; }), std::length_error);
    EXPECT_THROW((void)messages.write(0, [](std::span<std::byte>) { return std::size_t{ 0 }; }), std::length_error);
    EXPECT_EQ(messages.waiting(), 1u);
    EXPECT_TRUE(messages.offer(0, bytesOf("b"))); // those that failed took no room
    std::string sent;
    messages.poll(5, [&](const Message& message) {
        sent += textOf(message);
        return 1;
    });
    EXPECT_EQ(sent, "ab");
}

TYPED_TEST(EveryMessage, OfAKeyThatIsNotPopularGetsBetweenThoseOfOneThatIs)
{
    AllMessages<TypeParam> messages(2, 10, { .messages = 1'000 }, { .buckets = 1 });
    for (int i = 0; i < 900; ++i)
    {
        ASSERT_TRUE(messages.offer(0, bytesOf("many")));
    }
    ASSERT_TRUE(messages.offer(1, bytesOf("one")));
    messages.poll(4, [](const Message&) { return 1; });
    EXPECT_EQ(messages.waitingOf(1), 0u);
}

// Against a queue for each key, with sends that are refused, offers during a send, both ways of sending and rebalances.
TYPED_TEST(EveryMessage, ArrivesWholeAndOnce)
{
    constexpr std::size_t KEYS = 30;
    constexpr std::size_t LARGEST = 100;
    constexpr std::size_t ROOM = 60;
    constexpr std::size_t PER_KEY = 20;
    std::mt19937 random(12);
    AllMessages<TypeParam> messages(KEYS, LARGEST, { .messages = ROOM, .perKey = PER_KEY }, { .historyPerKey = 3 });
    std::vector<std::deque<std::string>> expected(KEYS);
    std::size_t waiting = 0;
    int refused = 0;
    int sent = 0;
    const auto offer = [&] {
        const Key key = random() % (1 + random() % KEYS);
        const std::string text(1 + random() % LARGEST, static_cast<char>('a' + random() % 26));
        const bool isRoom = waiting < ROOM && expected[key].size() < PER_KEY;
        ASSERT_EQ(messages.offer(key, bytesOf(text)), isRoom);
        if (isRoom)
        {
            expected[key].push_back(text);
            ++waiting;
        }
        refused += isRoom ? 0 : 1;
        messages.count(key);
    };
    const auto check = [&](const Message& message) {
        ASSERT_FALSE(expected[message.key].empty());
        ASSERT_EQ(textOf(message), expected[message.key].front());
        expected[message.key].pop_front();
        --waiting;
        ++sent;
    };
    for (int i = 0; i < 100'000 && !testing::Test::HasFatalFailure(); ++i)
    {
        for (int more = static_cast<int>(random() % (i / 1'000 % 2 == 0 ? 4 : 2)); more > 0; --more)
        {
            offer();
        }
        if (messages.isRebalanceDue())
        {
            messages.rebalance();
        }
        if (random() % 2 == 0)
        {
            if (const auto message = messages.front())
            {
                const auto size = static_cast<double>(message->bytes.size());
                offer(); // while it is on its way, and before its place is free
                check(*message);
                messages.pop(size);
            }
        }
        else
        {
            messages.poll(random() % 3, [&](const Message& message) -> std::size_t {
                const std::size_t size = message.bytes.size();
                offer();
                if (random() % 4 == 0)
                {
                    return 0;
                }
                check(message);
                return size;
            });
        }
        ASSERT_EQ(messages.waiting(), waiting);
    }
    while (const auto message = messages.front())
    {
        check(*message);
        messages.pop();
    }
    EXPECT_EQ(waiting, 0u);
    EXPECT_GT(refused, 1'000);
    EXPECT_GT(sent, 50'000);
}

TEST(AllMessages, RejectsWhatIsOutOfRange)
{
    EXPECT_THROW(AllMessages(0, 10, { .messages = 1 }), std::invalid_argument);
    EXPECT_THROW(AllMessages(1, 0, { .messages = 1 }), std::invalid_argument);
    EXPECT_THROW(AllMessages(1, MAX_MESSAGE_SIZE + 1, { .messages = 1 }), std::invalid_argument);
    EXPECT_THROW(AllMessages(1, 10, { .messages = 0 }), std::invalid_argument);
    EXPECT_THROW(AllMessages(1, 10, { .messages = 1, .perKey = 0 }), std::invalid_argument);
    AllMessages messages(1, 3, { .messages = 1 });
    EXPECT_THROW((void)messages.offer(0, bytesOf("abcd")), std::length_error);
    EXPECT_THROW((void)messages.offer(0, {}), std::length_error);
}

} // namespace
} // namespace org::limitless::quotepress
