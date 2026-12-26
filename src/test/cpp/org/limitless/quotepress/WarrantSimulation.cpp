// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// Compares the schedulers for warrants: many price changes and very few trades.
//
// 10,000 warrants are on 100 underlyings. When an underlying moves, all 100 of its warrants change their price at once.
// Some underlyings move far more often than others. There is one trade for each 1,000 messages that can be sent, and 20
// warrants have 85 % of them, so each of those trades about every 23,500. There are four such groups, one after
// another, as interest moves on. The counts are halved at regular times: the number after the scheduler, 0 for never.
//
// Time is counted in messages sent, all of the same size. The load is price changes per send. Either every change is
// kept and sent, or only the latest price of each warrant.
//
// "Hold-back" is conflation with a fixed time, see HoldBack.hpp: the number after it is the period, in sends. If that
// is too short for the load, what was let through queues up, and the latencies grow for as long as the simulation runs.
//
// The latency of a warrant is for how long receivers have lacked a price of it that is waiting: 0 if none is. It is
// looked at at regular times, for the 20 that trade now, for the 20 that did before, and for some of the others.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <numeric>
#include <string>
#include <type_traits>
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
constexpr std::size_t TRADED = 20;
constexpr double TRADE_RATE = 0.001;
constexpr double INTEREST = 500'000.0; // for how long the same warrants trade
constexpr int INTERESTS = 4;
constexpr double LOOK_EVERY = 100.0;

/** The latencies that were found, of all seeds. */
struct Latencies
{
    std::vector<double> traded;
    std::vector<double> former;
    std::vector<double> others;
};

/** The number is that of sends between fades, or the period of HoldBack. */
template<typename AnyScheduler>
void simulate(Latencies& latencies, const std::uint64_t seed, const double load, const bool isEveryChangeKept,
              const double number, AnyScheduler scheduler)
{
    constexpr bool IS_HOLD_BACK = std::is_same_v<AnyScheduler, HoldBack>;
    const double fadeEvery = IS_HOLD_BACK ? 0.0 : number;
    Random random(seed);
    std::vector<double> moves(UNDERLYINGS);
    for (Key underlying = 0; underlying < UNDERLYINGS; ++underlying)
    {
        moves[underlying] = 1.0 / (underlying + 1.0);
    }
    const Keys underlyings(moves);
    const auto anyWarrant = [&] { return static_cast<Key>(random.uniform() * static_cast<double>(PER_UNDERLYING)); };
    // More of them are on the underlyings that move often.
    std::vector<std::vector<Key>> traded(INTERESTS);
    for (auto& warrants : traded)
    {
        while (warrants.size() < TRADED)
        {
            const Key warrant = underlyings.draw(random) * PER_UNDERLYING + anyWarrant();
            if (std::ranges::find(warrants, warrant) == warrants.end())
            {
                warrants.push_back(warrant);
            }
        }
    }

    std::vector<std::deque<double>> waiting(WARRANTS); // since when, or only the first if the latest replaces it
    double nextMove = random.interval(load / PER_UNDERLYING);
    double nextTrade = random.interval(TRADE_RATE);
    double nextFade = fadeEvery > 0.0 ? fadeEvery : NEVER;
    double nextLook = INTEREST / 5.0;
    double now = 0.0;
    while (now < INTEREST * INTERESTS)
    {
        while (true)
        {
            double nextEnd = NEVER;
            if constexpr (IS_HOLD_BACK)
            {
                nextEnd = scheduler.nextEnd();
            }
            const double event = std::min({ nextMove, nextTrade, nextFade, nextLook, nextEnd });
            if (event > now)
            {
                if (scheduler.waiting() != 0)
                {
                    break;
                }
                now = event;
            }
            const auto interest = std::min<std::size_t>(static_cast<std::size_t>(event / INTEREST), INTERESTS - 1);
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
                        if (isEveryChangeKept || waiting[warrant].empty())
                        {
                            waiting[warrant].push_back(event);
                        }
                        scheduler.schedule(warrant);
                    }
                }
                nextMove = event + random.interval(load / PER_UNDERLYING);
            }
            else if (event == nextTrade)
            {
                const auto one = static_cast<std::size_t>(random.uniform() * static_cast<double>(TRADED));
                const Key warrant = random.uniform() < 0.85 ? traded[interest][one]
                                                            : underlyings.draw(random) * PER_UNDERLYING + anyWarrant();
                if constexpr (!IS_HOLD_BACK)
                {
                    scheduler.count(warrant);
                }
                nextTrade = event + random.interval(TRADE_RATE);
            }
            else if (event == nextFade)
            {
                if constexpr (!IS_HOLD_BACK)
                {
                    scheduler.fade(0.5);
                }
                nextFade += fadeEvery;
            }
            else
            {
                const auto look = [&](std::vector<double>& at, const Key warrant) {
                    at.push_back(waiting[warrant].empty() ? 0.0 : event - waiting[warrant].front());
                };
                for (std::size_t i = 0; i < TRADED; ++i)
                {
                    look(latencies.traded, traded[interest][i]);
                    if (interest > 0)
                    {
                        look(latencies.former, traded[interest - 1][i]);
                    }
                    look(latencies.others, underlyings.draw(random) * PER_UNDERLYING + anyWarrant());
                }
                nextLook += LOOK_EVERY;
            }
        }
        if constexpr (!IS_HOLD_BACK)
        {
            if (scheduler.isRebalanceDue())
            {
                scheduler.rebalance();
            }
        }
        const Key warrant = *scheduler.front();
        waiting[warrant].pop_front();
        scheduler.pop();
        if constexpr (!IS_HOLD_BACK)
        {
            if (!waiting[warrant].empty())
            {
                scheduler.schedule(warrant);
            }
        }
        now += 1.0;
    }
}

