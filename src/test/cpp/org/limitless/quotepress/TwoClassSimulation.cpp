// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// Compares two classes with one scheduler for all, for a market like that of Swedish warrants: 1,000 ordinary books, of
// which every change is kept and sent, and 60,000 books that 6 or 8 market makers quote, of which only the latest is.
//
// The warrants are on 200 underlyings. Both how many are on one and how often it ticks fall as 1 / rank, so the first
// has 10,000. When it ticks, all market makers requote its warrants at once, but only those whose rounded price
// changes: each has a chance of its own for that, low for most. The ticks are as many as it takes for each market maker
// to send 10,000 updates a second when the market is calm and 50,000 when it is busy. That changes every three seconds.
//
// The ordinary books have 30,000 changes a second, half of them where the trades are and half spread evenly. There are
// 1,000 trades a second in them, and 20 in the warrants.
//
// All messages are of the same size. Times are in milliseconds.

#include <algorithm>
#include <cstddef>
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
#include "org/limitless/quotepress/Scheduler.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace {

using namespace org::limitless::quotepress;

constexpr Key ORDINARY = 1'000;
constexpr Key WARRANTS = 60'000;
constexpr Key BOOKS = ORDINARY + WARRANTS;
constexpr Key UNDERLYINGS = 200;
constexpr double ORDINARY_RATE = 30'000.0;
constexpr double ORDINARY_TRADES = 1'000.0;
constexpr double WARRANT_TRADES = 20.0;
constexpr double PHASE = 3.0;
constexpr double WARM_UP = 1.0; // of each phase
constexpr double DURATION = 12.0;

/** The ordinary books are weighted, and the warrants take turns. */
std::vector<FlowClass> twoClasses(const double share)
{
    return { { .flows = ORDINARY, .share = share }, { .flows = WARRANTS, .share = 1.0 - share, .isWeighted = false } };
}

/** What was found, of all seeds. The first of each two is in a calm market and the second in a busy one. */
struct Found
{
    std::vector<std::vector<double>> ofOrdinary = std::vector<std::vector<double>>(2); // latencies in milliseconds
    std::vector<std::vector<double>> ofWarrants = std::vector<std::vector<double>>(2);
    std::vector<double> afterTrade{};
    std::vector<double> updates{ 0.0, 0.0 }; // of warrants
    std::vector<double> sent{ 0.0, 0.0 };
};

/** What the market makers quote. */
struct Warrants
{
    std::vector<Key> first{ ORDINARY }; // of each underlying, and the end of the last
    std::vector<double> chances;        // of each book that a tick changes its price
    std::vector<double> ticks{};        // of each underlying a second, for one update a second in all

    explicit Warrants(Random& random) : chances(BOOKS)
    {
        double sum = 0.0;
        for (Key underlying = 0; underlying < UNDERLYINGS; ++underlying)
        {
            sum += 1.0 / (underlying + 1.0);
        }
        double before = 0.0;
        for (Key underlying = 0; underlying < UNDERLYINGS; ++underlying)
        {
            before += 1.0 / (underlying + 1.0) / sum;
            first.push_back(underlying + 1 == UNDERLYINGS ? BOOKS : ORDINARY + static_cast<Key>(before * WARRANTS));
        }
        for (double& chance : chances)
        {
            const double uniform = random.uniform();
            chance = uniform * uniform;
        }
        double updates = 0.0;
        for (Key underlying = 0; underlying < UNDERLYINGS; ++underlying)
        {
            const double changed =
                std::accumulate(chances.begin() + first[underlying], chances.begin() + first[underlying + 1], 0.0);
            updates += changed / (underlying + 1.0);
        }
        for (Key underlying = 0; underlying < UNDERLYINGS; ++underlying)
        {
            ticks.push_back(1.0 / (underlying + 1.0) / updates);
        }
    }
};

