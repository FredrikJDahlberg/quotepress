#include "org/limitless/quotepress/Scheduler.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <optional>
#include <string>
#include <vector>

namespace org::limitless::quotepress {
namespace {

// Key k has a count proportional to 1 / (k + 1).
void countZipf(Scheduler& scheduler)
{
    for (Key key = 0; key < scheduler.popularity().keyCount(); ++key)
    {
        scheduler.count(key, 1'000.0 / (key + 1.0));
    }
    scheduler.rebalance();
}

std::optional<Key> next(Scheduler& scheduler, const double cost = 1.0)
{
    const auto key = scheduler.front();
    if (key)
    {
        scheduler.pop(cost);
    }
    return key;
}

TEST(Scheduler, SendsEverythingInOrderWhileItKeepsUp)
{
    Scheduler scheduler(100);
    countZipf(scheduler);
    for (int i = 0; i < 1'000; ++i)
    {
        const Key key = static_cast<Key>(i * 37 % 100);
        EXPECT_TRUE(scheduler.schedule(key));
        EXPECT_EQ(next(scheduler), key);
        EXPECT_FALSE(next(scheduler));
    }
}

TEST(Scheduler, AKeyThatWaitsKeepsItsPlace)
{
    Scheduler scheduler(2);
    EXPECT_TRUE(scheduler.schedule(0));
    EXPECT_TRUE(scheduler.schedule(1));
    EXPECT_FALSE(scheduler.schedule(0));
    EXPECT_EQ(scheduler.waiting(), 2u);
    EXPECT_EQ(next(scheduler), 0u);
    EXPECT_FALSE(scheduler.isWaiting(0));
    EXPECT_TRUE(scheduler.isWaiting(1));
    EXPECT_EQ(next(scheduler), 1u);
    EXPECT_EQ(scheduler.waiting(), 0u);
    EXPECT_FALSE(next(scheduler));
    EXPECT_TRUE(scheduler.schedule(0));
}

class WithBuckets : public testing::TestWithParam<std::uint32_t>
{};

INSTANTIATE_TEST_SUITE_P(All, WithBuckets, testing::Values(1, 2, 10, 20, 64),
                         [](const auto& info) { return std::to_string(info.param); });

// With every key always waiting, a bucket's sends never stray from its share by more than one for every bucket.
TEST_P(WithBuckets, SharesTheSendsAsAssigned)
{
    Scheduler scheduler(1'000, { .buckets = GetParam() });
    countZipf(scheduler);
    for (Key key = 0; key < 1'000; ++key)
    {
        scheduler.schedule(key);
    }
    std::vector<double> sends(GetParam(), 0.0);
    for (int i = 1; i <= 100'000; ++i)
    {
        const Key key = *next(scheduler);
        scheduler.schedule(key);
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
    Scheduler scheduler(KEYS, { .buckets = GetParam(), .reserve = RESERVE, .exponent = 1.0 });
    scheduler.count(0, 1e6); // the others have next to nothing
    scheduler.count(1, 1.0);
    scheduler.rebalance();
    std::vector<int> since(KEYS, 0);
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.schedule(key);
    }
    for (int i = 1; i <= 50'000; ++i)
    {
        const Key key = *next(scheduler);
        ASSERT_LE(i - since[key], KEYS / RESERVE + GetParam()) << "key " << key;
        since[key] = i;
        scheduler.schedule(key);
    }
}

TEST(Scheduler, AnIdleBucketSavesNothingUp)
{
    Scheduler scheduler(2, { .buckets = 2, .reserve = 1.0 }); // half of the sends for either key
    scheduler.count(0, 9.0);
    scheduler.count(1, 1.0);
    scheduler.rebalance();
    for (int i = 0; i < 1'000; ++i)
    {
        scheduler.schedule(0);
        ASSERT_EQ(*next(scheduler), 0u);
    }
    int ofTheIdle = 0;
    for (int i = 0; i < 100; ++i)
    {
        scheduler.schedule(0);
        scheduler.schedule(1);
        ofTheIdle += *next(scheduler) == 1 ? 1 : 0;
    }
    EXPECT_NEAR(ofTheIdle, 50, 1);
}

// Nor does it owe for sends that nobody else wanted.
TEST(Scheduler, SendingAloneCostsNothingLater)
{
    Scheduler scheduler(2, { .buckets = 2, .reserve = 0.01, .exponent = 1.0 });
    scheduler.count(0, 1e6);
    scheduler.rebalance();
    for (int i = 0; i < 10; ++i)
    {
        scheduler.schedule(1);
        ASSERT_EQ(*next(scheduler), 1u);
    }
    scheduler.schedule(0);
    scheduler.schedule(1);
    int sends = 1;
    while (*next(scheduler) != 1)
    {
        scheduler.schedule(0);
        ASSERT_LE(++sends, 2);
    }
}

TEST(Scheduler, ChargesABucketForTheCost)
{
    Scheduler scheduler(2, { .buckets = 2, .reserve = 1.0 });
    scheduler.count(0, 9.0);
    scheduler.count(1, 1.0);
    scheduler.rebalance();
    int ofTheCostly = 0;
    for (int i = 0; i < 400; ++i)
    {
        scheduler.schedule(0); // takes three times as long, so it is sent a third as often
        scheduler.schedule(1);
        const Key key = *scheduler.front();
        scheduler.pop(key == 0 ? 3.0 : 1.0);
        ofTheCostly += key == 0 ? 1 : 0;
    }
    EXPECT_NEAR(ofTheCostly, 100, 1);
}

TEST(Scheduler, ARebalanceKeepsWhatWaitsAndItsOrder)
{
    Scheduler scheduler(50, { .buckets = 4 });
    for (Key key = 0; key < 50; ++key)
    {
        scheduler.count(key, 1'000.0 / (key + 1.0));
    }
    for (Key key = 50; key-- > 0;)
    {
        scheduler.schedule(key);
    }
    scheduler.rebalance();
    EXPECT_EQ(scheduler.waiting(), 50u);
    for (Key key = 50; key-- > 0;)
    {
        ASSERT_EQ(next(scheduler), key);
    }
    EXPECT_FALSE(next(scheduler));
}

// The opening: no counts yet, and every key waits before the last one starts to trade. Once it passes a
// limit it does not wait for the thousands before it.
TEST(Scheduler, AKeyThatBecomesPopularLeavesTheLineAtTheOpening)
{
    constexpr Key KEYS = 10'000;
    constexpr Key POPULAR = KEYS - 1;
    for (const Settings& settings : { Settings{ .limits = { 10, 100 } }, Settings{} })
    {
        Scheduler scheduler(KEYS, settings);
        for (Key key = 0; key < KEYS; ++key)
        {
            scheduler.schedule(key);
        }
        int sends = 0;
        for (Key key = 0; key != POPULAR; ++sends)
        {
            ASSERT_LT(sends, 100);
            scheduler.count(POPULAR); // a trade for each send
            if (scheduler.isRebalanceDue())
            {
                scheduler.rebalance();
            }
            key = *next(scheduler);
        }
        EXPECT_EQ(scheduler.waiting(), KEYS - static_cast<std::size_t>(sends));
    }
}

TEST(Scheduler, PopTakesWhatFrontGaveAlsoIfItMovedSince)
{
    Scheduler scheduler(3, { .limits = { 10, 100 } });
    for (Key key = 0; key < 3; ++key)
    {
        scheduler.schedule(key);
    }
    EXPECT_EQ(scheduler.front(), 0u);
    scheduler.count(0, 50.0);
    scheduler.pop();
    EXPECT_FALSE(scheduler.isWaiting(0));
    EXPECT_EQ(next(scheduler), 1u);
    EXPECT_EQ(next(scheduler), 2u);
    EXPECT_FALSE(scheduler.front());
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
        Scheduler scheduler(
            KEYS, { .buckets = GetParam(), .limits = limits, .reserve = RESERVE, .exponent = 1.0, .historyPerKey = 5 });
        std::vector<int> since(KEYS, 0);
        for (Key key = 0; key < KEYS; ++key)
        {
            scheduler.schedule(key);
        }
        for (int i = 1; i <= 100'000; ++i)
        {
            scheduler.count(static_cast<Key>((i / 700 * 37 + i % 3) % KEYS), 1.0 + i % 50);
            if (scheduler.isRebalanceDue())
            {
                scheduler.rebalance();
            }
            const Key key = *next(scheduler);
            ASSERT_LE(i - since[key], 3.0 * KEYS / RESERVE + GetParam()) << "key " << key;
            since[key] = i;
            scheduler.schedule(key);
        }
    }
}

} // namespace
} // namespace org::limitless::quotepress
