// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#include "org/limitless/quotepress/LatestMessages.hpp"
#include "org/limitless/quotepress/DrrScheduler.hpp" // sends equal flows in the order they came
#include "org/limitless/quotepress/WheelScheduler.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace org::limitless::quotepress {
namespace {

std::span<const std::byte> bytesOf(const std::string_view text)
{
    return std::as_bytes(std::span(text));
}

std::string textOf(const std::span<const std::byte> bytes)
{
    return { reinterpret_cast<const char*>(bytes.data()), bytes.size() };
}

TEST(LatestMessages, SendsTheLatestWhateverItsSize)
{
    LatestMessages<DrrScheduler> scheduler(2, 10);
    EXPECT_FALSE(scheduler.front());
    EXPECT_FALSE(scheduler.offer(0, bytesOf("long text!")));
    EXPECT_FALSE(scheduler.offer(1, bytesOf("x")));
    EXPECT_TRUE(scheduler.offer(0, bytesOf("short")));
    EXPECT_EQ(textOf(scheduler.front()->bytes), "short");
    scheduler.pop();
    EXPECT_EQ(scheduler.front()->key, 1u);
    EXPECT_EQ(textOf(scheduler.front()->bytes), "x");
    scheduler.pop();
    EXPECT_FALSE(scheduler.front());
    EXPECT_EQ(scheduler.waiting(), 0u);
}

TEST(LatestMessages, AMessageThatCouldNotBeSentCanStillBeReplaced)
{
    LatestMessages<DrrScheduler> scheduler(3, 10);
    scheduler.offer(1, bytesOf("old"));
    scheduler.offer(2, bytesOf("other"));
    EXPECT_EQ(textOf(scheduler.front()->bytes), "old");
    EXPECT_TRUE(scheduler.offer(1, bytesOf("new")));
    EXPECT_EQ(textOf(scheduler.front()->bytes), "new");
    scheduler.pop();
    EXPECT_EQ(scheduler.front()->key, 2u);
}

TEST(LatestMessages, MergesInPlace)
{
    LatestMessages scheduler(1, 6);
    const auto append = [&](const std::string_view text) {
        return scheduler.write(0, [&](const std::span<std::byte> place, const std::size_t size) {
            if (size + text.size() <= place.size())
            {
                std::ranges::copy(bytesOf(text), place.begin() + static_cast<std::ptrdiff_t>(size));
            }
            return size + text.size();
        });
    };
    EXPECT_FALSE(append("ab"));
    EXPECT_TRUE(append("cdef"));
    EXPECT_THROW(append("g"), std::length_error);
    EXPECT_EQ(textOf(scheduler.front()->bytes), "abcdef");
    scheduler.pop();
    EXPECT_FALSE(append("x")); // nothing is left of what was sent
    EXPECT_EQ(textOf(scheduler.front()->bytes), "x");
}

TEST(LatestMessages, RejectsSizesOutOfRange)
{
    EXPECT_THROW(LatestMessages(1, 0), std::invalid_argument);
    EXPECT_THROW(LatestMessages(1, MAX_MESSAGE_SIZE + 1), std::invalid_argument);
    EXPECT_THROW(LatestMessages(0, 10), std::invalid_argument);
    LatestMessages scheduler(1, 3);
    scheduler.offer(0, bytesOf("abc"));
    EXPECT_THROW(scheduler.offer(0, bytesOf("defg")), std::length_error);
    EXPECT_EQ(textOf(scheduler.front()->bytes), "abc");
}

TEST(LatestMessages, TakesTheLargestUdpPayload)
{
    EXPECT_EQ(MAX_MESSAGE_SIZE, 65'507u);
    LatestMessages<DrrScheduler> scheduler(2, MAX_MESSAGE_SIZE);
    const std::string first(MAX_MESSAGE_SIZE, 'a');
    const std::string second(MAX_MESSAGE_SIZE, 'b');
    scheduler.offer(0, bytesOf(first));
    scheduler.offer(1, bytesOf(second));
    EXPECT_EQ(textOf(scheduler.front()->bytes), first);
    scheduler.pop();
    EXPECT_EQ(textOf(scheduler.front()->bytes), second);
}

// Against a plain map of the latest messages, with sends that are put off, offers in between and rebalances.
TEST(LatestMessages, KeepsEveryMessageWhole)
{
    constexpr std::size_t KEYS = 40;
    constexpr std::size_t LARGEST = 100;
    std::mt19937 random(11);
    LatestMessages scheduler(KEYS, LARGEST, { .historyPerKey = 3 });
    std::map<Key, std::string> latest;
    std::size_t sent = 0;
    for (int i = 0; i < 100'000; ++i)
    {
        const Key key = random() % KEYS;
        const std::string text(random() % (LARGEST + 1), static_cast<char>('a' + random() % 26));
        EXPECT_EQ(scheduler.offer(key, bytesOf(text)), latest.contains(key));
        if (text.empty())
        {
            latest.erase(key);
        }
        else
        {
            latest[key] = text;
        }
        scheduler.count(key * key % KEYS);
        const auto front = scheduler.front();
        ASSERT_EQ(front.has_value(), !latest.empty());
        if (!front)
        {
            continue;
        }
        const Key first = front->key;
        const Key other = random() % KEYS;
        scheduler.offer(other, bytesOf("between"));
        latest[other] = "between";
        scheduler.count(random() % KEYS, 1 + random() % 9);
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        if (random() % 2 == 0)
        {
            ASSERT_EQ(textOf(front->bytes).substr(0, first == other ? 0 : LARGEST),
                      first == other ? "" : latest[first]);
            scheduler.pop(static_cast<double>(front->bytes.size() + 1));
            ASSERT_EQ(latest.erase(first), 1u);
            ++sent;
        }
        ASSERT_EQ(scheduler.waiting(), latest.size());
    }
    while (const auto front = scheduler.front())
    {
        ASSERT_EQ(textOf(front->bytes), latest.at(front->key));
        latest.erase(front->key);
        scheduler.pop();
    }
    EXPECT_TRUE(latest.empty());
    EXPECT_GT(sent, 40'000u);
}

TEST(LatestMessages, AnEmptyMessageLeavesNothingToSend)
{
    LatestMessages messages(2, 10);
    EXPECT_FALSE(messages.offer(0, {}));
    EXPECT_EQ(messages.waiting(), 0u);
    messages.offer(0, bytesOf("undone"));
    messages.offer(1, bytesOf("b"));
    EXPECT_TRUE(messages.write(0, [](std::span<std::byte>, std::size_t) { return std::size_t{ 0 }; }));
    std::vector<Key> sent;
    messages.poll(10, [&](const auto& message) {
        sent.push_back(message.key);
        return message.bytes.size();
    });
    EXPECT_EQ(sent, std::vector<Key>{ 1 });
    EXPECT_EQ(messages.waiting(), 0u);
}

// A message that comes for a key while its last one is being sent is not lost.
TEST(LatestMessages, PollSendsWhatComesMeanwhile)
{
    LatestMessages<WheelScheduler> messages(3, 10);
    messages.offer(0, bytesOf("a"));
    messages.offer(1, bytesOf("b"));
    std::vector<std::string> sent;
    const auto send = [&](const auto& message) {
        sent.push_back(std::to_string(message.key) + textOf(message.bytes));
        if (sent.size() == 1)
        {
            messages.offer(message.key, bytesOf("newer"));
        }
        return message.bytes.size();
    };
    EXPECT_EQ(messages.poll(1, send), 1u);
    EXPECT_EQ(messages.waiting(), 2u);
    EXPECT_EQ(messages.poll(10, send), 2u);
    std::ranges::sort(sent);
    EXPECT_TRUE(sent == (std::vector<std::string>{ "0a", "0newer", "1b" }) ||
                sent == (std::vector<std::string>{ "0a", "1b", "1newer" }));
}

// As when a book is emptied and quoted again while its message is sent.
TEST(LatestMessages, KeepsWhatComesAfterAnEmptyMessageWhileSending)
{
    LatestMessages messages(2, 10);
    messages.offer(0, bytesOf("old"));
    EXPECT_EQ(messages.poll(1,
                            [&](const Message& message) {
                                EXPECT_TRUE(messages.offer(0, {}));
                                messages.write(0, [](const std::span<std::byte> place, const std::size_t size) {
                                    EXPECT_EQ(size, 0u);
                                    std::ranges::copy(bytesOf("new"), place.begin());
                                    return std::size_t{ 3 };
                                });
                                return message.bytes.size();
                            }),
              1u);
    ASSERT_TRUE(messages.front());
    EXPECT_EQ(textOf(messages.front()->bytes), "new");
    EXPECT_EQ(messages.replaced(), 0u);
}

TEST(LatestMessages, CountsWhatWasNeverSent)
{
    LatestMessages<DrrScheduler> messages(2, 10);
    const auto offer = [&](const Key key) { messages.offer(key, bytesOf("text")); };
    offer(0);
    offer(1);
    EXPECT_EQ(messages.replaced(), 0u);
    offer(0);
    offer(0);
    EXPECT_EQ(messages.replacedOf(0), 2u);
    messages.poll(1, [&](const Message& message) {
        offer(message.key); // the one before is being sent
        EXPECT_EQ(messages.replaced(), 2u);
        offer(message.key); // but this replaces the newer one
        return 1;
    });
    EXPECT_EQ(messages.replacedOf(0), 3u);
    EXPECT_EQ(messages.poll(1,
                            [&](const Message& message) {
                                EXPECT_EQ(message.key, 1u);
                                offer(message.key);
                                return 0; // so the one before is left out after all
                            }),
              0u);
    EXPECT_EQ(messages.replacedOf(1), 1u);
    messages.offer(1, {});
    EXPECT_EQ(messages.replacedOf(1), 2u);
    EXPECT_EQ(messages.replaced(), 5u);
    ASSERT_EQ(messages.waiting(), 1u);
    EXPECT_THROW(messages.poll(1,
                               [&](const Message& message) -> int {
                                   offer(message.key);
                                   throw std::runtime_error("no connection");
                               }),
                 std::runtime_error);
    EXPECT_EQ(messages.replaced(), 6u);
}

// Every message is either sent or counted.
TEST(LatestMessages, SendsOrCountsEveryMessage)
{
    std::mt19937 random(8);
    LatestMessages<WheelScheduler> messages(20, 10, { .historyPerKey = 3 });
    std::uint64_t offered = 0;
    std::uint64_t sent = 0;
    const auto offer = [&] {
        const Key key = random() % 20;
        messages.offer(key, bytesOf("text"));
        messages.count(key);
        ++offered;
    };
    for (int i = 0; i < 50'000; ++i)
    {
        offer();
        if (messages.isRebalanceDue())
        {
            messages.rebalance();
        }
        sent += messages.poll(random() % 2, [&](const Message&) {
            for (auto more = random() % 3; more > 0; --more)
            {
                offer();
            }
            return random() % 3;
        });
        ASSERT_EQ(offered, sent + messages.replaced() + messages.waiting());
    }
}

} // namespace
} // namespace org::limitless::quotepress
