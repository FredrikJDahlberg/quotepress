// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#include "org/limitless/quotepress/OutputLimit.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <deque>
#include <random>

namespace org::limitless::quotepress {
namespace {

// An output that finishes up to `batch` bytes between two looks at it.
std::size_t settledLimit(OutputLimit& limit, const std::size_t batch, int& dry)
{
    dry = 0;
    for (int look = 0; look < 10'000; ++look)
    {
        while (limit.hasRoom())
        {
            limit.onSent(1);
        }
        dry += look >= 5'000 && limit.inFlight() < batch ? 1 : 0;
        limit.onCompleted(std::min(batch, limit.inFlight()), true);
    }
    return limit.limit();
}

TEST(OutputLimit, FindsTheShortestQueueThatKeepsTheOutputBusy)
{
    for (const std::size_t batch : { 1u, 8u, 100u, 1'000u })
    {
        OutputLimit limit;
        int dry = 0;
        const std::size_t settled = settledLimit(limit, batch, dry);
        EXPECT_GE(settled, batch);
        EXPECT_LE(settled, 2 * batch + 1);
        EXPECT_EQ(dry, 0) << "batch " << batch;
    }
}

// The output finishes whole updates, of 50 to 1,500 bytes, for as long as it has time for 5,000 bytes.
TEST(OutputLimit, FindsItForUpdatesOfDifferentSizes)
{
    constexpr std::size_t BATCH = 5'000;
    constexpr std::size_t LARGEST = 1'500;
    std::mt19937 random(3);
    std::deque<std::size_t> onTheirWay;
    OutputLimit limit;
    int dry = 0;
    for (int look = 0; look < 20'000; ++look)
    {
        while (limit.hasRoom())
        {
            onTheirWay.push_back(50 + random() % (LARGEST - 49));
            limit.onSent(onTheirWay.back());
        }
        std::size_t finished = 0;
        while (!onTheirWay.empty() && finished + onTheirWay.front() <= BATCH)
        {
            finished += onTheirWay.front();
            onTheirWay.pop_front();
        }
        dry += look >= 10'000 && onTheirWay.empty() ? 1 : 0;
        limit.onCompleted(finished, true);
        if (look >= 10'000)
        {
            ASSERT_LE(limit.limit(), 2 * BATCH + LARGEST);
        }
    }
    EXPECT_LT(dry, 100); // 1 % of the looks: it shrinks now and then to see whether less will do
}

TEST(OutputLimit, FollowsAnOutputThatSlowsDown)
{
    OutputLimit limit;
    int dry = 0;
    settledLimit(limit, 1'000, dry);
    EXPECT_LE(settledLimit(limit, 10, dry), 21u);
}

TEST(OutputLimit, DoesNotGrowWithoutDemand)
{
    OutputLimit limit;
    for (int i = 0; i < 1'000; ++i)
    {
        limit.onSent(1);
        limit.onCompleted(1, false);
    }
    EXPECT_EQ(limit.limit(), 1u);
}

} // namespace
} // namespace org::limitless::quotepress
