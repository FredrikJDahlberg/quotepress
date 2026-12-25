#include "org/limitless/quotepress/Scheduler.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <memory>
#include <string>
#include <vector>

namespace org::limitless::quotepress {
namespace {

// Key k has a count proportional to 1 / (k + 1).
template<typename Value>
void countZipf(Scheduler<Value>& scheduler)
{
    for (Key key = 0; key < scheduler.popularity().keyCount(); ++key)
    {
        scheduler.count(key, 1'000.0 / (key + 1.0));
    }
    scheduler.rebalance();
}

TEST(Scheduler, SendsEverythingInOrderWhileItKeepsUp)
{
    Scheduler<int> scheduler(100);
    countZipf(scheduler);
    for (int i = 0; i < 1'000; ++i)
    {
        const Key key = static_cast<Key>(i * 37 % 100);
        EXPECT_FALSE(scheduler.offer(key, i));
        const auto item = scheduler.next();
        ASSERT_TRUE(item);
        EXPECT_EQ(item->key, key);
        EXPECT_EQ(item->value, i);
        EXPECT_FALSE(scheduler.next());
    }
}

TEST(Scheduler, SendsOnlyTheLatest)
{
    Scheduler<std::string> scheduler(2);
    EXPECT_FALSE(scheduler.offer(0, "old"));
    EXPECT_FALSE(scheduler.offer(1, "other"));
    EXPECT_TRUE(scheduler.offer(0, "new"));
    EXPECT_EQ(scheduler.waiting(), 2u);
    EXPECT_EQ(scheduler.next()->value, "new"); // in the place of the old one
    EXPECT_EQ(scheduler.next()->value, "other");
    EXPECT_EQ(scheduler.waiting(), 0u);
    EXPECT_FALSE(scheduler.next());
    EXPECT_FALSE(scheduler.offer(0, "newer"));
}

TEST(Scheduler, MergesUpdatesThatCarryOnlyChanges)
{
    Scheduler<std::vector<int>> scheduler(1);
    const auto merge = [](std::vector<int>& waiting, std::vector<int>&& newer) {
        waiting.insert(waiting.end(), newer.begin(), newer.end());
    };
    EXPECT_FALSE(scheduler.offer(0, { 1 }, merge));
    EXPECT_TRUE(scheduler.offer(0, { 2, 3 }, merge));
    EXPECT_EQ(scheduler.next()->value, (std::vector{ 1, 2, 3 }));
}

TEST(Scheduler, TakesValuesThatOnlyMove)
{
    Scheduler<std::unique_ptr<int>> scheduler(1);
    scheduler.offer(0, std::make_unique<int>(1));
    scheduler.offer(0, std::make_unique<int>(2));
    EXPECT_EQ(*scheduler.next()->value, 2);
}

class WithBuckets : public testing::TestWithParam<std::uint32_t>
{};

INSTANTIATE_TEST_SUITE_P(All, WithBuckets, testing::Values(1, 2, 10, 20, 64),
                         [](const auto& info) { return std::to_string(info.param); });

// With every key always waiting, a bucket's sends never stray from its share by more than one for every bucket.
TEST_P(WithBuckets, SharesTheSendsAsAssigned)
{
    Scheduler<int> scheduler(1'000, { .buckets = GetParam() });
    countZipf(scheduler);
    for (Key key = 0; key < 1'000; ++key)
    {
        scheduler.offer(key, 0);
    }
    std::vector<double> sends(GetParam(), 0.0);
    for (int i = 1; i <= 100'000; ++i)
    {
        const Key key = scheduler.next()->key;
        scheduler.offer(key, 0);
        sends[scheduler.popularity().bucketOf(key)] += 1.0;
        for (std::uint32_t bucket = 0; i % 1'000 == 0 && bucket < GetParam(); ++bucket)
        {
            const auto& popularity = scheduler.popularity();
            const double share = popularity.keysIn(bucket) != 0 ? popularity.shareOf(bucket) : 0.0;
            ASSERT_NEAR(sends[bucket], i * share, GetParam()) << "after " << i;
        }
    }
}

// The promise of the reserve, in the worst case: every key always waits.
TEST_P(WithBuckets, SendsEveryWaitingKeyInTime)
{
    constexpr std::size_t KEYS = 500;
    constexpr double RESERVE = 0.2;
    Scheduler<int> scheduler(KEYS, { .buckets = GetParam(), .reserve = RESERVE, .exponent = 1.0 });
    scheduler.count(0, 1e6); // the others have next to nothing
    scheduler.count(1, 1.0);
    scheduler.rebalance();
    std::vector<int> since(KEYS, 0);
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.offer(key, 0);
    }
    for (int i = 1; i <= 50'000; ++i)
    {
        const Key key = scheduler.next()->key;
        ASSERT_LE(i - since[key], KEYS / RESERVE + GetParam()) << "key " << key;
        since[key] = i;
        scheduler.offer(key, 0);
    }
}

TEST(Scheduler, AnIdleBucketSavesNothingUp)
{
    Scheduler<int> scheduler(2, { .buckets = 2, .reserve = 1.0 }); // half of the sends for either key
    scheduler.count(0, 9.0);
    scheduler.count(1, 1.0);
    scheduler.rebalance();
    for (int i = 0; i < 1'000; ++i)
    {
        scheduler.offer(0, 0);
        ASSERT_EQ(scheduler.next()->key, 0u);
    }
    int ofTheIdle = 0;
    for (int i = 0; i < 100; ++i)
    {
        scheduler.offer(0, 0);
        scheduler.offer(1, 0);
        ofTheIdle += scheduler.next()->key == 1 ? 1 : 0;
    }
    EXPECT_NEAR(ofTheIdle, 50, 1);
}

// Nor does it owe for sends that nobody else wanted.
TEST(Scheduler, SendingAloneCostsNothingLater)
{
    Scheduler<int> scheduler(2, { .buckets = 2, .reserve = 0.01, .exponent = 1.0 });
    scheduler.count(0, 1e6);
    scheduler.rebalance();
    for (int i = 0; i < 10; ++i)
    {
        scheduler.offer(1, 0);
        ASSERT_EQ(scheduler.next()->key, 1u);
    }
    scheduler.offer(0, 0);
    scheduler.offer(1, 0);
    int sends = 1;
    while (scheduler.next()->key != 1)
    {
        scheduler.offer(0, 0);
        ASSERT_LE(++sends, 2);
    }
}

TEST(Scheduler, ChargesABucketForTheCost)
{
    Scheduler<double> scheduler(2, { .buckets = 2, .reserve = 1.0 });
    scheduler.count(0, 9.0);
    scheduler.count(1, 1.0);
    scheduler.rebalance();
    int ofTheCostly = 0;
    for (int i = 0; i < 400; ++i)
    {
        scheduler.offer(0, 3.0); // takes three times as long, so it is sent a third as often
        scheduler.offer(1, 1.0);
        ofTheCostly += scheduler.next([](const double cost) { return cost; })->key == 0 ? 1 : 0;
    }
    EXPECT_NEAR(ofTheCostly, 100, 1);
}

TEST(Scheduler, ARebalanceKeepsWhatWaitsAndItsOrder)
{
    Scheduler<int> scheduler(50, { .buckets = 4 });
    for (Key key = 50; key-- > 0;)
    {
        scheduler.offer(key, static_cast<int>(key) * 10);
    }
    countZipf(scheduler);
    EXPECT_EQ(scheduler.waiting(), 50u);
    for (Key key = 50; key-- > 0;)
    {
        const auto item = scheduler.next();
        ASSERT_TRUE(item);
        EXPECT_EQ(item->key, key);
        EXPECT_EQ(item->value, static_cast<int>(key) * 10);
    }
    EXPECT_FALSE(scheduler.next());
}

// It takes longer while the popular keys change all the time, and with them the limits, the buckets and the shares: as
// what is left in a bucket is sent, so its share shrinks. 2.2 times as long is the most seen.
TEST_P(WithBuckets, SendsEveryWaitingKeyInTimeWhileKeysMove)
{
    constexpr std::size_t KEYS = 500;
    constexpr double RESERVE = 0.2;
    std::vector<double> powers;
    for (std::uint32_t bucket = 1; bucket < GetParam(); ++bucket)
    {
        powers.push_back(std::pow(2.0, bucket % 32)); // ascending once sorted
    }
    std::ranges::sort(powers);
    for (const auto& limits : { std::vector<double>{}, powers })
    {
        Scheduler<int> scheduler(
            KEYS, { .buckets = GetParam(), .limits = limits, .reserve = RESERVE, .exponent = 1.0, .historyPerKey = 5 });
        std::vector<int> since(KEYS, 0);
        for (Key key = 0; key < KEYS; ++key)
        {
            scheduler.offer(key, 0);
        }
        for (int i = 1; i <= 100'000; ++i)
        {
            scheduler.count(static_cast<Key>((i / 700 * 37 + i % 3) % KEYS), 1.0 + i % 50);
            if (scheduler.isRebalanceDue())
            {
                scheduler.rebalance();
            }
            const Key key = scheduler.next()->key;
            ASSERT_LE(i - since[key], 3.0 * KEYS / RESERVE + GetParam()) << "key " << key;
            since[key] = i;
            scheduler.offer(key, 0);
        }
    }
}

} // namespace
} // namespace org::limitless::quotepress
