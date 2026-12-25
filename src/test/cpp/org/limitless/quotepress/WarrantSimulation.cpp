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
// The age of a warrant is for how long receivers have lacked a price of it that is waiting: 0 if none is. It is looked
// at at regular times, for the 20 that trade now, for the 20 that did before, and for some of the others.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <deque>
#include <numeric>
#include <string>
#include <vector>

#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/Market.hpp"
#include "org/limitless/quotepress/Scheduler.hpp"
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

struct Ages
{
    std::vector<double> ages;

    [[nodiscard]] double mean() const
    {
        return std::accumulate(ages.begin(), ages.end(), 0.0) / static_cast<double>(ages.size());
    }

    [[nodiscard]] double most() // of 99 %
    {
        const auto at = ages.begin() + static_cast<std::ptrdiff_t>(ages.size() * 99 / 100);
        std::ranges::nth_element(ages, at);
        return *at;
    }
};

template<typename AnyScheduler>
void simulate(const char* const name, const std::uint64_t seed, const double load, const bool isEveryChangeKept,
              const double fadeEvery, AnyScheduler scheduler)
{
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
    Ages ofTraded;
    Ages ofFormer;
    Ages ofOthers;
    double nextMove = random.interval(load / PER_UNDERLYING);
    double nextTrade = random.interval(TRADE_RATE);
    double nextFade = fadeEvery > 0.0 ? fadeEvery : NEVER;
    double nextLook = INTEREST / 5.0;
    double now = 0.0;
    while (now < INTEREST * INTERESTS)
    {
        while (true)
        {
            const double event = std::min({ nextMove, nextTrade, nextFade, nextLook });
            if (event > now)
            {
                if (scheduler.waiting() != 0)
                {
                    break;
                }
                now = event;
            }
            const auto interest = std::min<std::size_t>(static_cast<std::size_t>(event / INTEREST), INTERESTS - 1);
            if (event == nextMove)
            {
                const Key first = underlyings.draw(random) * PER_UNDERLYING;
                for (Key warrant = first; warrant < first + PER_UNDERLYING; ++warrant)
                {
                    if (isEveryChangeKept || waiting[warrant].empty())
                    {
                        waiting[warrant].push_back(event);
                    }
                    scheduler.schedule(warrant);
                }
                nextMove = event + random.interval(load / PER_UNDERLYING);
            }
            else if (event == nextTrade)
            {
                const auto one = static_cast<std::size_t>(random.uniform() * static_cast<double>(TRADED));
                scheduler.count(random.uniform() < 0.85 ? traded[interest][one]
                                                        : underlyings.draw(random) * PER_UNDERLYING + anyWarrant());
                nextTrade = event + random.interval(TRADE_RATE);
            }
            else if (event == nextFade)
            {
                scheduler.fade(0.5);
                nextFade += fadeEvery;
            }
            else
            {
                const auto look = [&](Ages& at, const Key warrant) {
                    at.ages.push_back(waiting[warrant].empty() ? 0.0 : event - waiting[warrant].front());
                };
                for (std::size_t i = 0; i < TRADED; ++i)
                {
                    look(ofTraded, traded[interest][i]);
                    if (interest > 0)
                    {
                        look(ofFormer, traded[interest - 1][i]);
                    }
                    look(ofOthers, underlyings.draw(random) * PER_UNDERLYING + anyWarrant());
                }
                nextLook += LOOK_EVERY;
            }
        }
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        const Key warrant = *scheduler.front();
        waiting[warrant].pop_front();
        scheduler.pop();
        if (!waiting[warrant].empty())
        {
            scheduler.schedule(warrant);
        }
        now += 1.0;
    }
    std::printf("%-12s %-9.0f %8.0f %8.0f   %8.0f %8.0f   %8.0f %8.0f\n", name, fadeEvery, ofTraded.mean(),
                ofTraded.most(), ofFormer.mean(), ofFormer.most(), ofOthers.mean(), ofOthers.most());
}

} // namespace

// The arguments are the seed, 1 without one, and which part to run, from 1 to 4; all without one.
int main(const int argumentCount, const char* const* const arguments)
{
    const std::uint64_t seed = argumentCount > 1 ? std::stoull(arguments[1]) : 1;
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
        std::printf("\n%s, load %.1f\n%-22s %17s   %17s   %17s\n",
                    isEveryChangeKept ? "Every change is kept" : "Only the latest price is kept", load,
                    "age: mean, 99 %", "traded now", "traded before", "others");
        simulate("round robin", seed, load, isEveryChangeKept, 0.0, Scheduler(WARRANTS, { .buckets = 1 }));
        for (const double fadeEvery : { 0.0, 400'000.0, 100'000.0, 25'000.0 })
        {
            simulate("buckets", seed, load, isEveryChangeKept, fadeEvery, Scheduler(WARRANTS));
            simulate("wheel", seed, load, isEveryChangeKept, fadeEvery, WheelScheduler(WARRANTS));
            simulate("DRR", seed, load, isEveryChangeKept, fadeEvery, DrrScheduler(WARRANTS));
        }
    }
}
