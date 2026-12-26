// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// Compares classes of flows with one scheduler for all, for a market with stocks, futures, options and warrants on the
// same output:
//
// - 1,000 stocks, with 30,000 changes and 1,000 trades a second. Half of the changes are where the trades are and half
//   are spread evenly. How many trades one has falls as 1 / rank.
// - 20 futures, with 5,000 changes and 500 trades a second, both falling as 1 / rank.
// - 10,000 options on 100 underlyings. When it is busy, 25,000 change in a second, and when it is calm a fifth of that.
// - 60,000 warrants on 200 underlyings, of which 300,000 change in a second when it is busy, and 60,000 when it is
// calm.
//
// Of stocks and futures every change is sent, and of options and warrants only the latest. How many of those are on an
// underlying and how often it ticks fall as 1 / rank. A tick changes many of them at once: each has a chance of its own
// for that, low for most. They have 25 trades a second together, a fifth of them in options. It is busy every other
// three seconds. All of this is made up.
//
// All messages are of the same size. Latency is from a change, or the oldest that was not sent, until it is sent. It is
// in milliseconds, and of when it is busy. "After a trade" is for options and warrants with a change that waits when
// they trade: from the trade until it is sent.

#include <algorithm>
#include <array>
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

constexpr Key STOCKS = 1'000;
constexpr Key FUTURES = 20;
constexpr Key OPTIONS = 10'000;
constexpr Key WARRANTS = 60'000;
constexpr Key TRADED = STOCKS + FUTURES; // the first flows
constexpr Key FIRST_WARRANT = TRADED + OPTIONS;
constexpr Key ALL = FIRST_WARRANT + WARRANTS;

constexpr double STOCK_CHANGES = 30'000.0; // all of these are for a second
constexpr double FUTURE_CHANGES = 5'000.0;
constexpr double STOCK_TRADES = 1'000.0;
constexpr double FUTURE_TRADES = 500.0;
constexpr double QUOTED_TRADES = 25.0;
constexpr double PHASE = 3.0;
constexpr double WARM_UP = 1.0; // of each phase
constexpr double DURATION = 12.0;

/** What was found when it was busy, of all seeds. */
struct Latencies
{
    std::vector<double> stocks{};
    std::vector<double> futures{};
    std::vector<double> options{};
    std::vector<double> warrants{};
    std::vector<double> afterTrade{};
};

/** Options or warrants, which follow their underlyings. */
struct Quoted
{
    std::vector<Key> first;      // of each underlying, and the end of the last
    std::vector<double> chances; // of each, from the first on, that a tick changes its price
    std::vector<double> ticks{}; // of each underlying a second
    double calm;                 // how much slower it is when it is calm

    Quoted(Random& random, const Key start, const Key count, const Key underlyings, const double busyRate) :
      first{ start },
      chances(count),
      calm(0.2)
    {
        double sum = 0.0;
        for (Key rank = 1; rank <= underlyings; ++rank)
        {
            sum += 1.0 / rank;
        }
        double before = 0.0;
        for (Key rank = 1; rank <= underlyings; ++rank)
        {
            before += 1.0 / rank / sum;
            first.push_back(start + (rank == underlyings ? count : static_cast<Key>(before * count)));
        }
        for (double& chance : chances)
        {
            const double uniform = random.uniform();
            chance = uniform * uniform;
        }
        double changes = 0.0;
        for (Key underlying = 0; underlying < underlyings; ++underlying)
        {
            changes += std::accumulate(chances.begin() + (first[underlying] - start),
                                       chances.begin() + (first[underlying + 1] - start), 0.0) /
                       (underlying + 1.0);
        }
        for (Key underlying = 0; underlying < underlyings; ++underlying)
        {
            ticks.push_back(busyRate / (underlying + 1.0) / changes);
        }
    }
};

std::vector<double> byRank(const Key count, const double sum)
{
    std::vector<double> values(count);
    for (Key key = 0; key < count; ++key)
    {
        values[key] = 1.0 / (key + 1.0);
    }
    const double all = std::accumulate(values.begin(), values.end(), 0.0);
    for (double& value : values)
    {
        value *= sum / all;
    }
    return values;
}

