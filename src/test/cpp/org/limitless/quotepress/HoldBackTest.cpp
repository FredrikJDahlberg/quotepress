// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#include <limits>
#include <optional>
#include <stdexcept>

#include <gtest/gtest.h>

#include "org/limitless/quotepress/HoldBack.hpp"

namespace org::limitless::quotepress {
namespace {

TEST(HoldBackTest, LetsTheFirstUpdateThroughAtOnce)
{
    HoldBack conflation(2, 200.0);
    EXPECT_EQ(conflation.front(), std::nullopt);
    EXPECT_TRUE(conflation.update(1, 10.0));
    EXPECT_EQ(conflation.front(), 1u);
    EXPECT_EQ(conflation.nextEnd(), 200.0);
}

TEST(HoldBackTest, SendsWhatFollowsAsOneMessageAtTheEnd)
{
    HoldBack conflation(1, 200.0);
    conflation.update(0, 0.0);
    conflation.pop();
    EXPECT_TRUE(conflation.update(0, 50.0));
    EXPECT_FALSE(conflation.update(0, 100.0));
    EXPECT_FALSE(conflation.update(0, 199.0));
    EXPECT_EQ(conflation.waiting(), 0u);
    conflation.endPeriod();
    EXPECT_EQ(conflation.waiting(), 1u);
    EXPECT_EQ(conflation.nextEnd(), std::numeric_limits<double>::infinity());
}

TEST(HoldBackTest, HasPeriodsThatDoNotDependOnTheUpdates)
{
    HoldBack conflation(1, 200.0);
    conflation.update(0, 390.0);
    EXPECT_EQ(conflation.nextEnd(), 400.0);
    conflation.endPeriod();
    conflation.update(0, 400.0);
    EXPECT_EQ(conflation.nextEnd(), 600.0);
}

TEST(HoldBackTest, DoesNotDelayAKeyWithOneUpdateForEachPeriod)
{
    HoldBack conflation(1, 200.0);
    for (const double now : { 0.0, 200.0, 450.0 })
    {
        if (conflation.nextEnd() <= now)
        {
            conflation.endPeriod();
        }
        EXPECT_EQ(conflation.waiting(), 0u);
        EXPECT_TRUE(conflation.update(0, now));
        EXPECT_EQ(conflation.waiting(), 1u);
        conflation.pop();
    }
}

TEST(HoldBackTest, HoldsBackEachKeyByItself)
{
    HoldBack conflation(2, 200.0);
    conflation.update(0, 0.0);
    conflation.update(0, 10.0);
    EXPECT_TRUE(conflation.update(1, 20.0));
    conflation.update(1, 30.0);
    EXPECT_EQ(conflation.nextEnd(), 200.0);
    conflation.endPeriod();
    EXPECT_EQ(conflation.nextEnd(), 200.0);
    conflation.endPeriod();
    for (const Key key : { 0u, 1u, 0u, 1u })
    {
        EXPECT_EQ(conflation.front(), key);
        conflation.pop();
    }
    EXPECT_EQ(conflation.waiting(), 0u);
}

TEST(HoldBackTest, SendsAtMostTwoMessagesForEachPeriod)
{
    HoldBack conflation(1, 200.0);
    for (int now = 0; now < 20'000; ++now)
    {
        if (conflation.nextEnd() <= now)
        {
            conflation.endPeriod();
        }
        conflation.update(0, now);
    }
    EXPECT_EQ(conflation.waiting(), 199u); // two for each of 100 periods, the last of which has not ended
}

TEST(HoldBackTest, RefusesUnusableArguments)
{
    EXPECT_THROW(HoldBack(0, 200.0), std::invalid_argument);
    EXPECT_THROW(HoldBack(1, 0.0), std::invalid_argument);
    EXPECT_THROW(HoldBack(1, std::numeric_limits<double>::quiet_NaN()), std::invalid_argument);
}

} // namespace
} // namespace org::limitless::quotepress
