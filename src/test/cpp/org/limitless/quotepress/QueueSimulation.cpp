// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// Compares the schedulers when every message is kept and sent, so that keys have queues.
//
// Messages are of 157 or 1,100 bytes. Time is counted in what an average message takes, and so is latency, from
// when a message comes until it has been sent.
//
// 1. Shares: ten popular keys and some of the others always have messages waiting. How far the bytes of a key are from
//    what its weight gives it among those that wait, and the longest that a popular key had to wait for its next turn.
// 2. Isolation: the popular keys send 80 % of their share, while some of the others always have more to send.
// 3. A market: trades count, and which keys they are for changes. Half of the messages follow the trades. A burst is a
//    message for every key, each 10,000.

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <functional>
#include <numeric>
#include <queue>
#include <string>
#include <utility>
#include <vector>

#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/Market.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace {

using namespace org::limitless::quotepress;

constexpr Key POPULAR = 10;
constexpr double SMALL = 157.0;
constexpr double LARGE = 1'100.0;
constexpr double AVERAGE = (SMALL + LARGE) / 2.0;

struct Queued
{
    double since;
    double size;
};

struct Latencies // in average messages
{
    Percentiles percentiles;
    double longest = 0.0;
};

Latencies latenciesOf(std::vector<double> values)
{
    for (double& value : values)
    {
        value /= AVERAGE;
    }
    const double longest = values.empty() ? 0.0 : *std::ranges::max_element(values);
    return { percentilesOf(std::move(values)), longest };
}

double sizeFrom(Random& random)
{
    return random.uniform() < 0.5 ? SMALL : LARGE;
}

/** For a scheduler that has to know what the next message of a key costs. */
template<typename AnyScheduler>
void announce(AnyScheduler& scheduler, const Key key, const std::deque<Queued>& queue)
{
    if constexpr (requires { scheduler.announce(key, 0.0); })
    {
        scheduler.announce(key, queue.empty() ? 0.0 : queue.front().size);
    }
}

/** Sends the first message of the key whose turn it is, and gives its key and when it came. */
template<typename AnyScheduler>
std::pair<Key, Queued> sendNext(AnyScheduler& scheduler, std::vector<std::deque<Queued>>& queues)
{
    const Key key = *scheduler.front();
    const Queued message = queues[key].front();
    queues[key].pop_front();
    announce(scheduler, key, queues[key]);
    scheduler.pop(message.size);
    if (!queues[key].empty())
    {
        scheduler.schedule(key);
    }
    return { key, message };
}

template<typename AnyScheduler>
void countUnevenly(AnyScheduler& scheduler)
{
    for (Key key = 0; key < KEYS; ++key)
    {
        scheduler.count(key, key < POPULAR ? 200.0 : 1.0);
    }
    scheduler.rebalance();
}

/** Of each key that waits, by its weight. */
std::vector<double> idealShares(const Popularity& popularity, const Key waiting)
{
    std::vector<double> shares;
    for (Key key = 0; key < waiting; ++key)
    {
        const std::uint32_t bucket = popularity.bucketOf(key);
        shares.push_back(popularity.shareOf(bucket) / static_cast<double>(popularity.keysIn(bucket)));
    }
    const double sum = std::accumulate(shares.begin(), shares.end(), 0.0);
    for (double& share : shares)
    {
        share /= sum;
    }
    return shares;
}

template<typename AnyScheduler>
void showShares(const char* const name, const std::uint64_t seed, const Key others, AnyScheduler scheduler)
{
    Random random(seed);
    countUnevenly(scheduler);
    const Key waiting = POPULAR + others;
    const auto ideal = idealShares(scheduler.popularity(), waiting);
    std::vector<std::deque<Queued>> queues(KEYS);
    for (Key key = 0; key < waiting; ++key)
    {
        queues[key].assign(2, { 0.0, key % 2 == 0 ? SMALL : LARGE });
        announce(scheduler, key, queues[key]);
        scheduler.schedule(key);
    }
    std::vector<double> bytes(waiting, 0.0);
    std::vector<double> last(waiting, 0.0);
    double now = 0.0;
    double longest = 0.0;
    for (int i = 0; i < 4'000'000; ++i)
    {
        const auto [key, message] = sendNext(scheduler, queues);
        queues[key].push_back(message);
        now += message.size;
        bytes[key] += message.size;
        longest = key < POPULAR ? std::max(longest, now - last[key]) : longest;
        last[key] = now;
    }
    double furthest = 1.0;
    for (Key key = 0; key < waiting; ++key)
    {
        const double ratio = bytes[key] / now / ideal[key];
        furthest = std::abs(std::log(ratio)) > std::abs(std::log(furthest)) ? ratio : furthest;
    }
    std::printf("%-18s %12.3f x %14.0f\n", name, furthest, longest / AVERAGE);
}

