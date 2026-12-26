// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#include "org/limitless/quotepress/TwoClassScheduler.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <random>
#include <set>
#include <stdexcept>
#include <vector>

#include "org/limitless/quotepress/RoundRobin.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace org::limitless::quotepress {
namespace {

template<typename Weighted>
class TwoClasses : public testing::Test
{};

using Schedulers = testing::Types<DrrScheduler, WheelScheduler>;
TYPED_TEST_SUITE(TwoClasses, Schedulers);

// However many take turns. The bytes never stray from the shares by more than a few messages.
TYPED_TEST(TwoClasses, ShareTheBytesAsGiven)
{
    constexpr Key WEIGHTED = 10;
    constexpr Key EVEN = 5'000;
    constexpr double LARGEST = 1'100.0;
    std::mt19937 random(2);
    for (const double share : { 0.1, 0.5, 0.8 })
    {
        TwoClassScheduler<TypeParam> scheduler(WEIGHTED, EVEN, share);
        for (Key key = 0; key < WEIGHTED + EVEN; ++key)
        {
            scheduler.schedule(key);
        }
        double ofWeighted = 0.0;
        double total = 0.0;
        for (int i = 0; i < 200'000; ++i)
        {
            const Key key = *scheduler.front();
            const double cost = key < WEIGHTED ? 1.0 + random() % 1'100 : 90.0;
            scheduler.pop(cost);
            scheduler.schedule(key);
            ofWeighted += key < WEIGHTED ? cost : 0.0;
            total += cost;
            ASSERT_NEAR(ofWeighted, share * total, 3.0 * LARGEST) << "after " << i;
        }
    }
}

// The classes alternate again once it is paid for.
TYPED_TEST(TwoClasses, OneLargeMessageDoesNotMakeForLongBurstsForGood)
{
    TwoClassScheduler<TypeParam> scheduler(1, 1, 0.5);
    scheduler.schedule(0);
    scheduler.schedule(1);
    int inARow = 0;
    Key last = 0;
    for (int i = 0; i < 20'000; ++i)
    {
        const Key key = *scheduler.front();
        scheduler.pop(i == 100 ? 60'000.0 : 100.0);
        scheduler.schedule(key);
        inARow = key == last ? inARow + 1 : 1;
        last = key;
        if (i > 10'000)
        {
            ASSERT_LE(inARow, 2) << i;
        }
    }
}

// A class that had nothing waiting neither saves up nor finds the other in debt.
TYPED_TEST(TwoClasses, WhatOneDoesNotUseTheOtherGets)
{
    TwoClassScheduler<TypeParam> scheduler(1, 1, 0.5);
    for (const Key alone : { 0u, 1u })
    {
        for (int i = 0; i < 1'000; ++i)
        {
            scheduler.schedule(alone);
            ASSERT_EQ(scheduler.front(), alone);
            scheduler.pop();
        }
        std::vector<int> sends(2, 0);
        scheduler.schedule(0);
        scheduler.schedule(1);
        for (int i = 0; i < 100; ++i)
        {
            const Key key = *scheduler.front();
            scheduler.pop();
            scheduler.schedule(key);
            ++sends[key];
        }
        EXPECT_NEAR(sends[0], 50, 2);
        scheduler.unschedule(0);
        scheduler.unschedule(1);
    }
}

// Against a set, with rebalances, fading, keys that leave and other calls in between front() and pop().
TYPED_TEST(TwoClasses, SendEveryKeyThatWaitsOnce)
{
    constexpr Key WEIGHTED = 20;
    constexpr Key KEYS = 60;
    std::mt19937 random(9);
    TwoClassScheduler<TypeParam> scheduler(WEIGHTED, KEYS - WEIGHTED, 0.7, { .historyPerKey = 3 });
    std::set<Key> waiting;
    for (int i = 0; i < 200'000; ++i)
    {
        if (i / 1'000 % 3 != 0 || random() % 4 == 0)
        {
            const Key key = random() % KEYS;
            ASSERT_EQ(scheduler.schedule(key), waiting.insert(key).second);
        }
        if (random() % 5 == 0)
        {
            const Key key = random() % KEYS;
            ASSERT_EQ(scheduler.unschedule(key), waiting.erase(key) == 1);
        }
        const auto front = scheduler.front();
        ASSERT_EQ(front.has_value(), !waiting.empty());
        scheduler.count(random() % KEYS, 1 + random() % 20);
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        if (random() % 1'000 == 0)
        {
            scheduler.fade(0.5);
        }
        if (front && random() % 4 != 0)
        {
            const Key other = random() % KEYS; // may be of the class that had nothing waiting
            ASSERT_EQ(scheduler.schedule(other), waiting.insert(other).second);
            scheduler.pop(0.1 + random() % 5);
            ASSERT_EQ(waiting.erase(*front), 1u);
            ASSERT_FALSE(scheduler.isWaiting(*front));
        }
        ASSERT_EQ(scheduler.waiting(), waiting.size());
    }
}

TYPED_TEST(TwoClasses, ACallbackMayHaveMoreToSendOrNothing)
{
    TwoClassScheduler<TypeParam> scheduler(2, 2, 0.5);
    std::vector<int> left{ 3, 0, 5, 0 };
    for (Key key = 0; key < 4; ++key)
    {
        scheduler.schedule(key);
    }
    std::vector<int> sent(4, 0);
    EXPECT_EQ(scheduler.poll(100,
                             [&](const Key key) {
                                 if (left[key] == 0)
                                 {
                                     scheduler.unschedule(key);
                                     return 0;
                                 }
                                 if (--left[key] != 0)
                                 {
                                     scheduler.schedule(key);
                                 }
                                 return ++sent[key] > 0 ? 1 : 0;
                             }),
              8u);
    EXPECT_EQ(sent, (std::vector{ 3, 0, 5, 0 }));
    EXPECT_EQ(scheduler.waiting(), 0u);
}

TEST(TwoClassScheduler, RejectsBadSettings)
{
    EXPECT_THROW((TwoClassScheduler<>(0, 1, 0.5)), std::invalid_argument);
    EXPECT_THROW((TwoClassScheduler<>(1, 0, 0.5)), std::invalid_argument);
    EXPECT_THROW((TwoClassScheduler<>(1, 1, 0.0)), std::invalid_argument);
    EXPECT_THROW((TwoClassScheduler<>(1, 1, 1.0)), std::invalid_argument);
}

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
