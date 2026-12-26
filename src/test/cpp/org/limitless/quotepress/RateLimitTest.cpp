// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#include "org/limitless/quotepress/RateLimit.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <random>
#include <vector>

#include "org/limitless/quotepress/OutputLimit.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace org::limitless::quotepress {
namespace {

constexpr std::int64_t SECOND = 1'000'000'000;

TEST(RateLimit, SpacesSendsByTheirSize)
{
    RateLimit limit(1'000, 0);
    EXPECT_TRUE(limit.hasRoom(5 * SECOND));
    limit.onSent(100, 5 * SECOND);
    EXPECT_EQ(limit.nextRoom(), 5 * SECOND + SECOND / 10);
    EXPECT_FALSE(limit.hasRoom(limit.nextRoom() - 1));
    EXPECT_TRUE(limit.hasRoom(limit.nextRoom()));
}

TEST(RateLimit, SavesUpNoMoreThanABurst)
{
    RateLimit limit(1'000, 300);
    for (const std::int64_t now : { std::int64_t{ 0 }, 100 * SECOND, 5'000'000 * SECOND })
    {
        int sent = 0;
        for (; limit.hasRoom(now); ++sent)
        {
            limit.onSent(100, now);
        }
        EXPECT_EQ(sent, 4); // the burst, and one more as the time is up
        EXPECT_EQ(limit.nextRoom(), now + SECOND / 10);
    }
}

// 3 bytes a second: a byte takes a third of a second, which is not a whole number of nanoseconds.
TEST(RateLimit, RoundingDoesNotAddUp)
{
    RateLimit limit(3, 0);
    std::int64_t now = 0;
    for (int i = 0; i < 3'000'000; ++i)
    {
        limit.onSent(1, now);
        now = limit.nextRoom();
    }
    EXPECT_EQ(now, 1'000'000 * SECOND);
}

TEST(RateLimit, RejectsBadSettings)
{
    EXPECT_NO_THROW(RateLimit(std::numeric_limits<std::uint64_t>::max() / SECOND, 0));
    EXPECT_THROW(RateLimit(0, 0), std::invalid_argument);
    EXPECT_THROW(RateLimit(1, 3'600), std::invalid_argument);
}

// All three parts together, with updates of 50 to 1,500 bytes, looked at every 20 to 100 us and more waiting than can
// be sent. The output finishes what it can in between.
TEST(RateLimit, AWholeSenderKeepsToItsRate)
{
    constexpr std::uint64_t RATE = 1'250'000; // 10 Mbit/s
    constexpr std::uint64_t BURST = 1'250;    // 1 ms
    constexpr std::size_t LARGEST = 1'500;
    std::mt19937 random(7);
    WheelScheduler scheduler(100);
    std::vector<std::size_t> sizes(100);
    OutputLimit output;
    RateLimit rate(RATE, BURST);
    std::vector<std::pair<std::int64_t, std::size_t>> sends;
    std::size_t total = 0;
    std::int64_t now = 0;
    while (now < 10 * SECOND)
    {
        now += 20'000 + random() % 80'000;
        for (Key key = 0; key < 100; ++key)
        {
            sizes[key] = 50 + random() % (LARGEST - 49);
            scheduler.schedule(key);
        }
        output.onCompleted(output.inFlight(), scheduler.waiting() != 0); // much faster than the rate
        scheduler.poll(sizes.size(), [&](const Key key) -> std::size_t {
            if (!output.hasRoom() || !rate.hasRoom(now))
            {
                return 0;
            }
            output.onSent(sizes[key]);
            rate.onSent(sizes[key], now);
            sends.emplace_back(now, sizes[key]);
            total += sizes[key];
            return sizes[key];
        });
    }
    EXPECT_NEAR(static_cast<double>(total), 10.0 * RATE, BURST + LARGEST);

    // From any send to any later one: the excess over the rate may never rise by more than a burst and an update.
    double sent = 0.0;
    double lowest = std::numeric_limits<double>::max();
    for (const auto& [time, size] : sends)
    {
        const double allowed = static_cast<double>(time) / SECOND * RATE;
        lowest = std::min(lowest, sent - allowed);
        sent += static_cast<double>(size);
        ASSERT_LE(sent - allowed - lowest, BURST + LARGEST + 1.0);
    }
}

} // namespace
} // namespace org::limitless::quotepress