template<typename AnyScheduler>
void simulate(Latencies& latencies, const std::uint64_t seed, const double sendRate, AnyScheduler scheduler)
{
    Random random(seed);
    const std::vector<double> stockTrades = byRank(STOCKS, STOCK_TRADES);
    const std::vector<double> futureTrades = byRank(FUTURES, FUTURE_TRADES);
    std::vector<double> trades = stockTrades;
    trades.insert(trades.end(), futureTrades.begin(), futureTrades.end());
    const Keys stocks(stockTrades);
    const Keys futures(futureTrades);
    const Keys traded(trades);
    for (Key key = 0; key < TRADED; ++key)
    {
        scheduler.count(key, trades[key] / (STOCK_TRADES + FUTURE_TRADES) * 5.0 * ALL); // as from another day
    }
    scheduler.rebalance();

    const std::array quoted{ Quoted(random, TRADED, OPTIONS, 100, 25'000.0),
                             Quoted(random, FIRST_WARRANT, WARRANTS, 200, 300'000.0) };
    std::vector<std::deque<double>> changes(TRADED); // when they came
    std::vector<double> since(ALL, NEVER);           // the oldest change of an option or a warrant that was not sent
    std::vector<double> tradedAt(ALL, NEVER);        // while a change of it was waiting

    const auto isBusy = [](const double time) { return static_cast<int>(time / PHASE) % 2 == 1; };
    const auto isMeasured = [&](const double time) {
        return isBusy(time) && time - PHASE * static_cast<int>(time / PHASE) >= WARM_UP;
    };
    struct Tick
    {
        double time;
        std::size_t of; // options or warrants
        Key underlying;

        bool operator>(const Tick& other) const noexcept
        {
            return time > other.time;
        }
    };
    std::priority_queue<Tick, std::vector<Tick>, std::greater<>> ticks;
    const auto addTick = [&](const std::size_t of, const Key underlying, const double time) {
        const double rate = quoted[of].ticks[underlying] * (isBusy(time) ? 1.0 : quoted[of].calm);
        ticks.push({ time + random.interval(rate), of, underlying });
    };
    for (std::size_t of = 0; of < quoted.size(); ++of)
    {
        for (Key underlying = 0; underlying < quoted[of].ticks.size(); ++underlying)
        {
            addTick(of, underlying, 0.0);
        }
    }
    const auto change = [&](const Key key, const double time) {
        changes[key].push_back(time);
        scheduler.schedule(key);
    };
    const auto anyOf = [&](const Key count) { return static_cast<Key>(random.uniform() * static_cast<double>(count)); };
    double nextStock = random.interval(STOCK_CHANGES);
    double nextFuture = random.interval(FUTURE_CHANGES);
    double nextTrade = random.interval(STOCK_TRADES + FUTURE_TRADES);
    double nextQuotedTrade = random.interval(QUOTED_TRADES);
    double now = 0.0;
    while (now < DURATION)
    {
        while (true)
        {
            const double event = std::min({ nextStock, nextFuture, nextTrade, nextQuotedTrade, ticks.top().time });
            if (event > now)
            {
                if (scheduler.waiting() != 0)
                {
                    break;
                }
                now = event;
            }
            if (event == nextStock)
            {
                change(random.uniform() < 0.5 ? stocks.draw(random) : anyOf(STOCKS), event);
                nextStock = event + random.interval(STOCK_CHANGES);
            }
            else if (event == nextFuture)
            {
                change(STOCKS + futures.draw(random), event);
                nextFuture = event + random.interval(FUTURE_CHANGES);
            }
            else if (event == nextTrade)
            {
                scheduler.count(traded.draw(random));
                nextTrade = event + random.interval(STOCK_TRADES + FUTURE_TRADES);
            }
            else if (event == nextQuotedTrade)
            {
                const Key key = random.uniform() < 0.2 ? TRADED + anyOf(OPTIONS) : FIRST_WARRANT + anyOf(WARRANTS);
                scheduler.count(key);
                if (since[key] != NEVER)
                {
                    tradedAt[key] = std::min(tradedAt[key], event);
                }
                nextQuotedTrade = event + random.interval(QUOTED_TRADES);
            }
            else
            {
                const auto [time, of, underlying] = ticks.top();
                ticks.pop();
                const Quoted& those = quoted[of];
                for (Key key = those.first[underlying]; key < those.first[underlying + 1]; ++key)
                {
                    if (random.uniform() < those.chances[key - those.first.front()])
                    {
                        since[key] = std::min(since[key], time);
                        scheduler.schedule(key);
                    }
                }
                addTick(of, underlying, time);
            }
        }
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        const Key key = *scheduler.front();
        scheduler.pop();
        now += 1.0 / sendRate;
        const auto found = [&](std::vector<double>& of, const double from) { of.push_back(1'000.0 * (now - from)); };
        if (key < TRADED)
        {
            if (isMeasured(now))
            {
                found(key < STOCKS ? latencies.stocks : latencies.futures, changes[key].front());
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
            found(key < FIRST_WARRANT ? latencies.options : latencies.warrants, since[key]);
        }
        if (tradedAt[key] != NEVER)
        {
            found(latencies.afterTrade, tradedAt[key]);
        }
        since[key] = NEVER;
        tradedAt[key] = NEVER;
    }
}

/** Runs it with each seed, and shows the percentiles of all that was found. */
template<typename Make>
void show(const char* const name, const Seeds& seeds, const double sendRate, Make&& make)
{
    Latencies latencies;
    for (std::uint64_t seed = seeds.first; seed <= seeds.last; ++seed)
    {
        simulate(latencies, seed, sendRate, make());
    }
    std::printf("%-32s", name);
    for (auto* const values :
         { &latencies.stocks, &latencies.futures, &latencies.options, &latencies.warrants, &latencies.afterTrade })
    {
        const auto found = percentilesOf(std::move(*values));
        std::printf(" %7.2f %7.2f %7.2f  ", found.p50, found.p99, found.p999);
    }
    std::printf("\n");
}

/** Stocks and futures are weighted, and the others take turns together. */
std::vector<FlowClass> two(const double share)
{
    return { { .flows = TRADED, .share = share },
             { .flows = OPTIONS + WARRANTS, .share = 100.0 - share, .isWeighted = false } };
}

/** Options have a class of their own. */
std::vector<FlowClass> three(const double ofTraded, const double ofOptions, const double ofWarrants)
{
    return { { .flows = TRADED, .share = ofTraded },
             { .flows = OPTIONS, .share = ofOptions, .isWeighted = false },
             { .flows = WARRANTS, .share = ofWarrants, .isWeighted = false } };
}

} // namespace

// The arguments are the seed or a range of them, such as 1-4, 1 without one, and which part to run, from 1 to 3; all
// without it.
int main(const int argumentCount, const char* const* const arguments)
{
    const Seeds seeds(argumentCount > 1 ? arguments[1] : "1");
    const int only = argumentCount > 2 ? std::stoi(arguments[2]) : 0;
    int number = 0;
    for (const double sendRate : { 50'000.0, 100'000.0, 200'000.0 })
    {
        if (only != 0 && ++number != only)
        {
            continue;
        }
        std::printf("\n%.0f messages a second, latency in milliseconds: p50, p99, p99.9\n", sendRate);
        std::printf("%-32s %23s   %23s   %23s   %23s   %23s\n", "", "stocks", "futures", "options", "warrants",
                    "after a trade");
        show("one, round robin", seeds, sendRate, [] { return FirstCome(ALL); });
        show("one, wheel", seeds, sendRate, [] { return WheelScheduler(ALL); });
        show("one, DRR", seeds, sendRate, [] { return DrrScheduler(ALL); });
        show("two classes, 80/20", seeds, sendRate, [] { return Scheduler(two(80.0)); });
        show("two, 80/20, wheel", seeds, sendRate, [] { return Scheduler<WheelScheduler>(two(80.0)); });
        show("two, 50/50", seeds, sendRate, [] { return Scheduler(two(50.0)); });
        show("two, 80/20, options weighted", seeds, sendRate, [] {
            return Scheduler({ { .flows = TRADED + OPTIONS, .share = 80.0 },
                               { .flows = WARRANTS, .share = 20.0, .isWeighted = false } });
        });
        show("three classes, 75/15/10", seeds, sendRate, [] { return Scheduler(three(75.0, 15.0, 10.0)); });
        show("three, 75/15/10, wheel", seeds, sendRate,
             [] { return Scheduler<WheelScheduler>(three(75.0, 15.0, 10.0)); });
        show("three, 75/20/5", seeds, sendRate, [] { return Scheduler(three(75.0, 20.0, 5.0)); });
    }
}
