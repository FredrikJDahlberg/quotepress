// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <optional>
#include <random>
#include <span>
#include <stdexcept>
#include <type_traits>
#include <vector>

#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/RoundRobin.hpp"
#include "org/limitless/quotepress/Scheduler.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace org::limitless::quotepress {
namespace {

template<typename AnyScheduler>
class Polled : public testing::Test
{};

using Schedulers = testing::Types<WheelScheduler, DrrScheduler>;
TYPED_TEST_SUITE(Polled, Schedulers);

TYPED_TEST(Polled, SendsNoMoreThanAsked)
{
    TypeParam scheduler(10);
    for (Key key = 0; key < 10; ++key)
    {
        scheduler.schedule(key);
    }
    std::vector<int> sent(10, 0);
    const auto send = [&](const Key key) { return ++sent[key]; };
    EXPECT_EQ(scheduler.poll(0, send), 0u);
    EXPECT_EQ(scheduler.poll(4, send), 4u);
    EXPECT_EQ(scheduler.waiting(), 6u);
    EXPECT_EQ(scheduler.poll(100, send), 6u);
    EXPECT_EQ(scheduler.poll(100, send), 0u);
    EXPECT_EQ(sent, std::vector(10, 1));
}

TYPED_TEST(Polled, AKeyThatCannotSendStaysFirst)
{
    TypeParam scheduler(3);
    for (Key key = 0; key < 3; ++key)
    {
        scheduler.schedule(key);
    }
    std::vector<Key> asked;
    const auto refuse = [&](const Key key) {
        asked.push_back(key);
        return 0;
    };
    EXPECT_EQ(scheduler.poll(10, refuse), 0u);
    EXPECT_EQ(scheduler.poll(10, refuse), 0u);
    ASSERT_EQ(asked.size(), 2u);
    EXPECT_EQ(asked[0], asked[1]);
    EXPECT_EQ(scheduler.waiting(), 3u);
    EXPECT_EQ(scheduler.front(), asked[0]);
}

TYPED_TEST(Polled, AKeyStaysFirstIfTheCallbackThrows)
{
    TypeParam scheduler(2);
    scheduler.schedule(0);
    scheduler.schedule(1);
    const Key first = *scheduler.front();
    EXPECT_THROW(scheduler.poll(1,
                                [&](const Key key) -> int {
                                    scheduler.schedule(key);
                                    throw std::runtime_error("no connection");
                                }),
                 std::runtime_error);
    EXPECT_EQ(scheduler.front(), first);
    EXPECT_FALSE(scheduler.schedule(first)); // after the callback, so it does not mean that there is more
    EXPECT_EQ(scheduler.poll(10, [](Key) { return 1; }), 2u);
}

// As when a change was undone while the key waited. It must not hold up the others.
TYPED_TEST(Polled, AKeyWithNothingToSendLeaves)
{
    constexpr Key KEYS = 30;
    TypeParam scheduler(KEYS);
    std::vector<int> sent(KEYS, 0);
    const auto isEmpty = [](const Key key) { return key % 3 != 1; };
    const auto send = [&](const Key key) {
        if (isEmpty(key))
        {
            scheduler.schedule(key); // makes no difference
            EXPECT_TRUE(scheduler.unschedule(key));
            EXPECT_FALSE(scheduler.unschedule(key));
            return 0;
        }
        return ++sent[key];
    };
    for (int round = 1; round <= 3; ++round)
    {
        for (Key key = 0; key < KEYS; ++key)
        {
            ASSERT_TRUE(scheduler.schedule(key));
        }
        EXPECT_EQ(scheduler.poll(5, send), 5u);
        EXPECT_EQ(scheduler.poll(100, send), 5u);
        EXPECT_EQ(scheduler.waiting(), 0u);
        for (Key key = 0; key < KEYS; ++key)
        {
            ASSERT_EQ(sent[key], isEmpty(key) ? 0 : round);
            scheduler.schedule(key);
        }
        std::vector<std::byte> packet(100);
        EXPECT_EQ(scheduler.fill(packet,
                                 [&](const Key key, std::span<std::byte>) -> std::size_t {
                                     if (isEmpty(key))
                                     {
                                         scheduler.unschedule(key);
                                         return 0;
                                     }
                                     return 2;
                                 }),
                  20u);
        EXPECT_FALSE(scheduler.front());
    }
}

// Against a set, with keys that leave from anywhere in the line.
TYPED_TEST(Polled, KeysMayLeaveAtAnyTime)
{
    constexpr Key KEYS = 60;
    std::mt19937 random(4);
    TypeParam scheduler(KEYS, { .historyPerKey = 3 });
    std::vector<bool> waiting(KEYS, false);
    for (int i = 0; i < 100'000; ++i)
    {
        const Key in = random() % KEYS;
        ASSERT_EQ(scheduler.schedule(in), !waiting[in]);
        waiting[in] = true;
        const Key out = random() % KEYS;
        ASSERT_EQ(scheduler.unschedule(out), waiting[out]);
        waiting[out] = false;
        scheduler.count(random() % KEYS, 1 + random() % 20);
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        scheduler.poll(random() % 3, [&](const Key key) {
            EXPECT_TRUE(waiting[key]);
            waiting[key] = false;
            return 1;
        });
        ASSERT_EQ(scheduler.waiting(), static_cast<std::size_t>(std::ranges::count(waiting, true)));
    }
}

// Messages of which none may be left out: the application has a queue of them for each key, and sends one at a time.
TYPED_TEST(Polled, SendsAllMessagesOfAQueueInOrder)
{
    constexpr Key KEYS = 20;
    std::mt19937 random(3);
    TypeParam scheduler(KEYS, { .historyPerKey = 3 });
    std::vector<std::deque<int>> queues(KEYS);
    std::vector<int> offered(KEYS, 0);
    std::vector<int> sent(KEYS, 0);
    const auto add = [&](const Key key) {
        queues[key].push_back(offered[key]++);
        scheduler.schedule(key);
        scheduler.count(key);
    };
    const auto send = [&](const Key key) {
        if (random() % 5 == 0)
        {
            add(random() % KEYS); // sometimes to the one that sends
        }
        if (random() % 5 == 0)
        {
            return 0;
        }
        EXPECT_FALSE(queues[key].empty());
        EXPECT_EQ(queues[key].front(), sent[key]++);
        queues[key].pop_front();
        if (!queues[key].empty())
        {
            scheduler.schedule(key);
        }
        return 1;
    };
    for (int i = 0; i < 50'000; ++i)
    {
        add(random() % (1 + random() % KEYS));
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        scheduler.poll(random() % 4, send);
        ASSERT_EQ(scheduler.waiting(),
                  static_cast<std::size_t>(std::ranges::count_if(queues, [](const auto& q) { return !q.empty(); })));
    }
    while (scheduler.waiting() != 0)
    {
        scheduler.poll(100, send);
    }
    EXPECT_EQ(sent, offered);
}

TYPED_TEST(Polled, AKeyWithMoreToSendLetsOthersGoBetween)
{
    TypeParam scheduler(2, { .buckets = 1 });
    scheduler.schedule(0);
    scheduler.schedule(1);
    std::vector<int> sent(2, 0);
    for (int i = 1; i <= 1'000; ++i)
    {
        scheduler.poll(1, [&](const Key key) {
            scheduler.schedule(key);
            return ++sent[key] > 0;
        });
        ASSERT_LE(std::abs(sent[0] - sent[1]), 2) << "after " << i;
    }
}

// What a callback returns is the cost: with equal shares, one that takes three times as much goes a third as often.
TYPED_TEST(Polled, ChargesWhatTheCallbackReturns)
{
    TypeParam scheduler(2, { .limits = { 100 }, .reserve = 1.0 });
    scheduler.count(0, 1'000.0);
    scheduler.rebalance();
    scheduler.schedule(0);
    scheduler.schedule(1);
    std::vector<double> sent(2, 0.0);
    scheduler.poll(4'000, [&](const Key key) {
        ++sent[key];
        scheduler.schedule(key);
        return key == 0 ? 300u : 100u;
    });
    EXPECT_NEAR(sent[1] / sent[0], 3.0, 0.05);
}

// Books make their messages when it is their turn, with what has changed until then, where they are sent from.
TYPED_TEST(Polled, FillsAPacketWithTheLatestInPlace)
{
    TypeParam scheduler(5);
    std::vector<std::uint32_t> prices(5, 0);
    for (Key key = 0; key < 5; ++key)
    {
        prices[key] = 100 + key;
        scheduler.schedule(key);
    }
    for (std::uint32_t& price : prices)
    {
        price += 1'000; // after they were scheduled
    }
    std::vector<std::byte> packet(18); // room for two of eight bytes
    std::vector<Key> keys;
    std::vector<const std::byte*> places;
    const auto write = [&](const Key key, const std::span<std::byte> left) -> std::size_t {
        if (left.size() < 8)
        {
            return 0;
        }
        std::memcpy(left.data(), &key, 4);
        std::memcpy(left.data() + 4, &prices[key], 4);
        keys.push_back(key);
        places.push_back(left.data());
        return 8;
    };
    EXPECT_EQ(scheduler.fill(packet, write), 16u);
    EXPECT_EQ(places, (std::vector<const std::byte*>{ packet.data(), packet.data() + 8 }));
    for (std::size_t i = 0; i < 2; ++i)
    {
        Key key = 0;
        std::uint32_t price = 0;
        std::memcpy(&key, packet.data() + 8 * i, 4);
        std::memcpy(&price, packet.data() + 8 * i + 4, 4);
        EXPECT_EQ(key, keys[i]);
        EXPECT_EQ(price, 1'100 + key);
    }
    EXPECT_EQ(scheduler.fill(packet, write), 16u);
    EXPECT_EQ(scheduler.fill(packet, write), 8u);
    EXPECT_EQ(scheduler.fill(packet, write), 0u);
    std::ranges::sort(keys);
    EXPECT_EQ(keys, (std::vector<Key>{ 0, 1, 2, 3, 4 }));
}

TYPED_TEST(Polled, FillRefusesASizeAboveWhatWasLeft)
{
    TypeParam scheduler(1);
    scheduler.schedule(0);
    std::vector<std::byte> packet(10);
    EXPECT_THROW(scheduler.fill(packet, [](Key, const std::span<std::byte> left) { return left.size() + 1; }),
                 std::length_error);
    EXPECT_TRUE(scheduler.isWaiting(0));
    EXPECT_EQ(scheduler.fill({}, [](Key, std::span<std::byte>) -> std::size_t { throw std::logic_error("no room"); }),
              0u);
}

TYPED_TEST(Polled, AKeyLosesItsRankWhenCountsAreRescaled)
{
    constexpr Key KEYS = 10;
    TypeParam scheduler(KEYS);
    scheduler.count(0, 1'000);
    for (int i = 0; i < 7; ++i) // until the unit of the counts is so large that all are rescaled
    {
        scheduler.fade(0.001);
    }
    ASSERT_GT(scheduler.popularity().rescales(), 0u);
    for (Key key = 1; key < 4; ++key)
    {
        scheduler.count(key, 100);
    }
    scheduler.rebalance();
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.schedule(key);
    }
    std::vector<int> sent(KEYS);
    scheduler.poll(10'000, [&](const Key key) {
        ++sent[key];
        scheduler.schedule(key);
        return 1;
    });
    EXPECT_NEAR(sent[0], sent[KEYS - 1], 5); // which was never counted
    EXPECT_GT(sent[1], 5 * sent[0]);
}

// Both keep their messages, and the one that was popular before is treated like the other again.
TYPED_TEST(Polled, FadingEvensOutTheShares)
{
    TypeParam scheduler(2, { .limits = { 10 }, .reserve = 0.01 });
    scheduler.count(0, 100.0);
    scheduler.rebalance();
    scheduler.schedule(0);
    scheduler.schedule(1);
    const auto shareOfTheFirst = [&] {
        int ofTheFirst = 0;
        scheduler.poll(10'000, [&](const Key key) {
            ofTheFirst += key == 0 ? 1 : 0;
            scheduler.schedule(key);
            return 1;
        });
        return ofTheFirst / 10'000.0;
    };
    EXPECT_GT(shareOfTheFirst(), 0.9);
    for (int i = 0; i < 20; ++i)
    {
        scheduler.fade(0.5);
    }
    EXPECT_EQ(scheduler.waiting(), 2u);
    EXPECT_NEAR(shareOfTheFirst(), 0.5, 0.02);
}

TYPED_TEST(Polled, RebalancesItselfUnlessToldNotTo)
{
    for (const bool itself : { true, false })
    {
        TypeParam scheduler(2, { .rebalancesItself = itself });
        scheduler.count(0, 1'000);
        scheduler.schedule(0);
        scheduler.schedule(1);
        EXPECT_TRUE(scheduler.isRebalanceDue());
        int ofTheFirst = 0;
        scheduler.poll(1'000, [&](const Key key) {
            ofTheFirst += key == 0 ? 1 : 0;
            scheduler.schedule(key);
            return 1;
        });
        EXPECT_EQ(scheduler.isRebalanceDue(), !itself);
        EXPECT_EQ(ofTheFirst > 900, itself) << ofTheFirst;
        EXPECT_EQ(ofTheFirst < 600, !itself) << ofTheFirst;

        std::array<std::byte, 8> packet{};
        scheduler.count(1, 1e6);
        scheduler.fill(packet, [](Key, std::span<std::byte>) { return 8; });
        EXPECT_EQ(scheduler.isRebalanceDue(), !itself);
    }
}

// Such as for currencies, of which some matter more, but whose trades nobody sees.
TYPED_TEST(Polled, SharesTheBytesByTheWeightsGiven)
{
    const auto expectShares = [](TypeParam& scheduler, const std::vector<double>& percent) {
        std::mt19937 random(1);
        std::vector<double> bytes(percent.size());
        double sum = 0.0;
        for (Key key = 0; key < percent.size(); ++key)
        {
            scheduler.schedule(key);
        }
        scheduler.poll(200'000, [&](const Key key) {
            const double size = 50 + random() % 200;
            bytes[key] += size;
            sum += size;
            scheduler.count(key); // changes nothing
            scheduler.schedule(key);
            return size;
        });
        for (Key key = 0; key < percent.size(); ++key)
        {
            EXPECT_NEAR(100 * bytes[key] / sum, percent[key], 0.02 * percent[key]) << key;
        }
    };
    const std::vector<double> byDay{ 40, 25, 15, 9.5, 5.5, 3, 1.5, 0.5 };
    const std::vector<double> byNight{ 10, 40, 5, 5, 25, 5, 5, 5 };
    TypeParam given(byDay.size(), { .weights = byDay });
    expectShares(given, byDay);
    given.setWeights(byNight);
    EXPECT_EQ(given.waiting(), byDay.size());
    expectShares(given, byNight);

    TypeParam counted(byDay.size());
    counted.count(7, 1'000);
    counted.rebalance();
    counted.setWeights(byDay);
    expectShares(counted, byDay);
}

/** What a callback may do with the key that it is called for, in all schedulers. */
template<typename AnyScheduler>
class Callback : public testing::Test
{
  protected:
    static constexpr Key KEYS = 20;

    static AnyScheduler make()
    {
        if constexpr (std::is_same_v<AnyScheduler, Scheduler<>>)
        {
            return AnyScheduler(
                { { .flows = KEYS / 2, .share = 0.6 }, { .flows = KEYS / 2, .share = 0.4, .isWeighted = false } });
        }
        else
        {
            return AnyScheduler(KEYS);
        }
    }

    /**
     * Runs two that differ only in what the callbacks do before they return, and expects the same keys from both.
     *
     * @param hasMore whether the keys wait again after they have sent
     */
    template<typename One, typename Other>
    static void expectTheSame(const bool hasMore, One&& one, Other&& other)
    {
        AnyScheduler first = make();
        AnyScheduler second = make();
        std::mt19937 random(5);
        for (int i = 0; i < 20'000; ++i)
        {
            for (int offered = 0; offered < 3; ++offered) // more than are sent, so that keys compete
            {
                const Key key = random() % KEYS;
                ASSERT_EQ(first.schedule(key), second.schedule(key)) << i;
            }
            const Key popular = random() % (1 + random() % KEYS);
            first.count(popular);
            second.count(popular);
            const int cost = 1 + static_cast<int>(random() % 9);
            std::optional<Key> sentByFirst;
            std::optional<Key> sentBySecond;
            ASSERT_EQ(first.poll(1,
                                 [&](const Key sending) {
                                     sentByFirst = sending;
                                     one(first, sending);
                                     return cost;
                                 }),
                      1u);
            ASSERT_EQ(second.poll(1,
                                  [&](const Key sending) {
                                      sentBySecond = sending;
                                      other(second, sending);
                                      return cost;
                                  }),
                      1u);
            ASSERT_EQ(sentByFirst, sentBySecond) << i;
            ASSERT_EQ(first.isWaiting(*sentByFirst), hasMore);
            ASSERT_EQ(second.isWaiting(*sentByFirst), hasMore);
            ASSERT_EQ(first.waiting(), second.waiting());
        }
    }
};

using AllSchedulers = testing::Types<WheelScheduler, DrrScheduler, RoundRobin, Scheduler<>>;
TYPED_TEST_SUITE(Callback, AllSchedulers);

TYPED_TEST(Callback, WhatIsScheduledAfterUnschedulingIsKept)
{
    this->expectTheSame(
        true, [](auto& scheduler, const Key key) { scheduler.schedule(key); },
        [](auto& scheduler, const Key key) {
            EXPECT_TRUE(scheduler.unschedule(key));
            EXPECT_TRUE(scheduler.schedule(key));
        });
}

TYPED_TEST(Callback, AKeyThatSentPaysAlsoIfItIsUnscheduled)
{
    this->expectTheSame(
        false, [](auto&, Key) {},
        [](auto& scheduler, const Key key) {
            EXPECT_FALSE(scheduler.schedule(key));
            EXPECT_TRUE(scheduler.unschedule(key));
        });
}

TYPED_TEST(Callback, AKeyThatCannotSendKeepsItsPlaceIfItIsScheduledAfterUnscheduling)
{
    auto scheduler = this->make();
    for (Key key = 0; key < this->KEYS; ++key)
    {
        scheduler.schedule(key);
    }
    const auto first = scheduler.front();
    EXPECT_EQ(scheduler.poll(1,
                             [&](const Key key) {
                                 scheduler.unschedule(key);
                                 scheduler.schedule(key);
                                 return 0;
                             }),
              0u);
    EXPECT_EQ(scheduler.front(), first);
    EXPECT_EQ(scheduler.waiting(), this->KEYS);
}

TYPED_TEST(Callback, AnUnscheduledKeyHasLeftIfTheCallbackThrows)
{
    auto scheduler = this->make();
    scheduler.schedule(3);
    scheduler.schedule(4);
    const Key first = *scheduler.front();
    EXPECT_THROW(scheduler.poll(1,
                                [&](const Key key) -> int {
                                    scheduler.unschedule(key);
                                    throw std::runtime_error("no connection");
                                }),
                 std::runtime_error);
    EXPECT_FALSE(scheduler.isWaiting(first));
    EXPECT_EQ(scheduler.waiting(), 1u);
    EXPECT_TRUE(scheduler.schedule(first));
}

// Against a set, with callbacks that schedule and unschedule any keys in any order.
TYPED_TEST(Callback, MayScheduleAndUnscheduleInAnyOrder)
{
    std::mt19937 random(6);
    auto scheduler = this->make();
    std::vector<bool> waiting(this->KEYS, false); // for the key that sends: whether it has more
    const auto change = [&](const Key key, const bool isWaiting) {
        ASSERT_EQ(scheduler.isWaiting(key), waiting[key]);
        ASSERT_EQ(isWaiting ? scheduler.schedule(key) : scheduler.unschedule(key), waiting[key] != isWaiting);
        waiting[key] = isWaiting;
        ASSERT_EQ(scheduler.isWaiting(key), isWaiting);
        ASSERT_EQ(scheduler.waiting(), static_cast<std::size_t>(std::ranges::count(waiting, true)));
    };
    for (int i = 0; i < 50'000; ++i)
    {
        change(random() % this->KEYS, true);
        change(random() % this->KEYS, false);
        scheduler.poll(random() % 4, [&](const Key key) {
            EXPECT_TRUE(waiting[key]);
            bool isChanged = false;
            for (auto changes = random() % 4; changes != 0; --changes)
            {
                const Key other = random() % 2 == 0 ? key : random() % this->KEYS;
                change(other, random() % 2 == 0);
                scheduler.count(random() % this->KEYS);
                isChanged = isChanged || other == key;
            }
            const int cost = static_cast<int>(random() % 3);
            waiting[key] = waiting[key] && (isChanged || cost == 0);
            return cost;
        });
        ASSERT_FALSE(this->HasFatalFailure()) << i;
        for (Key key = 0; key < this->KEYS; ++key)
        {
            ASSERT_EQ(scheduler.isWaiting(key), waiting[key]) << i;
        }
    }
}

#ifndef NDEBUG

TYPED_TEST(Callback, MistakesAreFoundByAsserts)
{
    GTEST_FLAG_SET(death_test_style, "threadsafe");
    auto scheduler = TestFixture::make();
    EXPECT_DEATH(scheduler.schedule(TestFixture::KEYS), "no such flow");
    EXPECT_DEATH(scheduler.count(TestFixture::KEYS), "no such flow");
    EXPECT_DEATH(scheduler.pop(), "pop\\(\\) without front");
    scheduler.schedule(0);
    const auto once = [](Key) { return 1; };
    EXPECT_DEATH(scheduler.poll(1, [&](Key) { return scheduler.poll(1, once); }), "must not call poll");
}

#endif

} // namespace
} // namespace org::limitless::quotepress
