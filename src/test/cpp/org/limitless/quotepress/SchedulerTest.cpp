// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#include "org/limitless/quotepress/Scheduler.hpp"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <limits>
#include <optional>
#include <random>
#include <set>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include "org/limitless/quotepress/AllMessages.hpp"
#include "org/limitless/quotepress/LatestMessages.hpp"
#include "org/limitless/quotepress/RoundRobin.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace org::limitless::quotepress {
namespace {

/** The first are weighted, and the others take turns. */
std::vector<FlowClass> twoClasses(const std::size_t weighted, const std::size_t even, const double share,
                                  const Settings& settings = {})
{
    return { { .flows = weighted, .share = share, .settings = settings },
             { .flows = even, .share = 1.0 - share, .isWeighted = false } };
}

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
        Scheduler<TypeParam> scheduler(twoClasses(WEIGHTED, EVEN, share));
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
    Scheduler<TypeParam> scheduler(twoClasses(1, 1, 0.5));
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
    Scheduler<TypeParam> scheduler(twoClasses(1, 1, 0.5));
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
    Scheduler<TypeParam> scheduler(twoClasses(WEIGHTED, KEYS - WEIGHTED, 0.7, { .historyPerKey = 3 }));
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
    Scheduler<TypeParam> scheduler(twoClasses(2, 2, 0.5));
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

template<typename Weighted>
class Classes : public testing::Test
{};

TYPED_TEST_SUITE(Classes, Schedulers);

/** The same calls to both, of which the first has one class and the second none. */
template<typename One, typename Plain>
void expectTheSame(One one, Plain plain, const Key keys)
{
    std::mt19937 random(4);
    for (int i = 0; i < 100'000; ++i)
    {
        const Key key = random() % keys;
        ASSERT_EQ(one.schedule(key), plain.schedule(key));
        const Key popular = random() % (1 + random() % keys);
        one.count(popular);
        plain.count(popular);
        if (random() % 7 == 0)
        {
            const Key leaves = random() % keys;
            ASSERT_EQ(one.unschedule(leaves), plain.unschedule(leaves));
        }
        const auto cost = static_cast<double>(1 + random() % 9);
        std::optional<Key> sentByOne;
        std::optional<Key> sentByPlain;
        const auto sending = [&](std::optional<Key>& sent) {
            return [&, cost](const Key sends) {
                sent = sends;
                return cost;
            };
        };
        ASSERT_EQ(one.poll(1, sending(sentByOne)), plain.poll(1, sending(sentByPlain)));
        ASSERT_EQ(sentByOne, sentByPlain) << i;
        ASSERT_EQ(one.waiting(), plain.waiting());
    }
}

TYPED_TEST(Classes, OneIsTheSameAsNone)
{
    constexpr Key KEYS = 50;
    const Settings settings{ .historyPerKey = 5 };
    expectTheSame(Scheduler<TypeParam>({ { .flows = KEYS, .settings = settings } }), TypeParam(KEYS, settings), KEYS);
    expectTheSame(Scheduler<TypeParam>({ { .flows = KEYS, .isWeighted = false } }), RoundRobin(KEYS), KEYS);
}

// Those without flows make no difference, wherever they are.
TYPED_TEST(Classes, SomeMayBeEmpty)
{
    constexpr Key KEYS = 50;
    expectTheSame(
        Scheduler<TypeParam>(
            { { .flows = 0, .share = 5.0 }, { .flows = KEYS }, { .flows = 0, .isWeighted = false }, { .flows = 0 } }),
        TypeParam(KEYS), KEYS);
}

// In proportion to their shares, which need not be 1 together: also between those left when one has nothing to send.
TYPED_TEST(Classes, ShareWhatThereIs)
{
    constexpr std::array<Key, 4> FIRST{ 0, 10, 40, 540 };
    constexpr std::array SHARES{ 50.0, 30.0, 20.0 };
    std::mt19937 random(6);
    for (std::size_t quiet = 0; quiet <= SHARES.size(); ++quiet) // the last time, none is
    {
        Scheduler<TypeParam> scheduler({ { .flows = 10, .share = SHARES[0] },
                                         { .flows = 30, .share = SHARES[1] },
                                         { .flows = 500, .share = SHARES[2], .isWeighted = false } });
        const auto classOf = [&](const Key key) { return key < FIRST[1] ? 0u : key < FIRST[2] ? 1u : 2u; };
        double all = 0.0;
        for (std::size_t each = 0; each < SHARES.size(); ++each)
        {
            all += each != quiet ? SHARES[each] : 0.0;
            for (Key key = FIRST[each]; each != quiet && key < FIRST[each + 1]; ++key)
            {
                scheduler.schedule(key);
            }
        }
        std::array<double, 3> bytes{};
        double total = 0.0;
        for (int i = 0; i < 100'000; ++i)
        {
            const Key key = *scheduler.front();
            const double cost = 1.0 + random() % 1'000;
            scheduler.pop(cost);
            scheduler.schedule(key);
            bytes[classOf(key)] += cost;
            total += cost;
            for (std::size_t each = 0; each < SHARES.size(); ++each)
            {
                const double share = each != quiet ? SHARES[each] / all : 0.0;
                ASSERT_NEAR(bytes[each], share * total, 4'000.0) << "class " << each << ", quiet " << quiet;
            }
        }
    }
}

// However long the others have shared the output between them.
TYPED_TEST(Classes, OneThatComesBackHasSavedNothingUp)
{
    Scheduler<TypeParam> scheduler({ { .flows = 1 }, { .flows = 1 }, { .flows = 1, .isWeighted = false } });
    scheduler.schedule(0);
    scheduler.schedule(1);
    const auto send = [&](const int times) {
        std::vector<int> sends(3, 0);
        for (int i = 0; i < times; ++i)
        {
            const Key key = *scheduler.front();
            scheduler.pop();
            scheduler.schedule(key);
            ++sends[key];
        }
        return sends;
    };
    EXPECT_EQ(send(1'000), (std::vector{ 500, 500, 0 }));
    scheduler.schedule(2);
    for (const int sends : send(30))
    {
        EXPECT_NEAR(sends, 10, 1);
    }
}

// Each has settings of its own.
TYPED_TEST(Classes, WeightsAreOfAClass)
{
    Scheduler<TypeParam> scheduler({ { .flows = 2, .settings = { .weights = { 3, 1 } } },
                                     { .flows = 1, .isWeighted = false },
                                     { .flows = 2, .settings = { .weights = { 1, 1 } } } });
    const auto send = [&] {
        for (Key key = 0; key < 5; ++key)
        {
            scheduler.schedule(key);
        }
        std::vector<double> sends(5, 0.0);
        for (int i = 0; i < 12'000; ++i)
        {
            const Key key = *scheduler.front();
            scheduler.pop();
            scheduler.schedule(key);
            ++sends[key];
        }
        return sends;
    };
    const auto expectNear = [](const std::vector<double>& found, const std::vector<double>& expected) {
        for (std::size_t key = 0; key < expected.size(); ++key)
        {
            EXPECT_NEAR(found[key], expected[key], 0.02 * expected[key]) << key;
        }
    };
    expectNear(send(), { 3'000, 1'000, 4'000, 2'000, 2'000 });
    scheduler.setWeights(2, { 1, 4 });
    expectNear(send(), { 3'000, 1'000, 4'000, 800, 3'200 });
    EXPECT_EQ(scheduler.popularity(2).keysIn(scheduler.popularity(2).bucketOf(1)), 1u);
    EXPECT_THROW(scheduler.setWeights(1, { 1 }), std::invalid_argument);
    EXPECT_THROW(scheduler.setWeights(3, { 1 }), std::invalid_argument);
    EXPECT_THROW((void)scheduler.popularity(1), std::invalid_argument);
}

// Also when it is not due for the others, or they are not to.
TYPED_TEST(Classes, PollRebalancesThoseThatLetIt)
{
    Scheduler<TypeParam> scheduler(
        { { .flows = 2 }, { .flows = 2, .settings = { .rebalancesItself = false } }, { .flows = 2 } });
    scheduler.count(1, 1'000);
    scheduler.count(3, 1'000);
    scheduler.schedule(0);
    EXPECT_TRUE(scheduler.isRebalanceDue());
    scheduler.poll(1, [](Key) { return 1; });
    EXPECT_FALSE(scheduler.popularity(0).isRebalanceDue());
    EXPECT_TRUE(scheduler.popularity(1).isRebalanceDue());
    EXPECT_TRUE(scheduler.isRebalanceDue());
    scheduler.rebalance();
    EXPECT_FALSE(scheduler.isRebalanceDue());
}

TYPED_TEST(Classes, KeepMessages)
{
    const std::vector<FlowClass> classes{ { .flows = 1, .share = 3.0 }, { .flows = 2, .isWeighted = false } };
    LatestMessages<Scheduler<TypeParam>> latest(classes, 8);
    AllMessages<Scheduler<TypeParam>> all(classes, 8, { .messages = 100 });
    const std::array<std::byte, 2> bytes{ std::byte{ 1 }, std::byte{ 2 } };
    std::vector<int> sends(3, 0);
    const auto send = [&](const Message& message) {
        ++sends[message.key];
        return message.bytes.size();
    };
    for (Key key = 0; key < 3; ++key)
    {
        EXPECT_FALSE(latest.offer(key, std::span(bytes).first(1)));
        EXPECT_TRUE(latest.offer(key, bytes));
        for (int i = 0; i < 20; ++i)
        {
            EXPECT_TRUE(all.offer(key, bytes));
        }
    }
    EXPECT_EQ(latest.poll(10, send), 3u);
    EXPECT_EQ(sends, (std::vector{ 1, 1, 1 }));
    EXPECT_EQ(all.poll(16, send), 16u);
    EXPECT_NEAR(sends[0], 13, 1); // three of four
    EXPECT_EQ(all.poll(100, send), 44u);
    EXPECT_EQ(sends, (std::vector{ 21, 21, 21 }));
    all.setWeights(0, { 1 });
    EXPECT_EQ(latest.popularity(0).keysIn(0), 1u);
}

TEST(Scheduler, IsByDrrUnlessToldOtherwise)
{
    Scheduler scheduler({ { .flows = 2, .share = 0.8 }, { .flows = 3, .share = 0.2, .isWeighted = false } });
    static_assert(std::is_same_v<decltype(scheduler), Scheduler<DrrScheduler>>);
    Scheduler one({ { .flows = 2 } });
    static_assert(std::is_same_v<decltype(one), Scheduler<DrrScheduler>>);
    Scheduler<WheelScheduler> byWheel({ { .flows = 2 } });
    EXPECT_TRUE(byWheel.schedule(1));
    LatestMessages<Scheduler<>> latest({ { .flows = 2 } }, 8);
    EXPECT_EQ(latest.waiting(), 0u);
    AllMessages<Scheduler<>> all({ { .flows = 2 } }, 8, { .messages = 1 });
    EXPECT_EQ(all.waiting(), 0u);
    const std::vector<FlowClass> classes{ { .flows = 2 } };
    Scheduler given(classes);
    static_assert(std::is_same_v<decltype(given), Scheduler<DrrScheduler>>);
    Scheduler rounds({ { .flows = 2 } }, 4u); // what else DrrScheduler takes
    EXPECT_TRUE(rounds.schedule(1));
    EXPECT_EQ(rounds.front(), 1u);
}

TEST(Scheduler, RejectsBadClasses)
{
    const auto make = [](const std::vector<FlowClass>& classes) { Scheduler<> scheduler(classes); };
    EXPECT_THROW(make({}), std::invalid_argument);
    EXPECT_THROW(make({ { .flows = 0 }, { .flows = 0, .isWeighted = false } }), std::invalid_argument);
    EXPECT_THROW(make({ { .flows = 1, .share = 0.0 }, { .flows = 1 } }), std::invalid_argument);
    EXPECT_THROW(make({ { .flows = 1, .share = -1.0 } }), std::invalid_argument);
    EXPECT_THROW(make({ { .flows = 1, .share = std::numeric_limits<double>::quiet_NaN() } }), std::invalid_argument);
    EXPECT_THROW(make({ { .flows = 1, .share = std::numeric_limits<double>::infinity() } }), std::invalid_argument);
    EXPECT_THROW(make({ { .flows = 1, .share = 0.0005 }, { .flows = 1 } }), std::invalid_argument);
    EXPECT_THROW(make({ { .flows = 1, .settings = { .weights = { 1, 1 } } } }), std::invalid_argument);
    EXPECT_THROW(make({ { .flows = 2 }, { .flows = std::numeric_limits<std::size_t>::max(), .isWeighted = false } }),
                 std::invalid_argument);
}

} // namespace
} // namespace org::limitless::quotepress