template<typename AnyScheduler>
void simulate(Found& found, const std::uint64_t seed, const int marketMakers, const double sendRate,
              AnyScheduler scheduler)
{
    Random random(seed);
    std::vector<double> trades(ORDINARY);
    for (Key key = 0; key < ORDINARY; ++key)
    {
        trades[key] = 1.0 / (key + 1.0);
    }
    const Keys tradeKeys(trades);
    const double sum = std::accumulate(trades.begin(), trades.end(), 0.0);
    for (Key key = 0; key < ORDINARY; ++key)
    {
        scheduler.count(key, trades[key] / sum * 5.0 * BOOKS); // as from another day
    }
    scheduler.rebalance();

    std::vector<std::deque<double>> changes(ORDINARY); // when they came
    std::vector<double> since(BOOKS, NEVER);           // the oldest update of a warrant that was not sent
    std::vector<double> tradedAt(BOOKS, NEVER);        // while an update of it was waiting

    const Warrants warrants(random);
    const auto isBusy = [](const double time) { return static_cast<std::size_t>(time / PHASE) % 2; };
    const auto nextTickOf = [&](const Key underlying, const double time) {
        const double rate = marketMakers * (isBusy(time) != 0 ? 50'000.0 : 10'000.0);
        return time + random.interval(rate * warrants.ticks[underlying]);
    };
    using Tick = std::pair<double, Key>;
    std::priority_queue<Tick, std::vector<Tick>, std::greater<>> ticks;
    for (Key underlying = 0; underlying < UNDERLYINGS; ++underlying)
    {
        ticks.emplace(nextTickOf(underlying, 0.0), underlying);
    }
    const auto isMeasured = [](const double time) {
        return time - PHASE * static_cast<double>(static_cast<int>(time / PHASE)) >= WARM_UP;
    };
    double nextChange = random.interval(ORDINARY_RATE);
    double nextTrade = random.interval(ORDINARY_TRADES);
    double nextWarrantTrade = random.interval(WARRANT_TRADES);
    double now = 0.0;
    while (now < DURATION)
    {
        while (true)
        {
            const double event = std::min({ nextChange, nextTrade, nextWarrantTrade, ticks.top().first });
            if (event > now)
            {
                if (scheduler.waiting() != 0)
                {
                    break;
                }
                now = event;
            }
            if (event == nextChange)
            {
                const Key key =
                    random.uniform() < 0.5 ? tradeKeys.draw(random) : static_cast<Key>(random.uniform() * ORDINARY);
                changes[key].push_back(event);
                scheduler.schedule(key);
                nextChange = event + random.interval(ORDINARY_RATE);
            }
            else if (event == nextTrade)
            {
                scheduler.count(tradeKeys.draw(random));
                nextTrade = event + random.interval(ORDINARY_TRADES);
            }
            else if (event == nextWarrantTrade)
            {
                const Key key = ORDINARY + static_cast<Key>(random.uniform() * WARRANTS);
                scheduler.count(key);
                tradedAt[key] = since[key] != NEVER ? std::min(tradedAt[key], event) : NEVER;
                nextWarrantTrade = event + random.interval(WARRANT_TRADES);
            }
            else
            {
                const Key underlying = ticks.top().second;
                ticks.pop();
                for (Key key = warrants.first[underlying]; key < warrants.first[underlying + 1]; ++key)
                {
                    if (random.uniform() < warrants.chances[key])
                    {
                        since[key] = std::min(since[key], event);
                        scheduler.schedule(key);
                        found.updates[isBusy(event)] += isMeasured(event) ? 1.0 : 0.0;
                    }
                }
                ticks.emplace(nextTickOf(underlying, event), underlying);
            }
        }
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        const Key key = *scheduler.front();
        scheduler.pop();
        now += 1.0 / sendRate;
        if (key < ORDINARY)
        {
            if (isMeasured(now))
            {
                found.ofOrdinary[isBusy(now)].push_back(1'000.0 * (now - changes[key].front()));
            }
            changes[key].pop_front();
            if (!changes[key].empty())
            {
                scheduler.schedule(key);
            }
            continue;
        }
        if (isMeasured(now))
        {
            found.ofWarrants[isBusy(now)].push_back(1'000.0 * (now - since[key]));
            found.sent[isBusy(now)] += 1.0;
        }
        if (tradedAt[key] != NEVER)
        {
            found.afterTrade.push_back(1'000.0 * (now - tradedAt[key]));
        }
        since[key] = NEVER;
        tradedAt[key] = NEVER;
    }
}

/** Runs it with each seed, and shows the percentiles of all that was found. */
template<typename Make>
void show(const char* const name, const Seeds& seeds, const int marketMakers, const double sendRate, Make&& make)
{
    Found found;
    for (std::uint64_t seed = seeds.first; seed <= seeds.last; ++seed)
    {
        simulate(found, seed, marketMakers, sendRate, make());
    }
    double longest = 0.0;
    for (const auto& values : found.ofWarrants)
    {
        longest = values.empty() ? longest : std::max(longest, *std::ranges::max_element(values));
    }
    const auto replaced = [&](const std::size_t busy) {
        return 100.0 * std::max(0.0, 1.0 - found.sent[busy] / found.updates[busy]);
    };
    std::printf("%-20s", name);
    for (auto* const values : { &found.ofOrdinary[0], &found.ofOrdinary[1], &found.ofWarrants[1], &found.afterTrade })
    {
        const auto of = percentilesOf(std::move(*values));
        std::printf(" %8.2f %8.2f %8.2f  ", of.p50, of.p99, of.p999);
    }
    std::printf(" %8.0f   %5.0f %% %5.0f %%\n", longest, replaced(0), replaced(1));
}

} // namespace

// The arguments are the seed or a range of them, such as 1-4, 1 without one, how many market makers, 6 without it, and
// which part to run, from 1 to 3; all without it.
int main(const int argumentCount, const char* const* const arguments)
{
    const Seeds seeds(argumentCount > 1 ? arguments[1] : "1");
    const int marketMakers = argumentCount > 2 ? std::stoi(arguments[2]) : 6;
    const int only = argumentCount > 3 ? std::stoi(arguments[3]) : 0;
    int number = 0;
    for (const double sendRate : { 50'000.0, 100'000.0, 200'000.0 })
    {
        if (only != 0 && ++number != only)
        {
            continue;
        }
        std::printf("\n%d market makers, %.0f messages a second, latency in milliseconds: p50, p99, p99.9\n",
                    marketMakers, sendRate);
        std::printf("%-20s %26s   %26s   %26s   %26s   %8s   %15s\n", "", "ordinary, calm", "ordinary, busy",
                    "warrants, busy", "warrants, after a trade", "longest", "replaced");
        show("one, round robin", seeds, marketMakers, sendRate, [] { return FirstCome(BOOKS); });
        show("one, wheel", seeds, marketMakers, sendRate, [] { return WheelScheduler(BOOKS); });
        show("one, DRR", seeds, marketMakers, sendRate, [] { return DrrScheduler(BOOKS); });
        show("one, DRR, 64 rounds", seeds, marketMakers, sendRate, [] { return DrrScheduler(BOOKS, {}, 64); });
        show("two classes, 80 %", seeds, marketMakers, sendRate, [] { return Scheduler<>(twoClasses(0.8)); });
        show("two, 80 %, wheel", seeds, marketMakers, sendRate,
             [] { return Scheduler<WheelScheduler>(twoClasses(0.8)); });
        show("two classes, 95 %", seeds, marketMakers, sendRate, [] { return Scheduler<>(twoClasses(0.95)); });
        show("two classes, 50 %", seeds, marketMakers, sendRate, [] { return Scheduler<>(twoClasses(0.5)); });
    }
}
