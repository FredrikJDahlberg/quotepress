// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// How old the data is that receivers have, for several ways of sharing the sends. Time is counted in sends: 1 is what
// one send takes, so that the results hold for a system of any speed. The load is updates per send: above 1 some have
// to be merged. The same seed gives the same updates and trades to every way.
//
// With updates of different sizes, 1 is what one of average size takes.
//
// Latency is for how long the receivers had lacked a newer update of the key when it traded; 0 if they had the latest.
// It is shown as percentiles, first for the trades of the popular keys, then for all: most are short and a few
// very long, which a mean hides. "Longest wait" is the longest that any key's update waited. "Merged" is the share of all
// updates that were never sent by themselves, and "popular" that of the popular keys' updates.

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <numeric>
#include <random>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#include "org/limitless/quotepress/Market.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace {

using namespace org::limitless::quotepress;

struct Scenario
{
    double load = 1.0;
    double burstEvery = 0.0; // sends between bursts in which every key has an update; 0 is no bursts
    double duration = 200'000.0;
    double warmUp = 40'000.0;
    std::vector<double> history; // counts to start from
    std::uint64_t seed = 1;
    std::vector<double> sizes = {}; // of each key's updates, on average, in any unit; without any, all are alike
    double costExponent = 0.0;      // a key is charged size^this for an update
};

struct Update // the latest of a key
{
    double since; // when the oldest update that it stands for arrived
    double size;
};

struct Percentiles // NaN if there were no trades
{
    double p50 = 0.0;
    double p99 = 0.0;
    double p999 = 0.0;
};

/** Of a percentile, at least that share of the values are no higher. */
Percentiles percentilesOf(std::vector<double> values)
{
    if (values.empty())
    {
        constexpr double NONE = std::numeric_limits<double>::quiet_NaN();
        return { NONE, NONE, NONE };
    }
    std::ranges::sort(values);
    const auto at = [&](const std::size_t perMille) {
        return values[(values.size() * perMille + 999) / 1'000 - 1];
    };
    return { at(500), at(990), at(999) };
}

struct Outcome
{
    Percentiles agesPopular; // at the trades of the popular keys
    Percentiles ages;        // at all trades
    double longestWait = 0.0;
    double merged = 0.0;        // share of the updates
    double mergedPopular = 0.0; // of those of the dominant keys
};

/**
 * Unless they were measured, updates are half from trading, so that they follow the trades, and half from quoting,
 * which all keys have alike, and there is a trade for every ten sends.
 */
template<typename AnyScheduler>
Outcome simulate(const Market& market, const Scenario& scenario, AnyScheduler scheduler)
{
    const std::size_t keyCount = market.trades.size();
    Random random(scenario.seed);
    std::vector<double> updates = market.updates;
    for (std::size_t key = updates.size(); key < keyCount; ++key)
    {
        updates.push_back(0.5 * market.trades[key] + 0.5 / static_cast<double>(keyCount));
    }
    const Keys updateKeys(updates);
    const Keys tradeKeys(market.trades);

    double meanSize = 1.0;
    if (!scenario.sizes.empty())
    {
        meanSize = std::inner_product(updates.begin(), updates.end(), scenario.sizes.begin(), 0.0);
    }

    std::vector<Update> latest(keyCount);
    for (Key key = 0; key < scenario.history.size(); ++key)
    {
        scheduler.count(key, scenario.history[key]);
    }
    scheduler.rebalance();

    const double tradeRate = market.tradesPerUpdate > 0.0 ? scenario.load * market.tradesPerUpdate : 0.1;
    double nextUpdate = random.interval(scenario.load);
    double nextTrade = random.interval(tradeRate);
    double nextBurst = scenario.burstEvery > 0.0 ? scenario.burstEvery : NEVER;
    std::vector<double> behindSince(keyCount, NEVER); // of what waits
    Key onItsWay = 0;
    double onItsWaySince = NEVER;

    std::vector<double> ages;
    std::vector<double> agesPopular;
    Outcome outcome;
    std::uint64_t offered = 0;
    std::uint64_t replaced = 0;
    std::uint64_t offeredPopular = 0;
    std::uint64_t replacedPopular = 0;
    const auto offer = [&](const Key key, const double now) {
        const double size = scenario.sizes.empty()
                                ? 1.0
                                : scenario.sizes[key] / meanSize * (0.5 + random.uniform()); // half to 1.5 times
        latest[key].size = size;
        const bool isReplacing = !scheduler.schedule(key);
        if (!isReplacing)
        {
            latest[key].since = now;
            behindSince[key] = now;
        }
        if (now >= scenario.warmUp)
        {
            ++offered;
            replaced += isReplacing ? 1 : 0;
            offeredPopular += key < market.popular ? 1 : 0;
            replacedPopular += isReplacing && key < market.popular ? 1 : 0;
        }
    };

    double now = 0.0;
    while (now < scenario.duration)
    {
        // All that happens before the output is free; if nothing waits, up to the next update.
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
                if (event >= scenario.warmUp)
                {
                    double since = behindSince[key];
                    if (key == onItsWay)
                    {
                        since = std::min(since, onItsWaySince);
                    }
                    ages.push_back(since == NEVER ? 0.0 : event - since);
                    if (key < market.popular)
                    {
                        agesPopular.push_back(ages.back());
                    }
                }
                nextTrade = event + random.interval(tradeRate);
            }
            else if (event == nextUpdate)
            {
                offer(updateKeys.draw(random), event);
                nextUpdate = event + random.interval(scenario.load);
            }
            else
            {
                for (Key key = 0; key < keyCount; ++key)
                {
                    offer(key, event);
                }
                nextBurst += scenario.burstEvery;
            }
        }
        if (scheduler.isRebalanceDue())
        {
            scheduler.rebalance();
        }
        const Key key = *scheduler.front();
        const Update& update = latest[key];
        scheduler.pop(std::pow(update.size, scenario.costExponent));
        if (now >= scenario.warmUp)
        {
            outcome.longestWait = std::max(outcome.longestWait, now - update.since);
        }
        onItsWay = key;
        onItsWaySince = update.since;
        behindSince[key] = NEVER;
        now += update.size;
    }

    outcome.ages = percentilesOf(std::move(ages));
    outcome.agesPopular = percentilesOf(std::move(agesPopular));
    outcome.merged = static_cast<double>(replaced) / static_cast<double>(offered);
    outcome.mergedPopular = static_cast<double>(replacedPopular) / static_cast<double>(offeredPopular); // NaN if none
    return outcome;
}

