#include "org/limitless/quotepress/WheelScheduler.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <random>
#include <set>
#include <stdexcept>
#include <tuple>
#include <vector>

namespace org::limitless::quotepress {
namespace {

// Against a sorted set, with turns from the next one to very far off, and removals from the middle.
TEST(Wheel, KeepsTheOrderOfASortedSet)
{
    constexpr Key KEYS = 300;
    std::mt19937_64 random(5);
    Wheel wheel(KEYS);
    std::set<std::tuple<std::uint64_t, int, Key>> sorted; // turn, order of adding, key
    std::vector<std::set<std::tuple<std::uint64_t, int, Key>>::iterator> at(KEYS, sorted.end());
    for (int i = 0; i < 300'000; ++i)
    {
        const Key key = static_cast<Key>(random() % KEYS);
        if (at[key] != sorted.end())
        {
            wheel.remove(key);
            sorted.erase(at[key]);
            at[key] = sorted.end();
        }
        else
        {
            const std::uint64_t turn = wheel.now() + (random() >> (64 - random() % 45 - 1)); // up to 2^45 ahead
            ASSERT_LT(turn, std::uint64_t{ 1 } << 63);
            wheel.add(key, turn);
            at[key] = sorted.emplace(turn, i, key).first;
        }
        ASSERT_EQ(wheel.isEmpty(), sorted.empty());
        if (random() % 3 == 0 && !sorted.empty())
        {
            const auto [turn, order, first] = *sorted.begin();
            ASSERT_EQ(wheel.first(), first);
            ASSERT_EQ(wheel.now(), turn);
            wheel.remove(first);
            sorted.erase(sorted.begin());
            at[first] = sorted.end();
        }
    }
}

TEST(Wheel, ReachesTheLastTurn)
{
    Wheel wheel(2);
    EXPECT_EQ(wheel.first(), Wheel::NONE);
    wheel.add(0, ~std::uint64_t{ 0 });
    wheel.add(1, 1);
    EXPECT_EQ(wheel.first(), 1u);
    wheel.remove(1);
    EXPECT_EQ(wheel.first(), 0u);
    EXPECT_EQ(wheel.now(), ~std::uint64_t{ 0 });
}

// Each key gets its share of the cost, although the keys of a bucket differ in what their messages cost.
TEST(WheelScheduler, EachKeyPaysForItself)
{
    constexpr Key KEYS = 100;
    WheelScheduler scheduler(KEYS, {});
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.count(key, 1'000.0 / (key + 1.0));
    }
    scheduler.rebalance();
    std::vector<double> spent(KEYS, 0.0);
    double total = 0.0;
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.schedule(key);
    }
    for (int i = 0; i < 400'000; ++i)
    {
        const Key key = *scheduler.front();
        const double cost = 1.0 + key % 7;
        scheduler.pop(cost);
        scheduler.schedule(key);
        spent[key] += cost;
        total += cost;
    }
    const auto& popularity = scheduler.popularity();
    for (Key key = 0; key < KEYS; ++key)
    {
        const std::uint32_t bucket = popularity.bucketOf(key);
        const double share = popularity.shareOf(bucket) / static_cast<double>(popularity.keysIn(bucket));
        EXPECT_NEAR(spent[key] / total / share, 1.0, 0.01) << "key " << key;
    }
}

// Against a set, with rebalances, idle spells and other calls in between front() and pop().
TEST(WheelScheduler, SendsEveryKeyThatWaitsOnce)
{
    constexpr Key KEYS = 50;
    std::mt19937 random(9);
    WheelScheduler scheduler(KEYS, { .historyPerKey = 3 });
    std::set<Key> waiting;
    for (int i = 0; i < 200'000; ++i)
    {
        if (i / 1'000 % 3 != 0 || random() % 4 == 0) // more, and then less, than is sent
        {
            const Key key = random() % KEYS;
            ASSERT_EQ(scheduler.schedule(key), waiting.insert(key).second);
        }
        const auto front = scheduler.front();
        ASSERT_EQ(front.has_value(), !waiting.empty());
        scheduler.count(random() % (1 + random() % KEYS), 1 + random() % 20);
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        if (front && random() % 4 != 0)
        {
            ASSERT_FALSE(scheduler.schedule(*front));
            scheduler.pop(0.1 + random() % 5);
            ASSERT_EQ(waiting.erase(*front), 1u);
            ASSERT_FALSE(scheduler.isWaiting(*front));
        }
        ASSERT_EQ(scheduler.waiting(), waiting.size());
    }
}

// The promise of the reserve, also while the popular keys change all the time.
TEST(WheelScheduler, SendsEveryWaitingKeyInTime)
{
    constexpr std::size_t KEYS = 300;
    constexpr double RESERVE = 0.2;
    for (const double history : { 2.0, 5.0, 100.0 })
    {
        std::mt19937 random(1);
        WheelScheduler scheduler(KEYS, { .reserve = RESERVE, .exponent = 1.0, .historyPerKey = history });
        std::vector<int> since(KEYS, 0);
        for (Key key = 0; key < KEYS; ++key)
        {
            scheduler.schedule(key);
        }
        Key hot = 0;
        for (int i = 1; i <= 150'000; ++i)
        {
            hot = random() % 500 == 0 ? random() % KEYS : hot;
            scheduler.count((hot + random() % (1 + random() % 20)) % KEYS, 1 + random() % 30);
            if (scheduler.isRebalanceDue())
            {
                scheduler.rebalance();
            }
            const Key key = *scheduler.front();
            ASSERT_LE(i - since[key], 1.5 * KEYS / RESERVE) << "key " << key;
            since[key] = i;
            scheduler.pop();
            scheduler.schedule(key);
        }
    }
}

// The second key has 1 send in 200. On average it waits for half of that, and not for more after it has sent alone.
TEST(WheelScheduler, SendingAloneCostsNothingLater)
{
    WheelScheduler scheduler(2, { .buckets = 2, .reserve = 0.01, .exponent = 1.0, .historyPerKey = 1e6 });
    scheduler.count(0, 1e6);
    scheduler.rebalance();
    int sends = 0;
    for (int round = 0; round < 1'000; ++round)
    {
        scheduler.schedule(1);
        ASSERT_EQ(*scheduler.front(), 1u);
        scheduler.pop();
        scheduler.schedule(0);
        scheduler.schedule(1);
        while (*scheduler.front() != 1)
        {
            scheduler.pop();
            scheduler.schedule(0);
            ++sends;
        }
        scheduler.pop();
        ASSERT_EQ(*scheduler.front(), 0u);
        scheduler.pop();
    }
    EXPECT_NEAR(sends / 1'000.0, 100.0, 5.0);
}

TEST(WheelScheduler, AKeyThatBecomesPopularDoesNotWaitForItsOldTurn)
{
    constexpr Key KEYS = 1'000;
    WheelScheduler scheduler(KEYS, { .limits = { 10, 100 } });
    scheduler.count(0, 1'000.0);
    scheduler.count(1, 1'000.0);
    scheduler.rebalance();
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.schedule(key);
    }
    scheduler.count(KEYS - 1, 1'000.0);
    int sends = 1;
    while (*scheduler.front() != KEYS - 1)
    {
        const Key key = *scheduler.front();
        scheduler.pop();
        scheduler.schedule(key);
        ASSERT_LT(++sends, 100);
    }
}

// Turns that would run out of 64 bits are set back without a change of order or shares.
TEST(WheelScheduler, GoesOnWhenTurnsRunOut)
{
    WheelScheduler scheduler(3, { .buckets = 1 }, 0x1.0p-58);
    std::vector<int> sends(3, 0);
    for (Key key = 0; key < 3; ++key)
    {
        scheduler.schedule(key);
    }
    for (int i = 0; i < 3'000; ++i)
    {
        const Key key = *scheduler.front();
        scheduler.pop();
        scheduler.schedule(key);
        ++sends[key];
    }
    EXPECT_EQ(sends, (std::vector{ 1'000, 1'000, 1'000 }));
}

TEST(WheelScheduler, RejectsBadSettings)
{
    EXPECT_THROW(WheelScheduler(0), std::invalid_argument);
    EXPECT_THROW(WheelScheduler(1, {}, 0.0), std::invalid_argument);
}

} // namespace
} // namespace org::limitless::quotepress
