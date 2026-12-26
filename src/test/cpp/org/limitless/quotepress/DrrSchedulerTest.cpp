#include "org/limitless/quotepress/DrrScheduler.hpp"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <list>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace org::limitless::quotepress {
namespace {

class WithRounds : public testing::TestWithParam<std::uint32_t>
{};

INSTANTIATE_TEST_SUITE_P(All, WithRounds, testing::Values(1, 16, 100),
                         [](const auto& info) { return std::to_string(info.param); });

// The bound that makes it fair. Within any stretch of time, two keys that always wait differ by less than twice what
// they can be ahead of each other, whatever their messages cost. A bias, however small, would pass it in the end.
TEST_P(WithRounds, NoKeyGetsAheadOfAnotherByMoreThanTheBound)
{
    constexpr Key KEYS = 40;
    constexpr double LARGEST = 1'100.0;
    std::mt19937 random(3);
    DrrScheduler scheduler(KEYS, {}, GetParam());
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.count(key, 1'000.0 / (key + 1.0));
    }
    scheduler.rebalance();
    ASSERT_EQ(scheduler.schedule(0), true);
    ASSERT_EQ(scheduler.front(), 0u);
    scheduler.pop(LARGEST); // from here on, the quantums stay the same
    std::vector<double> quantums;
    for (Key key = 0; key < KEYS; ++key)
    {
        quantums.push_back(scheduler.quantumOf(key));
        scheduler.schedule(key);
    }
    std::vector<double> sent(KEYS, 0.0); // in quantums
    std::vector<double> lowest(KEYS * KEYS, 0.0);
    std::vector<double> highest(KEYS * KEYS, 0.0);
    for (int i = 0; i < 300'000; ++i)
    {
        const Key key = *scheduler.front();
        const double cost = key % 3 == 0 ? LARGEST : key % 3 == 1 ? 90.0 : 1.0 + random() % 1'100;
        scheduler.pop(cost);
        scheduler.schedule(key);
        sent[key] += cost / quantums[key];
        for (Key other = 0; other < KEYS; ++other)
        {
            const double ahead = sent[key] - sent[other];
            auto& low = lowest[other * KEYS + key];
            auto& high = highest[key * KEYS + other];
            high = std::max(high, ahead);
            low = std::min(low, -ahead);
        }
    }
    for (Key one = 0; one < KEYS; ++one)
    {
        for (Key other = 0; other < KEYS; ++other)
        {
            const double range = highest[one * KEYS + other] - lowest[one * KEYS + other];
            ASSERT_LT(range, 2.0 + LARGEST / quantums[one] + LARGEST / quantums[other]) << one << " and " << other;
        }
    }
}

// What the others would have had is shared by weight between those that wait.
TEST(DrrScheduler, ABusyKeyThatIsNotPopularGetsNoMoreThanItsWeight)
{
    constexpr Key KEYS = 1'000;
    DrrScheduler scheduler(KEYS);
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.count(key, key < 10 ? 200.0 : 1.0);
    }
    scheduler.rebalance();
    for (Key key = 0; key <= 10; ++key)
    {
        scheduler.schedule(key);
    }
    std::vector<double> sent(11, 0.0);
    for (int i = 0; i < 500'000; ++i)
    {
        const Key key = *scheduler.front();
        scheduler.pop();
        scheduler.schedule(key);
        sent[key] += 1.0;
    }
    const double weights = scheduler.quantumOf(0) / scheduler.quantumOf(10);
    EXPECT_GT(weights, 50.0);
    EXPECT_NEAR(sent[0] / sent[10], weights, 0.03 * weights);
}

// Without the debt, large messages would get seven times as much. It is not exact: a key misses the rounds that pass
// while it has nothing waiting, and one with small messages is in that state more often.
TEST(DrrScheduler, AKeyWithOneMessageAtATimeStillPaysForMostOfItsSize)
{
    constexpr Key KEYS = 10;
    DrrScheduler scheduler(KEYS, { .buckets = 1 });
    std::vector<double> sent(KEYS, 0.0);
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.schedule(key);
    }
    for (int i = 0; i < 100'000; ++i)
    {
        const Key key = *scheduler.front();
        const double cost = key % 2 == 0 ? 700.0 : 100.0;
        scheduler.pop(cost);
        sent[key] += cost;
        ASSERT_TRUE(scheduler.front()); // another's turn, before the next message comes
        scheduler.schedule(key);
    }
    for (Key key = 1; key < KEYS; ++key)
    {
        EXPECT_NEAR(sent[key] / sent[0], 1.0, 0.2) << "key " << key;
    }
}

TEST(DrrScheduler, SendingAloneCostsNothingLater)
{
    DrrScheduler scheduler(2, { .buckets = 1 });
    for (int i = 0; i < 1'000; ++i)
    {
        scheduler.schedule(1);
        ASSERT_EQ(scheduler.front(), 1u);
        scheduler.pop(1'000.0);
        ASSERT_FALSE(scheduler.front());
    }
    std::vector<int> sends(2, 0);
    scheduler.schedule(0);
    scheduler.schedule(1);
    for (int i = 0; i < 100; ++i)
    {
        const Key key = *scheduler.front();
        scheduler.pop(1'000.0);
        scheduler.schedule(key);
        ++sends[key];
    }
    EXPECT_NEAR(sends[1], 50, 1);
}

TEST(DrrScheduler, APopularKeyIsGivenMoreFromItsNextTurnOn)
{
    DrrScheduler scheduler(100, { .limits = { 10 } }, 1);
    for (Key key = 0; key < 100; ++key)
    {
        scheduler.schedule(key);
    }
    const double before = scheduler.quantumOf(50);
    scheduler.count(50, 1'000.0);
    scheduler.rebalance();
    EXPECT_GT(scheduler.quantumOf(50), 10.0 * before);
    int inARow = 0;
    for (int i = 0; i < 60; ++i)
    {
        const Key key = *scheduler.front();
        scheduler.pop();
        scheduler.schedule(key);
        inARow += key == 50 ? 1 : 0;
    }
    EXPECT_GE(inARow, 10); // it kept its place, behind the 50 before it
}

// Against a set, with rebalances, idle spells, keys that leave and other calls in between front() and pop().
TEST_P(WithRounds, SendsEveryKeyThatWaitsOnce)
{
    constexpr Key KEYS = 50;
    std::mt19937 random(9);
    DrrScheduler scheduler(KEYS, { .historyPerKey = 3 }, GetParam());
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
        ASSERT_EQ(scheduler.front(), front);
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

// Those that are unscheduled leave holes in the line, which are closed when it is full. With equal weights and a
// message for each turn, the flows are sent in the order that they were scheduled. Only one that was the last to send,
// and is first again already, has had its turn and goes behind the others.
TEST(DrrScheduler, KeepsTheOrderHoweverManyAreUnscheduled)
{
    for (const Key keys : { 1u, 2u, 3u, 7u, 8u, 100u })
    {
        std::mt19937 random(keys);
        DrrScheduler scheduler(keys, {}, 1);
        std::list<Key> expected;
        std::optional<Key> last; // to send
        for (int i = 0; i < 50'000; ++i)
        {
            const Key key = random() % keys;
            const auto what = random() % 20;
            if (what < 10)
            {
                const bool isNew = std::ranges::find(expected, key) == expected.end();
                ASSERT_EQ(scheduler.schedule(key), isNew);
                if (isNew)
                {
                    expected.push_back(key);
                }
            }
            else if (what < 19)
            {
                const bool waited = std::erase(expected, key) == 1;
                ASSERT_EQ(scheduler.unschedule(key), waited);
                if (waited && key == last)
                {
                    last.reset();
                }
            }
            else if (!expected.empty())
            {
                if (expected.front() == last)
                {
                    expected.splice(expected.end(), expected, expected.begin());
                }
                last = expected.front();
                ASSERT_EQ(scheduler.front(), last);
                scheduler.pop();
                expected.pop_front();
            }
            ASSERT_EQ(scheduler.waiting(), expected.size());
        }
    }
}

// The first flow is never sent, so that the holes are behind it, and cannot be skipped.
TEST(DrrScheduler, ClosesTheHolesBehindAFlowThatStaysFirst)
{
    constexpr Key KEYS = 5;
    DrrScheduler scheduler(KEYS, {}, 1);
    scheduler.schedule(0);
    scheduler.schedule(1);
    for (int i = 0; i < 1'000; ++i)
    {
        const Key key = 2 + static_cast<Key>(i) % 3;
        ASSERT_TRUE(scheduler.schedule(key));
        ASSERT_TRUE(scheduler.unschedule(key));
    }
    scheduler.schedule(4);
    for (const Key key : { 0u, 1u, 4u })
    {
        ASSERT_EQ(scheduler.front(), key);
        scheduler.pop();
    }
    EXPECT_EQ(scheduler.front(), std::nullopt);
}

// A flow whose turn goes on is put first, also when the line is full of holes.
TEST(DrrScheduler, ATurnGoesOnWhenTheLineIsFull)
{
    constexpr Key KEYS = 4;
    for (int holes = 0; holes < 20; ++holes)
    {
        DrrScheduler scheduler(KEYS, {}, 1);
        scheduler.schedule(0);
        ASSERT_EQ(scheduler.front(), 0u);
        scheduler.pop(4.0); // so that a quantum pays for four messages of 1
        scheduler.schedule(1);
        scheduler.schedule(2);
        ASSERT_EQ(scheduler.front(), 1u);
        scheduler.pop(1.0);
        for (int i = 0; i < holes; ++i)
        {
            scheduler.schedule(3);
            scheduler.unschedule(3);
        }
        scheduler.schedule(0); // at the end, where it must not be overwritten
        scheduler.schedule(1);
        ASSERT_EQ(scheduler.front(), 1u) << holes;
        scheduler.pop(4.0);
        ASSERT_EQ(scheduler.front(), 2u) << holes;
        scheduler.pop(4.0);
        ASSERT_EQ(scheduler.front(), 0u) << holes;
        scheduler.pop(4.0);
        ASSERT_EQ(scheduler.front(), std::nullopt) << holes;
    }
}

TEST(DrrScheduler, RejectsBadSettings)
{
    EXPECT_THROW(DrrScheduler(0), std::invalid_argument);
    EXPECT_THROW(DrrScheduler(1, {}, 0), std::invalid_argument);
}

} // namespace
} // namespace org::limitless::quotepress