/** With one bucket, all keys are alike: then they are sent in the order they came. */
Outcome simulate(const Market& market, const Scenario& scenario, const Settings& settings)
{
    return settings.limits.empty() && settings.buckets == 1
               ? simulate(market, scenario, FirstCome(market.trades.size()))
               : simulate(market, scenario, WheelScheduler(market.trades.size(), settings));
}

struct Way
{
    std::string name;
    Settings settings;
};

void show(const std::string& first, const std::string& name, const Outcome& outcome)
{
    const auto& [popular, all, longestWait, merged, mergedPopular] = outcome;
    std::printf("%-10s %-24s %8.1f %8.1f %8.1f %8.1f %8.1f %8.1f %12.0f %8.1f %% %8.1f %%\n", first.c_str(),
                name.c_str(), popular.p50, popular.p99, popular.p999, all.p50, all.p99, all.p999, longestWait, 100.0 * merged,
                100.0 * mergedPopular);
}

void header(const std::string& title, const char* const first)
{
    std::printf("\n%s\n%-10s %-24s %26s %26s\n", title.c_str(), "", "", "latency, popular keys", "latency, all keys");
    std::printf("%-10s %-24s %8s %8s %8s %8s %8s %8s %12s %10s %10s\n", first, "", "p50", "p99", "p99.9", "p50", "p99",
                "p99.9", "longest wait", "merged", "popular");
}

/**
 * For a market that was measured. Only how much each key trades and changes is from there, not when. Half as many sends
 * as are shown come first, to warm up.
 */
void simulateMeasured(Market market, const std::uint64_t seed, const double sends)
{
    std::printf("%zu keys, %.1f updates for each trade. Latencies and waits are in sends.\n", market.trades.size(),
                1.0 / market.tradesPerUpdate);
    for (const std::size_t popular : { 10u, 100u })
    {
        market.popular = std::min(popular, market.trades.size());
        const auto end = static_cast<std::ptrdiff_t>(market.popular);
        header("The " + std::to_string(market.popular) + " most traded are popular", "load");
        std::printf("They have %.1f %% of the trades and %.1f %% of the updates.\n",
                    100.0 * std::accumulate(market.trades.begin(), market.trades.begin() + end, 0.0),
                    100.0 * std::accumulate(market.updates.begin(), market.updates.begin() + end, 0.0));
        for (const double load : { 0.9, 1.2, 2.0, 4.0 })
        {
            char text[16];
            std::snprintf(text, sizeof text, "%.1f", load);
            for (const auto& [name, settings] :
                 { Way{ "plain conflation", { .buckets = 1 } }, Way{ "by count, 20", {} },
                   Way{ "limits 10, 100", { .limits = { 10, 100 } } }, Way{ "square root, 20", { .exponent = 0.5 } } })
            {
                show(text, name,
                     simulate(market,
                              { .load = load,
                                .duration = 1.5 * sends,
                                .warmUp = 0.5 * sends,
                                .history = {},
                                .seed = seed },
                              settings));
            }
        }
    }
}

} // namespace

