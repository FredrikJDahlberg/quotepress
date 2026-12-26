// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// Compares what the weights of warrants can follow, when there are many price changes and very few trades.
//
// 10,000 warrants are on 100 underlyings. When an underlying moves, all 100 of its warrants change their price at once.
// How often one moves falls as 1 / rank. The most popular warrant has 100 trades a day. How many the others have falls
// as 1 / rank^0.7, and the less popular half has none: 7 % have one or more a day. Popular warrants are somewhat more
// often on underlyings that move much: the first five of those have a tenth of the trades. These are assumptions.
//
// A run is of a few seconds, in which hardly any warrant trades, so the counts are set before it and stay as they are.
// How many changes there are for each trade makes no difference then, other than through the load. The counts are of:
//
// - "trades": those of the warrant, drawn at random from what is usual for it, for an hour, half a day of 8.5 hours or
//   ten days. With "new", 40 % of the warrants that trade were not listed yet when the trades were counted,
// - "underlying": how much its underlying moves.
//
// Time is counted in messages sent, all of the same size. The load is price changes per send, and only the latest price
// of each warrant is kept.
//
// "Hold-back" is conflation with a fixed time, see HoldBack.hpp: the number after it is the period, in sends. If that
// is too short for the load, what was let through queues up, and the latencies grow for as long as the simulation runs.
//
// The latency of a warrant is for how long receivers have lacked a price of it that is waiting: 0 if none is. It is
// looked at at regular times, for warrants drawn as they trade, and for any of them alike.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/HoldBack.hpp"
#include "org/limitless/quotepress/Market.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace {

using namespace org::limitless::quotepress;

constexpr Key UNDERLYINGS = 100;
constexpr Key PER_UNDERLYING = 100;
constexpr Key WARRANTS = UNDERLYINGS * PER_UNDERLYING;
constexpr double MOST_TRADES = 100.0; // a day
constexpr double DURATION = 500'000.0;
constexpr double WARM_UP = 100'000.0;
constexpr double LOOK_EVERY = 100.0;
constexpr int LOOKS = 20;

/** The latencies that were found, of all seeds. */
struct Latencies
{
    std::vector<double> atTrades;
    std::vector<double> ofAll;
};

enum class Follow
{
    OWN_TRADES,
    UNDERLYING
};

struct Weights
{
    const char* name;
    Follow follow;
    double days = 0.0; // of own trades
    bool isPartlyNew = false;
};

struct Warrants
{
    std::vector<double> moves;  // of each underlying
    std::vector<double> trades; // of each warrant, usually in a day
    std::vector<bool> isNew;

    explicit Warrants(Random& random) : moves(UNDERLYINGS), trades(WARRANTS, 0.0), isNew(WARRANTS, false)
    {
        std::vector<double> interest(UNDERLYINGS);
        for (Key underlying = 0; underlying < UNDERLYINGS; ++underlying)
        {
            moves[underlying] = 1.0 / (underlying + 1.0);
            interest[underlying] = std::pow(underlying + 1.0, -0.3);
        }
        const Keys underlyings(interest);
        for (Key rank = 1; rank <= WARRANTS / 2;)
        {
            const Key warrant = underlyings.draw(random) * PER_UNDERLYING +
                                static_cast<Key>(random.uniform() * static_cast<double>(PER_UNDERLYING));
            if (trades[warrant] == 0.0)
            {
                trades[warrant] = MOST_TRADES * std::pow(rank, -0.7);
                isNew[warrant] = random.uniform() < 0.4;
                ++rank;
            }
        }
    }
};

double drawTrades(Random& random, const double expected)
{
    double trades = 0.0;
    for (double time = random.interval(1.0); time < expected; time += random.interval(1.0))
    {
        trades += 1.0;
    }
    return trades;
}