template<typename AnyScheduler>
void showIsolation(const char* const name, const std::uint64_t seed, const Key others, AnyScheduler scheduler)
{
    Random random(seed);
    countUnevenly(scheduler);
    const auto ideal = idealShares(scheduler.popularity(), POPULAR + others);
    std::vector<std::deque<Queued>> queues(KEYS);
    using Arrival = std::pair<double, Key>;
    std::priority_queue<Arrival, std::vector<Arrival>, std::greater<>> arrivals;
    for (Key key = 0; key < POPULAR + others; ++key)
    {
        if (key < POPULAR)
        {
            arrivals.emplace(random.interval(0.8 * ideal[key] / AVERAGE), key);
            continue;
        }
        queues[key].assign(2, { 0.0, sizeFrom(random) });
        announce(scheduler, key, queues[key]);
        scheduler.schedule(key);
    }
    std::vector<double> latencies;
    double now = 0.0;
    for (int i = 0; i < 1'000'000; ++i)
    {
        while (arrivals.top().first <= now)
        {
            const auto [time, key] = arrivals.top();
            arrivals.pop();
            queues[key].push_back({ time, sizeFrom(random) });
            announce(scheduler, key, queues[key]);
            scheduler.schedule(key);
            arrivals.emplace(time + random.interval(0.8 * ideal[key] / AVERAGE), key);
        }
        const auto [key, message] = sendNext(scheduler, queues);
        now += message.size;
        if (key < POPULAR)
        {
            latencies.push_back(now - message.since);
        }
        else
        {
            queues[key].push_back({ now, sizeFrom(random) });
        }
    }
    const auto [found, longest] = latenciesOf(std::move(latencies));
    std::printf("%-18s %10.1f %10.1f %10.1f %10.0f\n", name, found.p50, found.p99, found.p999, longest);
}

template<typename AnyScheduler>
void showMarket(const char* const name, const std::uint64_t seed, const double load, const double burstEvery,
                AnyScheduler scheduler)
{
    constexpr double DURATION = 400'000.0;
    constexpr double CHANGE_EVERY = 50'000.0; // of which keys are popular
    Random random(seed);
    const Market market = concentrated("", POPULAR, 0.85);
    const Keys tradeKeys(market.trades);
    std::vector<std::deque<Queued>> queues(KEYS);
    std::vector<double> popular;
    std::vector<double> others;
    double now = 0.0;
    double nextMessage = random.interval(load);
    double nextTrade = random.interval(0.1);
    double nextBurst = burstEvery > 0.0 ? burstEvery : NEVER;
    const auto rankOf = [](const Key key, const double time) { // 0 to 9 are the popular ones
        const auto shift = static_cast<Key>(time / CHANGE_EVERY) * 101;
        return static_cast<Key>((key + KEYS - shift % KEYS) % KEYS);
    };
    const auto keyOf = [](const Key rank, const double time) {
        return static_cast<Key>((rank + static_cast<Key>(time / CHANGE_EVERY) * 101) % KEYS);
    };
    const auto add = [&](const Key key, const double time) {
        queues[key].push_back({ time * AVERAGE, sizeFrom(random) });
        announce(scheduler, key, queues[key]);
        scheduler.schedule(key);
    };
    while (now < DURATION)
    {
        for (double event = std::min({ nextMessage, nextTrade, nextBurst }); event <= now || scheduler.waiting() == 0;
             event = std::min({ nextMessage, nextTrade, nextBurst }))
        {
            now = std::max(now, event);
            if (event == nextTrade)
            {
                scheduler.count(keyOf(tradeKeys.draw(random), event));
                nextTrade = event + random.interval(0.1);
            }
            else if (event == nextMessage)
            {
                const bool followsTrades = random.uniform() < 0.5;
                add(followsTrades ? keyOf(tradeKeys.draw(random), event)
                                  : static_cast<Key>(random.uniform() * static_cast<double>(KEYS)),
                    event);
                nextMessage = event + random.interval(load);
            }
            else
            {
                for (Key key = 0; key < KEYS; ++key)
                {
                    add(key, event);
                }
                nextBurst += burstEvery;
            }
        }
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        const auto [key, message] = sendNext(scheduler, queues);
        now += message.size / AVERAGE;
        const bool isPopular = rankOf(key, message.since / AVERAGE) < POPULAR;
        (isPopular ? popular : others).push_back(now * AVERAGE - message.since);
    }
    const auto [ofPopular, longestPopular] = latenciesOf(std::move(popular));
    const auto [ofOthers, longestOther] = latenciesOf(std::move(others));
    std::printf("%-18s %8.1f %8.1f %8.1f %8.0f   %8.1f %8.1f %8.1f %8.0f\n", name, ofPopular.p50, ofPopular.p99,
                ofPopular.p999, longestPopular, ofOthers.p50, ofOthers.p99, ofOthers.p999, longestOther);
}

