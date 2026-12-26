// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#include "org/limitless/quotepress/RoundRobin.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <stdexcept>
#include <vector>

namespace org::limitless::quotepress {
namespace {

TEST(RoundRobin, KeysTakeTurns)
{
    constexpr Key KEYS = 100;
    RoundRobin scheduler(KEYS);
    for (Key key = 0; key < KEYS; ++key)
    {
        EXPECT_TRUE(scheduler.schedule(key));
    }
    for (Key i = 0; i < 10 * KEYS; ++i)
    {
        scheduler.schedule(i * 7 % KEYS); // makes no difference to one that waits
        const Key key = *scheduler.front();
        ASSERT_EQ(key, i % KEYS);
        scheduler.pop();
        scheduler.schedule(key);
    }
}

// One that is counted is next, but all others still get a turn within twice the usual time, whatever is counted.
TEST(RoundRobin, ACountedKeyGoesFirstWithoutHoldingUpTheOthers)
{
    constexpr Key KEYS = 100;
    RoundRobin scheduler(KEYS);
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.schedule(key);
    }
    scheduler.count(70);
    EXPECT_EQ(scheduler.front(), 70u);
    std::vector<Key> since(KEYS, 0);
    for (Key i = 1; i < 10'000; ++i)
    {
        scheduler.count(i % 5);
        const Key key = *scheduler.front();
        scheduler.pop();
        scheduler.schedule(key);
        ASSERT_LE(i - since[key], 2 * KEYS + 2) << "key " << key;
        since[key] = i;
    }
    EXPECT_GE(*std::ranges::min_element(since), 10'000u - 2 * KEYS - 2);
    EXPECT_THROW(RoundRobin(0), std::invalid_argument);
}

} // namespace
} // namespace org::limitless::quotepress
