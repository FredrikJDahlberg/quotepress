// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#include "org/limitless/quotepress/Popularity.hpp"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace org::limitless::quotepress {
namespace {

Popularity counted(const std::vector<double>& counts, const Settings& settings)
{
    Popularity popularity(counts.size(), settings);
    for (Key key = 0; key < counts.size(); ++key)
    {
        popularity.count(key, counts[key]);
    }
    popularity.rebalance();
    return popularity;
}

std::vector<std::uint32_t> bucketsOf(const Popularity& popularity)
{
    std::vector<std::uint32_t> buckets;
    for (Key key = 0; key < popularity.keyCount(); ++key)
    {
        buckets.push_back(popularity.bucketOf(key));
    }
    return buckets;
}

using Buckets = std::vector<std::uint32_t>;

TEST(Popularity, EachBucketStartsAtHalfOfTheNext)
{
    // The highest is 32, so the limits are 16, 8 and 4, and the other buckets are empty.
    EXPECT_EQ(bucketsOf(counted({ 16, 4, 32, 4, 8, 0 }, { .buckets = 10 })), (Buckets{ 9, 7, 9, 7, 8, 0 }));
    EXPECT_EQ(bucketsOf(counted({ 16, 4, 32, 4, 8, 0 }, { .buckets = 3 })), (Buckets{ 2, 0, 2, 0, 1, 0 }));
}

TEST(Popularity, LimitsFollowTheHighestCount)
{
    const std::vector<double> counts{ 1, 3, 10, 40, 170, 600, 2'500, 2'600 };
    std::vector<double> more = counts;
    std::ranges::transform(more, more.begin(), [](const double count) { return 1'024.0 * count; });
    EXPECT_EQ(bucketsOf(counted(more, {})), bucketsOf(counted(counts, {})));
    // The limits are 1,280, 640 and so on down to 1.25, as 2,600 is in the range from 2,560.
    EXPECT_EQ(bucketsOf(counted(counts, { .buckets = 20 })), (Buckets{ 8, 10, 12, 14, 16, 17, 19, 19 }));
}

TEST(Popularity, TellsLittleCountedKeysFromThoseNeverCounted)
{
    // Such as ordinary books among many warrants, while a few keys are counted far more.
    const auto buckets = bucketsOf(counted({ 200'000, 100, 1, 0 }, {}));
    EXPECT_GT(buckets[0], buckets[1]);
    EXPECT_GT(buckets[1], buckets[2]);
    EXPECT_GT(buckets[2], buckets[3]);
}

TEST(Popularity, ADominantKeyHasABucketOfItsOwn)
{
    for (const std::uint32_t buckets : { 2u, 10u, 20u, 64u })
    {
        const auto popularity = counted({ 1, 2, 90, 3, 4 }, { .buckets = buckets });
        EXPECT_EQ(popularity.bucketOf(2), buckets - 1);
        EXPECT_EQ(popularity.keysIn(buckets - 1), 1u);
    }
}

TEST(Popularity, KeysNeverCountedAreInTheLowestBucket)
{
    EXPECT_EQ(bucketsOf(counted({ 0, 0, 0 }, {})), (Buckets{ 0, 0, 0 }));
    EXPECT_EQ(bucketsOf(counted({ 0, 5, 0, 5 }, {})), (Buckets{ 0, 19, 0, 19 }));
    EXPECT_EQ(bucketsOf(counted({ 0, 5, 0, 5 }, { .buckets = 1 })), (Buckets{ 0, 0, 0, 0 }));
}

TEST(Popularity, KeepsGivenLimits)
{
    auto popularity = counted({ 0, 9, 10, 90, 110, 100'000 }, { .limits = { 10, 100 }, .historyPerKey = 1e6 });
    EXPECT_EQ(popularity.bucketCount(), 3u);
    EXPECT_EQ(bucketsOf(popularity), (Buckets{ 0, 0, 1, 1, 2, 2 }));
    popularity.count(1); // at once
    EXPECT_EQ(popularity.bucketOf(1), 1u);
    popularity.count(0, 1'000.0);
    EXPECT_EQ(popularity.bucketOf(0), 2u);
}

TEST(Popularity, LimitsRiseByAFactor)
{
    EXPECT_EQ(risingLimits(3, 10, 10), (std::vector<double>{ 10, 100 }));
    EXPECT_EQ(risingLimits(2, 5, 10), (std::vector<double>{ 5 }));
    EXPECT_NEAR(factorFor(10, 10, 100'000), 2.78, 0.01);
    const auto limits = risingLimits(10, 10, factorFor(10, 10, 100'000));
    ASSERT_EQ(limits.size(), 9u);
    EXPECT_NEAR(limits.back() * factorFor(10, 10, 100'000), 100'000, 1e-6);
    EXPECT_EQ(factorFor(10, 10, 3), 1.0);
    EXPECT_THROW((void)risingLimits(1, 10, 10), std::invalid_argument);
    EXPECT_THROW((void)risingLimits(3, 0, 10), std::invalid_argument);
    EXPECT_THROW((void)risingLimits(3, 10, 0.5), std::invalid_argument);
}

// A bucket that is empty now may get a key before the next rebalance.
TEST(Popularity, EveryBucketHasAShare)
{
    for (const Settings& settings : { Settings{}, Settings{ .limits = { 10, 100 } } })
    {
        for (const auto& counts : { std::vector<double>{ 0, 0 }, std::vector<double>{ 1, 0 } })
        {
            const auto popularity = counted(counts, settings);
            for (std::uint32_t bucket = 0; bucket < popularity.bucketCount(); ++bucket)
            {
                EXPECT_GT(popularity.shareOf(bucket), 0.0);
            }
        }
    }
}

TEST(Popularity, ItsLimitsCanBeUsedAnotherDay)
{
    std::vector<double> counts;
    for (int key = 0; key < 1'000; ++key)
    {
        counts.push_back(50'000.0 / (key + 1));
    }
    counts.push_back(0.0);
    const auto past = counted(counts, {});
    const auto today = counted(counts, { .limits = past.limits() });
    EXPECT_EQ(bucketsOf(today), bucketsOf(past));
}

// The table must agree with the counts, whatever was counted and however often the counts were halved.
TEST(Popularity, KeepsTrackOfItsKeys)
{
    Popularity popularity(7, { .buckets = 5, .historyPerKey = 1.0 }); // so that it halves every few counts
    for (std::uint32_t i = 0; i < 20'000; ++i)
    {
        popularity.count((i * i / 7 + i) % 7, 1.0 + i % 3);
        popularity.rebalance();
        std::vector<std::size_t> keys(5, 0);
        for (Key key = 0; key < 7; ++key)
        {
            ++keys[popularity.bucketOf(key)];
        }
        double shares = 0.0;
        for (std::uint32_t bucket = 0; bucket < 5; ++bucket)
        {
            ASSERT_EQ(popularity.keysIn(bucket), keys[bucket]) << "after " << i;
            shares += keys[bucket] != 0 ? popularity.shareOf(bucket) : 0.0;
        }
        ASSERT_NEAR(shares, 1.0, 1e-9);
    }
}

TEST(Popularity, EqualKeysShareABucket)
{
    const auto popularity = counted(std::vector(1'000, 3.0), {});
    const std::uint32_t highest = popularity.bucketCount() - 1;
    EXPECT_EQ(popularity.keysIn(highest), 1'000u);
    EXPECT_NEAR(popularity.shareOf(highest), 1.0, 1e-12);
}

TEST(Popularity, SharesFollowTheExponentAndTheReserve)
{
    // With one more for each, a key with 64 and four with 4: 80 % and 20 %, roots of 0.8 and of 4 * 0.2.
    const std::vector<double> counts{ 63, 3, 3, 3, 3 };
    const auto byRoot = counted(counts, { .buckets = 2, .reserve = 0.1, .exponent = 0.5 });
    EXPECT_NEAR(byRoot.shareOf(1), 0.1 / 5 + 0.9 * 0.5, 1e-12);
    EXPECT_NEAR(byRoot.shareOf(0), 0.1 * 4 / 5 + 0.9 * 0.5, 1e-12);
    const auto byCount = counted(counts, { .buckets = 2, .reserve = 0.1, .exponent = 1.0 });
    EXPECT_NEAR(byCount.shareOf(1), 0.1 / 5 + 0.9 * 0.8, 1e-12);
    const auto alike = counted(counts, { .buckets = 2, .reserve = 0.1, .exponent = 0.0 });
    EXPECT_NEAR(alike.shareOf(1), 0.2, 1e-12);
    EXPECT_NEAR(alike.shareOf(0), 0.8, 1e-12);
}

TEST(Popularity, IsDueOftenAtFirstAndSeldomLater)
{
    Popularity popularity(100, { .growth = 0.1, .historyPerKey = 1e6 });
    EXPECT_FALSE(popularity.isRebalanceDue());
    std::vector<int> times;
    for (int trade = 1; trade <= 10'000; ++trade)
    {
        popularity.count(static_cast<Key>(trade % 100));
        if (popularity.isRebalanceDue())
        {
            popularity.rebalance();
            times.push_back(trade);
        }
    }
    EXPECT_EQ(times.front(), 1);
    EXPECT_LT(times.size(), 90u); // 10 at first, then each 10 % further on: log(1,000) / log(1.1) is 72
    EXPECT_GT(times.back() - times[times.size() - 2], 500);
}

// A key that becomes popular late overtakes, because old counts fade.
TEST(Popularity, ForgetsThePast)
{
    Popularity popularity(10, { .historyPerKey = 100 });
    const auto trade = [&](const Key key, const int count) {
        for (int i = 0; i < count; ++i)
        {
            popularity.count(key);
            if (popularity.isRebalanceDue())
            {
                popularity.rebalance();
            }
        }
    };
    const std::uint32_t highest = popularity.bucketCount() - 1;
    trade(3, 100'000);
    EXPECT_EQ(popularity.bucketOf(3), highest);
    trade(7, 2'000);
    EXPECT_EQ(popularity.bucketOf(7), highest);
    EXPECT_LT(popularity.bucketOf(3), highest);
}

TEST(Popularity, RejectsBadSettings)
{
    const auto make = [](const std::size_t keys, const Settings& settings) { Popularity popularity(keys, settings); };
    EXPECT_NO_THROW(make(1, {}));
    EXPECT_THROW(make(0, {}), std::invalid_argument);
    EXPECT_THROW(make(1, { .buckets = 0 }), std::invalid_argument);
    EXPECT_THROW(make(1, { .buckets = 65 }), std::invalid_argument);
    EXPECT_THROW(make(1, { .limits = { 100, 10 } }), std::invalid_argument);
    EXPECT_THROW(make(1, { .limits = { 0, 10 } }), std::invalid_argument);
    EXPECT_THROW(make(1, { .limits = std::vector(64, 1.0) }), std::invalid_argument);
    EXPECT_THROW(make(1, { .reserve = 0.0 }), std::invalid_argument);
    EXPECT_THROW(make(1, { .exponent = std::numeric_limits<double>::quiet_NaN() }), std::invalid_argument);
}

// A key that is not counted any more goes down one bucket after another, while one that still is stays.
TEST(Popularity, FadingTakesDownWhatIsNotCountedAnyMore)
{
    Popularity popularity(3, { .limits = { 10, 100 } });
    popularity.count(0, 200.0);
    popularity.count(1, 200.0);
    popularity.rebalance();
    EXPECT_EQ(popularity.bucketOf(0), 2u);
    for (int i = 0; i < 2; ++i)
    {
        popularity.fade(0.5);
        popularity.count(1, 100.0);
    }
    EXPECT_EQ(popularity.bucketOf(0), 1u); // 50
    EXPECT_EQ(popularity.bucketOf(1), 2u); // 200
    for (int i = 0; i < 3; ++i)
    {
        popularity.fade(0.5);
        popularity.count(1, 100.0);
    }
    EXPECT_EQ(popularity.bucketOf(0), 0u); // 6
    EXPECT_EQ(popularity.bucketOf(1), 2u);
    EXPECT_GT(popularity.shareOf(0), popularity.leastShare()); // but it is never left out
}

// Also when the counts are rescaled, which happens a few times here.
TEST(Popularity, FadingIsTheSameAsCountingLess)
{
    constexpr Key KEYS = 50;
    const Settings settings{ .limits = { 1, 10, 100 }, .historyPerKey = 1e12 };
    Popularity faded(KEYS, settings);
    std::vector<double> counts(KEYS, 0.0);
    for (int round = 0; round < 300; ++round)
    {
        for (Key key = 0; key < KEYS; ++key)
        {
            const double amount = (round * 7 + key) % 13 == 0 ? 3.0 * key : 0.0;
            faded.count(key, amount);
            counts[key] += amount;
        }
        faded.fade(0.6);
        for (double& count : counts)
        {
            count *= 0.6;
        }
    }
    Popularity counted(KEYS, settings);
    for (Key key = 0; key < KEYS; ++key)
    {
        counted.count(key, counts[key]);
    }
    counted.rebalance();
    // The limits are rounded to a range of counts, so the few keys next to one may be on either side of it.
    int different = 0;
    for (Key key = 0; key < KEYS; ++key)
    {
        different += faded.bucketOf(key) != counted.bucketOf(key) ? 1 : 0;
    }
    EXPECT_LE(different, 3);
}

TEST(Popularity, FadesToNothingWithoutHarm)
{
    Popularity popularity(4, {});
    popularity.count(0, 1e6);
    for (int i = 0; i < 5'000; ++i)
    {
        popularity.fade(0.5);
    }
    popularity.count(1);
    popularity.rebalance();
    EXPECT_GT(popularity.bucketOf(1), popularity.bucketOf(0));
    double sum = 0.0;
    for (std::uint32_t bucket = 0; bucket < popularity.bucketCount(); ++bucket)
    {
        sum += popularity.keysIn(bucket) != 0 ? popularity.shareOf(bucket) : 0.0;
    }
    EXPECT_NEAR(sum, 1.0, 1e-9);
    EXPECT_THROW(popularity.fade(0.0), std::invalid_argument);
    EXPECT_THROW(popularity.fade(1.1), std::invalid_argument);
    EXPECT_THROW(popularity.fade(std::nan("")), std::invalid_argument);
}

// One NaN would make all shares NaN, and with those no flow of DrrScheduler ever has its turn.
TEST(Popularity, AnUnusableAmountDoesNoHarm)
{
    Popularity popularity(3, {});
    popularity.count(0, 0.0);
    popularity.count(1, 5.0);
    for (const double bad : { -1.0, std::nan(""), std::numeric_limits<double>::infinity(), 1e101 })
    {
#ifdef NDEBUG
        popularity.count(0, bad);
#else
        GTEST_FLAG_SET(death_test_style, "threadsafe");
        EXPECT_DEATH(popularity.count(0, bad), "an amount must be");
#endif
    }
    EXPECT_TRUE(popularity.isRebalanceDue());
    popularity.rebalance();
    EXPECT_EQ(popularity.bucketOf(0), popularity.bucketOf(2)); // never counted
    popularity.count(2, 1e100);
    popularity.rebalance();
    double sum = 0.0;
    for (std::uint32_t bucket = 0; bucket < popularity.bucketCount(); ++bucket)
    {
        sum += popularity.keysIn(bucket) != 0 ? popularity.shareOf(bucket) : 0.0;
    }
    EXPECT_NEAR(sum, 1.0, 1e-9);
}

TEST(Popularity, TakesWeightsInPlaceOfCounts)
{
    Popularity popularity(5, { .weights = { 24, 13, 1, 1, 11 } });
    EXPECT_TRUE(popularity.hasWeights());
    const std::vector<std::uint32_t> buckets{ 3, 2, 0, 0, 1 }; // those with the same weight share one
    EXPECT_EQ(bucketsOf(popularity), buckets);
    EXPECT_NEAR(popularity.shareOf(3), 0.48, 1e-12);
    EXPECT_NEAR(popularity.shareOf(0), 0.04, 1e-12);
    EXPECT_NEAR(popularity.leastShare(), 0.02, 1e-12);
    EXPECT_TRUE(popularity.limits().empty());

    popularity.count(2, 1e6);
    EXPECT_FALSE(popularity.isRebalanceDue());
    popularity.rebalance();
    popularity.fade(0.5);
    EXPECT_EQ(bucketsOf(popularity), buckets);
    EXPECT_NEAR(popularity.shareOf(3), 0.48, 1e-12);
}

TEST(Popularity, RejectsBadWeights)
{
    EXPECT_THROW(Popularity(2, { .weights = { 1 } }), std::invalid_argument);
    EXPECT_THROW(Popularity(2, { .weights = { 1, 0 } }), std::invalid_argument);
    EXPECT_THROW(Popularity(2, { .weights = { 1, 1 }, .limits = { 10 } }), std::invalid_argument);
    const auto complaintAbout = [](const std::vector<double>& weights) -> std::string {
        try
        {
            Popularity(3, { .weights = weights });
        }
        catch (const std::invalid_argument& error)
        {
            return error.what();
        }
        return "";
    };
    EXPECT_NE(complaintAbout({ 50, 50 }).find("2 were given for 3 flows"), std::string::npos);
    EXPECT_NE(complaintAbout({ 50, 0, 50 }).find("flow 1"), std::string::npos);
    Popularity popularity(2, { .weights = { 3, 1 } });
    for (const double bad : { 0.0, -1.0, std::nan(""), std::numeric_limits<double>::infinity() })
    {
        EXPECT_THROW(popularity.setWeights(std::vector{ 1.0, bad }), std::invalid_argument);
    }
    EXPECT_NEAR(popularity.shareOf(1), 0.75, 1e-12); // as it was
    std::vector<double> weights(65'537);
    for (std::size_t key = 0; key < weights.size(); ++key)
    {
        weights[key] = static_cast<double>(key + 1);
    }
    EXPECT_THROW(Popularity(weights.size(), { .weights = weights }), std::invalid_argument);
    weights[0] = 2.0;
    EXPECT_EQ(Popularity(weights.size(), { .weights = weights }).bucketCount(), 65'536u);
}

} // namespace
} // namespace org::limitless::quotepress
