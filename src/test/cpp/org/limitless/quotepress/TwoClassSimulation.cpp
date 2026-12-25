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
#include "org/limitless/quotepress/TwoClassScheduler.hpp"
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

struct Times
{
    std::vector<double> times{};

    [[nodiscard]] double mean() const
    {
        return times.empty()
                   ? 0.0
                   : 1'000.0 * std::accumulate(times.begin(), times.end(), 0.0) / static_cast<double>(times.size());
    }

    [[nodiscard]] double most() // of 99 %
    {
        if (times.empty())
        {
            return 0.0;
        }
        const auto at = times.begin() + static_cast<std::ptrdiff_t>(times.size() * 99 / 100);
        std::ranges::nth_element(times, at);
        return 1'000.0 * *at;
    }

    [[nodiscard]] double longest() const
    {
        return times.empty() ? 0.0 : 1'000.0 * *std::ranges::max_element(times);
    }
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
void simulate(const char* const name, const std::uint64_t seed, const int marketMakers, const double sendRate,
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
    std::vector<Times> ofOrdinary(2);                  // in a calm market and in a busy one
    std::vector<Times> ofWarrants(2);
    Times afterTrade;
    std::vector<double> updates(2, 0.0);
    std::vector<double> sent(2, 0.0);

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
                        updates[isBusy(event)] += isMeasured(event) ? 1.0 : 0.0;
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
                ofOrdinary[isBusy(now)].times.push_back(now - changes[key].front());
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
            ofWarrants[isBusy(now)].times.push_back(now - since[key]);
            sent[isBusy(now)] += 1.0;
        }
        if (tradedAt[key] != NEVER)
        {
            afterTrade.times.push_back(now - tradedAt[key]);
        }
        since[key] = NEVER;
        tradedAt[key] = NEVER;
    }
    const auto replaced = [&](const std::size_t busy) {
        return 100.0 * std::max(0.0, 1.0 - sent[busy] / updates[busy]);
    };
    std::printf("%-22s %9.2f %8.1f %9.2f %8.1f   %8.0f %8.0f   %5.0f %% %5.0f %%   %8.1f\n", name, ofOrdinary[0].mean(),
                ofOrdinary[0].most(), ofOrdinary[1].mean(), ofOrdinary[1].most(), ofWarrants[1].mean(),
                std::max(ofWarrants[0].longest(), ofWarrants[1].longest()), replaced(0), replaced(1),
                afterTrade.mean());
}

} // namespace

// The arguments are the seed, 1 without one, how many market makers, 6 without it, and which part to run, from 1 to 3;
// all without it.
int main(const int argumentCount, const char* const* const arguments)
{
    const std::uint64_t seed = argumentCount > 1 ? std::stoull(arguments[1]) : 1;
    const int marketMakers = argumentCount > 2 ? std::stoi(arguments[2]) : 6;
    const int only = argumentCount > 3 ? std::stoi(arguments[3]) : 0;
    int number = 0;
    for (const double sendRate : { 50'000.0, 100'000.0, 200'000.0 })
    {
        if (only != 0 && ++number != only)
        {
            continue;
        }
        std::printf("\n%d market makers, %.0f messages a second\n%-22s %18s %18s   %17s   %15s   %8s\n", marketMakers,
                    sendRate, "", "ordinary, calm", "ordinary, busy", "warrants' wait", "replaced", "after");
        std::printf("%-22s %9s %8s %9s %8s   %8s %8s   %7s %7s   %8s\n", "", "mean", "99 %", "mean", "99 %", "busy",
                    "longest", "calm", "busy", "a trade");
        simulate("one, round robin", seed, marketMakers, sendRate, Scheduler(BOOKS, { .buckets = 1 }));
        simulate("one, buckets", seed, marketMakers, sendRate, Scheduler(BOOKS));
        simulate("one, wheel", seed, marketMakers, sendRate, WheelScheduler(BOOKS));
        simulate("one, DRR", seed, marketMakers, sendRate, DrrScheduler(BOOKS));
        simulate("one, DRR, 64 rounds", seed, marketMakers, sendRate, DrrScheduler(BOOKS, {}, 64));
        simulate("two classes, 80 %", seed, marketMakers, sendRate, TwoClassScheduler<>(ORDINARY, WARRANTS, 0.8));
        simulate("two, 80 %, wheel", seed, marketMakers, sendRate,
                 TwoClassScheduler<WheelScheduler>(ORDINARY, WARRANTS, 0.8));
        simulate("two classes, 95 %", seed, marketMakers, sendRate, TwoClassScheduler<>(ORDINARY, WARRANTS, 0.95));
        simulate("two classes, 50 %", seed, marketMakers, sendRate, TwoClassScheduler<>(ORDINARY, WARRANTS, 0.5));
    }
}