template<typename AnyScheduler>
void simulate(Latencies& latencies, const std::uint64_t seed, const double load, const Weights& weights,
              AnyScheduler scheduler)
{
    constexpr bool IS_HOLD_BACK = std::is_same_v<AnyScheduler, HoldBack>;
    Random random(seed);
    const Warrants warrants(random);
    const Keys underlyings(warrants.moves);
    const Keys trades(warrants.trades);
    if constexpr (!IS_HOLD_BACK)
    {
        Random ofTrades(seed + 1'000'000); // of its own, so that all see the same price changes
        for (Key warrant = 0; warrant < WARRANTS; ++warrant)
        {
            double count = 0.0;
            if (weights.follow == Follow::OWN_TRADES)
            {
                count = drawTrades(ofTrades, warrants.trades[warrant] * weights.days);
                count = weights.isPartlyNew && warrants.isNew[warrant] ? 0.0 : count;
            }
            else if (weights.follow == Follow::UNDERLYING)
            {
                count = 10'000.0 * warrants.moves[warrant / PER_UNDERLYING];
            }
            if (count > 0.0)
            {
                scheduler.count(warrant, count);
            }
        }
        scheduler.rebalance();
    }

    std::vector<std::deque<double>> waiting(WARRANTS); // since when; more than one only with HoldBack
    double nextMove = random.interval(load / PER_UNDERLYING);
    double nextLook = WARM_UP;
    double now = 0.0;
    while (now < DURATION)
    {
        while (true)
        {
            double nextEnd = NEVER;
            if constexpr (IS_HOLD_BACK)
            {
                nextEnd = scheduler.nextEnd();
            }
            const double event = std::min({ nextMove, nextLook, nextEnd });
            if (event > now)
            {
                if (scheduler.waiting() != 0)
                {
                    break;
                }
                now = event;
            }
            if (event == nextEnd)
            {
                if constexpr (IS_HOLD_BACK)
                {
                    scheduler.endPeriod();
                }
            }
            else if (event == nextMove)
            {
                const Key first = underlyings.draw(random) * PER_UNDERLYING;
                for (Key warrant = first; warrant < first + PER_UNDERLYING; ++warrant)
                {
                    if constexpr (IS_HOLD_BACK)
                    {
                        if (scheduler.update(warrant, event))
                        {
                            waiting[warrant].push_back(event);
                        }
                    }
                    else
                    {
                        if (waiting[warrant].empty())
                        {
                            waiting[warrant].push_back(event);
                        }
                        scheduler.schedule(warrant);
                    }
                }
                nextMove = event + random.interval(load / PER_UNDERLYING);
            }
            else
            {
                const auto look = [&](std::vector<double>& at, const Key warrant) {
                    at.push_back(waiting[warrant].empty() ? 0.0 : event - waiting[warrant].front());
                };
                for (int i = 0; i < LOOKS; ++i)
                {
                    look(latencies.atTrades, trades.draw(random));
                    look(latencies.ofAll, static_cast<Key>(random.uniform() * static_cast<double>(WARRANTS)));
                }
                nextLook += LOOK_EVERY;
            }
        }
        const Key warrant = *scheduler.front();
        waiting[warrant].pop_front();
        scheduler.pop();
        now += 1.0;
    }
}

/** Runs it with each seed, and shows the percentiles of all that was found. */
template<typename Make>
void show(const char* const name, const Seeds& seeds, const double load, const Weights& weights, Make&& make)
{
    Latencies latencies;
    for (std::uint64_t seed = seeds.first; seed <= seeds.last; ++seed)
    {
        simulate(latencies, seed, load, weights, make());
    }
    std::printf("%-12s %-22s", name, weights.name);
    for (auto* const values : { &latencies.atTrades, &latencies.ofAll })
    {
        const auto found = percentilesOf(std::move(*values));
        std::printf(" %8.1f %8.1f %8.1f %8.1f  ", found.p50, found.p90, found.p99, found.p999);
    }
    std::printf("\n");
}

} // namespace

// The arguments are the seed or a range of them, such as 1-8, 1 without one, and which part to run, from 1 to 3; all
// without one.
int main(const int argumentCount, const char* const* const arguments)
{
    const Seeds seeds(argumentCount > 1 ? arguments[1] : "1");
    const int only = argumentCount > 2 ? std::stoi(arguments[2]) : 0;
    int number = 0;
    for (const double load : { 0.9, 2.0, 4.0 })
    {
        if (only != 0 && ++number != only)
        {
            continue;
        }
        std::printf("\nLoad %.1f\n%-35s %35s   %35s\n", load, "latency: p50, p90, p99, p99.9", "at trades",
                    "all warrants");
        const Weights none{ "", Follow::UNDERLYING };
        show("round robin", seeds, load, none, [] { return FirstCome(WARRANTS); });
        // About the best for loads of 0.9, 2 and 4.
        for (const auto& [name, period] : { std::pair{ "800", 800.0 }, { "9000", 9'000.0 }, { "17000", 17'000.0 } })
        {
            const Weights ofPeriod{ name, Follow::UNDERLYING };
            show("hold-back", seeds, load, ofPeriod, [=] { return HoldBack(WARRANTS, period); });
        }
        for (const Weights& weights : { Weights{ "trades, an hour", Follow::OWN_TRADES, 1.0 / 8.5 },
                                        { "trades, half a day", Follow::OWN_TRADES, 0.5 },
                                        { "trades, 10 days", Follow::OWN_TRADES, 10.0 },
                                        { "trades, 10 days, new", Follow::OWN_TRADES, 10.0, true },
                                        { "underlying", Follow::UNDERLYING } })
        {
            show("wheel", seeds, load, weights, [] { return WheelScheduler(WARRANTS); });
            show("DRR", seeds, load, weights, [] { return DrrScheduler(WARRANTS); });
        }
    }
}