// The arguments are the seed, 1 without one, a file with a market that was measured, see measured(), and for how many
// sends to simulate that, a million without it.
int main(const int argumentCount, const char* const* const arguments)
{
    const std::uint64_t seed = argumentCount > 1 ? std::stoull(arguments[1]) : 1;
    if (argumentCount > 2)
    {
        simulateMeasured(measured(arguments[2]), seed, argumentCount > 3 ? std::stod(arguments[3]) : 1'000'000.0);
        return 0;
    }
    const std::vector<Market> markets{ concentrated("One key has 90 % of the trades", 1, 0.9),
                                       concentrated("Ten keys have 85 %", 10, 0.85),
                                       { "All keys trade alike", std::vector(KEYS, 1.0 / KEYS) } };
    const std::vector<Way> ways{ { "plain conflation", { .buckets = 1 } },
                                 { "by count, 2", { .buckets = 2 } },
                                 { "by count, 10", { .buckets = 10 } },
                                 { "by count, 20", {} },
                                 { "limits 10, 100", { .limits = { 10, 100 } } },
                                 { "limits by factor, 10", {} },
                                 { "limits from past day", {} },
                                 { "square root, 20", { .exponent = 0.5 } },
                                 { "root, limits 10, 100", { .limits = { 10, 100 }, .exponent = 0.5 } } };
    // By factor and from the past day are filled in for each market.

    std::printf("%zu keys. Latencies and waits are in sends. A lone number after a way is that of its buckets.\n", KEYS);
    for (const auto& market : markets)
    {
        // Those that 12,000 trades would give, which is what there is midway.
        Popularity past(KEYS, {});
        for (Key key = 0; key < KEYS; ++key)
        {
            past.count(key, 12'000.0 * market.trades[key]);
        }
        past.rebalance();
        const double highest = 12'000.0 * *std::ranges::max_element(market.trades);
        const auto settingsOf = [&](const Way& way) {
            Settings settings = way.settings;
            if (way.name == "limits by factor, 10")
            {
                settings.limits = risingLimits(10, 10, factorFor(10, 10, highest));
            }
            if (way.name == "limits from past day")
            {
                settings.limits = past.limits();
            }
            return settings;
        };
        header(market.name, "load");
        for (const double load : { 0.5, 1.0, 1.2, 2.0, 4.0 })
        {
            char text[16];
            std::snprintf(text, sizeof text, "%.1f", load);
            for (const auto& way : ways)
            {
                show(text, way.name, simulate(market, { .load = load, .history = {}, .seed = seed }, settingsOf(way)));
            }
        }
        for (const auto& way : ways)
        {
            show("bursts", way.name,
                 simulate(market, { .load = 0.5, .burstEvery = 10'000.0, .history = {}, .seed = seed },
                          settingsOf(way)));
        }
    }

    // Every other key has updates seven times as large as those of the rest.
    for (const bool isPopularLarge : { true, false })
    {
        std::vector<double> sizes(KEYS);
        for (std::size_t key = 0; key < KEYS; ++key)
        {
            sizes[key] = (key % 2 == 0) == isPopularLarge ? 7.0 : 1.0;
        }
        for (const std::size_t index : { 0u, 1u })
        {
            header(markets[index].name + "; the most popular has " + (isPopularLarge ? "large" : "small") + " updates",
                   "load");
            for (const double load : { 4.0, 0.5 })
            {
                for (const auto& [name, settings, costExponent] :
                     { std::tuple{ "plain conflation", Settings{ .buckets = 1 }, 0.0 },
                       std::tuple{ "charged by update", Settings{}, 0.0 },
                       std::tuple{ "charged by root of size", Settings{}, 0.5 },
                       std::tuple{ "charged by size", Settings{}, 1.0 } })
                {
                    show(load > 1.0 ? "4.0" : "bursts", name,
                         simulate(markets[index],
                                  { .load = load,
                                    .burstEvery = load > 1.0 ? 0.0 : 10'000.0,
                                    .history = {},
                                    .seed = seed,
                                    .sizes = sizes,
                                    .costExponent = costExponent },
                                  settings));
                }
            }
        }
    }

    // The first trades of a day. History counts as much as 10,000 trades.
    const auto& market = markets.front();
    std::vector<double> right(KEYS);
    std::ranges::transform(market.trades, right.begin(), [](const double share) { return 10'000.0 * share; });
    auto wrong = right;
    std::swap(wrong.front(), wrong.back()); // the popular one has a new name
    header("The opening: the first 20,000 sends, with 2,000 trades, at a load of 4; one key has 90 %", "");
    for (const auto& [name, history] : { std::pair{ "no history", std::vector<double>{} },
                                         std::pair{ "history", right }, std::pair{ "history, key renamed", wrong } })
    {
        show("", name,
             simulate(market, { .load = 4.0, .duration = 20'000.0, .warmUp = 0.0, .history = history, .seed = seed },
                      Settings{}));
    }
}