template<typename Show>
void forEach(Show&& show)
{
    show("round robin", FirstCome(KEYS));
    show("wheel", WheelScheduler(KEYS));
    show("DRR, 1 round", DrrScheduler(KEYS, {}, 1));
    show("DRR, 4 rounds", DrrScheduler(KEYS, {}, 4));
    show("DRR, 16 rounds", DrrScheduler(KEYS, {}, 16));
    show("DRR, 64 rounds", DrrScheduler(KEYS, {}, 64));
    show("exact, 1 round", ExactDrrScheduler(KEYS, {}, 1));
    show("exact, 4 rounds", ExactDrrScheduler(KEYS, {}, 4));
    show("exact, 16 rounds", ExactDrrScheduler(KEYS, {}, 16));
    show("exact, 64 rounds", ExactDrrScheduler(KEYS, {}, 64));
}

} // namespace

// The arguments are the seed, 1 without one, and which part to run; all without one.
int main(const int argumentCount, const char* const* const arguments)
{
    const std::uint64_t seed = argumentCount > 1 ? std::stoull(arguments[1]) : 1;
    const int part = argumentCount > 2 ? std::stoi(arguments[2]) : 0;
    for (const Key others : { 1u, 100u, 1'990u })
    {
        if (part == 0 || part == 1)
        {
            std::printf("\nShares, %u others wait\n%-18s %14s %14s\n", others, "", "furthest", "longest wait");
            forEach(
                [&](const char* const name, auto scheduler) { showShares(name, seed, others, std::move(scheduler)); });
        }
        if (part == 0 || part == 2)
        {
            std::printf("\nIsolation, %u others wait, latency\n%-18s %10s %10s %10s %10s\n", others, "", "p50", "p99",
                        "p99.9", "longest");
            forEach([&](const char* const name, auto scheduler) {
                showIsolation(name, seed, others, std::move(scheduler));
            });
        }
    }
    if (part == 0 || part == 3)
    {
        for (const auto& [load, burstEvery] : { std::pair{ 0.7, 0.0 }, std::pair{ 0.95, 0.0 }, std::pair{ 0.7, 1e4 } })
        {
            std::printf("\nMarket, load %.2f%s, latency\n%-18s %35s   %35s\n", load,
                        burstEvery > 0.0 ? " and bursts" : "", "", "popular: p50, p99, p99.9, longest",
                        "others: p50, p99, p99.9, longest");
            forEach([&](const char* const name, auto scheduler) {
                showMarket(name, seed, load, burstEvery, std::move(scheduler));
            });
        }
    }
}
