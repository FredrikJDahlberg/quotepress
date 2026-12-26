// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// Compares WheelScheduler and DrrScheduler for order books. A book has ten price levels and keeps track of those that
// have changed since it was last sent; a message has all of them. So the longer a book waits, the larger its message,
// but the fewer bytes each change takes.
//
// Time is counted in what an average update takes if it is sent by itself: 1 is 80 bytes. The load is that of all
// updates if none were merged. For latency, see Simulation.cpp. "Bytes" is what was sent, for each level that had
// changed.

#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <numeric>
#include <string>
#include <vector>

#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/Market.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace {

using namespace org::limitless::quotepress;

constexpr double HEADER = 0.5; // 40 bytes
constexpr double LEVEL = 0.25; // 20 bytes
constexpr double TRADE_RATE = 0.1;
constexpr double DURATION = 200'000.0;
constexpr double WARM_UP = 40'000.0;

struct Book
{
    std::uint32_t changed = 0; // a bit for each level
    double since = NEVER;      // the oldest change that was not sent
};

struct Outcome
{
    Percentiles popular; // latency at the trades of the dominant books
    Percentiles all;     // at all trades
    double longestWait = 0.0;
    double bytesPerLevel = 0.0;
};

template<typename AnyScheduler>
Outcome simulate(const Market& market, const double load, const double burstEvery, const std::uint64_t seed,
                 const bool isChargedBySize, AnyScheduler scheduler)
{
    Random random(seed);
    std::vector<double> updates(KEYS);
    for (std::size_t key = 0; key < KEYS; ++key)
    {
        updates[key] = 0.5 * market.trades[key] + 0.5 / static_cast<double>(KEYS);
    }
    const Keys updateKeys(updates);
    const Keys tradeKeys(market.trades);
    std::vector<Book> books(KEYS);
    double nextUpdate = random.interval(load);
    double nextTrade = random.interval(TRADE_RATE);
    double nextBurst = burstEvery > 0.0 ? burstEvery : NEVER;
    Key onItsWay = 0;
    double onItsWaySince = NEVER;
    std::vector<double> latencies;
    std::vector<double> latenciesPopular;
    Outcome outcome;
    double sent = 0.0;
    double levels = 0.0;

    const auto change = [&](const Key key, const double now) {
        auto& book = books[key];
        const int count = 1 + static_cast<int>(random.uniform() * 3.0); // one to three levels, more often the best ones
        for (int i = 0; i < count; ++i)
        {
            const double deep = random.uniform();
            book.changed |= 1u << static_cast<int>(deep * deep * 10.0);
        }
        book.since = std::min(book.since, now);
        scheduler.schedule(key);
    };

    double now = 0.0;
    while (now < DURATION)
    {
        while (true)
        {
            const double event = std::min({ nextUpdate, nextTrade, nextBurst });
            if (event > now)
            {
                if (scheduler.waiting() != 0)
                {
                    break;
                }
                onItsWaySince = NEVER;
                now = event;
            }
            if (event == nextTrade)
            {
                const Key key = tradeKeys.draw(random);
                scheduler.count(key);
                if (event >= WARM_UP)
                {
                    const double since = std::min(books[key].since, key == onItsWay ? onItsWaySince : NEVER);
                    latencies.push_back(since == NEVER ? 0.0 : event - since);
                    if (key < market.popular)
                    {
                        latenciesPopular.push_back(latencies.back());
                    }
                }
                nextTrade = event + random.interval(TRADE_RATE);
            }
            else if (event == nextUpdate)
            {
                change(updateKeys.draw(random), event);
                nextUpdate = event + random.interval(load);
            }
            else
            {
                for (Key key = 0; key < KEYS; ++key)
                {
                    change(key, event);
                }
                nextBurst += burstEvery;
            }
        }
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        const Key key = *scheduler.front();
        auto& book = books[key];
        const double size = HEADER + LEVEL * std::popcount(book.changed);
        if (now >= WARM_UP)
        {
            outcome.longestWait = std::max(outcome.longestWait, now - book.since);
            sent += size;
            levels += std::popcount(book.changed);
        }
        onItsWay = key;
        onItsWaySince = book.since;
        book = {};
        scheduler.pop(isChargedBySize ? size : 1.0);
        now += size;
    }
    outcome.popular = percentilesOf(std::move(latenciesPopular));
    outcome.all = percentilesOf(std::move(latencies));
    outcome.bytesPerLevel = 80.0 * sent / levels;
    return outcome;
}

} // namespace

// The argument is the seed; 1 without one.
int main(const int argumentCount, const char* const* const arguments)
{
    const std::uint64_t seed = argumentCount > 1 ? std::stoull(arguments[1]) : 1;
    const std::vector<Market> markets{ concentrated("One key has 90 % of the trades", 1, 0.9),
                                       concentrated("Ten keys have 85 %", 10, 0.85),
                                       { "All keys trade alike", std::vector(KEYS, 1.0 / KEYS) } };
    const Settings limits{ .limits = { 10, 100 } };
    const Settings byRoot{ .limits = { 10, 100 }, .exponent = 0.5 };
    for (const auto& market : markets)
    {
        std::printf("\n%s\n%-8s %-20s %26s %26s\n", market.name.c_str(), "", "", "latency, popular books",
                    "latency, all books");
        std::printf("%-8s %-20s %8s %8s %8s %8s %8s %8s %13s %7s\n", "load", "", "p50", "p99", "p99.9", "p50", "p99",
                    "p99.9", "longest wait", "bytes");
        for (const double load : { 1.0, 2.0, 4.0, 0.5 })
        {
            const double burstEvery = load < 1.0 ? 10'000.0 : 0.0;
            const auto show = [&](const char* const name, const bool isChargedBySize, auto scheduler) {
                const auto outcome = simulate(market, load, burstEvery, seed, isChargedBySize, std::move(scheduler));
                char text[16];
                std::snprintf(text, sizeof text, "%.1f", load);
                std::printf("%-8s %-20s %8.1f %8.1f %8.1f %8.1f %8.1f %8.1f %13.0f %7.1f\n",
                            load < 1.0 ? "bursts" : text, name, outcome.popular.p50, outcome.popular.p99,
                            outcome.popular.p999, outcome.all.p50, outcome.all.p99, outcome.all.p999,
                            outcome.longestWait, outcome.bytesPerLevel);
            };
            show("plain conflation", false, FirstCome(KEYS));
            show("DRR, by update", false, DrrScheduler(KEYS, limits));
            show("DRR, by size", true, DrrScheduler(KEYS, limits));
            show("root, by update", false, WheelScheduler(KEYS, byRoot));
            show("root, by size", true, WheelScheduler(KEYS, byRoot));
            show("wheel, by update", false, WheelScheduler(KEYS, limits));
            show("wheel, by size", true, WheelScheduler(KEYS, limits));
            show("DRR, 20, by size", true, DrrScheduler(KEYS));
            show("wheel, 20, by size", true, WheelScheduler(KEYS));
        }
    }
}