/** Runs it with each seed, and shows the percentiles of all that was found. */
template<typename Make>
void show(const char* const name, const Seeds& seeds, const double load, const bool isEveryChangeKept,
          const double number, Make&& make)
{
    Latencies latencies;
    for (std::uint64_t seed = seeds.first; seed <= seeds.last; ++seed)
    {
        simulate(latencies, seed, load, isEveryChangeKept, number, make());
    }
    std::printf("%-12s %-9.0f", name, number);
    for (auto* const values : { &latencies.traded, &latencies.former, &latencies.others })
    {
        const auto found = percentilesOf(std::move(*values));
        std::printf(" %8.1f %8.1f %8.1f  ", found.p50, found.p99, found.p999);
    }
    std::printf("\n");
}

} // namespace

// The arguments are the seed or a range of them, such as 1-8, 1 without one, and which part to run, from 1 to 4; all
// without one.
int main(const int argumentCount, const char* const* const arguments)
{
    const Seeds seeds(argumentCount > 1 ? arguments[1] : "1");
    const int only = argumentCount > 2 ? std::stoi(arguments[2]) : 0;
    struct Part
    {
        double load;
        bool isEveryChangeKept;
    };
    int number = 0;
    for (const auto& [load, isEveryChangeKept] : { Part{ 0.9, true }, { 0.9, false }, { 2.0, false }, { 4.0, false } })
    {
        if (only != 0 && ++number != only)
        {
            continue;
        }
        std::printf("\n%s, load %.1f\n%-22s %26s   %26s   %26s\n",
                    isEveryChangeKept ? "Every change is kept" : "Only the latest price is kept", load,
                    "latency: p50, p99, p99.9", "traded now", "traded before", "others");
        show("round robin", seeds, load, isEveryChangeKept, 0.0, [] { return FirstCome(WARRANTS); });
        if (!isEveryChangeKept)
        {
            // About the best for loads of 0.9, 2 and 4.
            for (const double period : { 800.0, 9'000.0, 17'000.0 })
            {
                show("hold-back", seeds, load, isEveryChangeKept, period, [=] { return HoldBack(WARRANTS, period); });
            }
        }
        for (const double fadeEvery : { 0.0, 400'000.0, 100'000.0, 25'000.0 })
        {
            show("wheel", seeds, load, isEveryChangeKept, fadeEvery, [] { return WheelScheduler(WARRANTS); });
            show("DRR", seeds, load, isEveryChangeKept, fadeEvery, [] { return DrrScheduler(WARRANTS); });
        }
    }
}
