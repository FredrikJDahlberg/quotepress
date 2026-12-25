// How old the data is that receivers have, for several ways of sharing the sends. Time is counted in sends: 1 is what
// one send takes, so that the results hold for a system of any speed. The load is updates per send: above 1 some have
// to be merged. The same seed gives the same updates and trades to every way.
//
// With updates of different sizes, 1 is what one of average size takes.
//
// "Age at a trade" is for how long the receivers had lacked a newer update of the key when it traded; 0 if they had the
// latest. "Longest wait" is the longest that any key's update waited.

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

#include "org/limitless/quotepress/Scheduler.hpp"

namespace {

using namespace org::limitless::quotepress;

constexpr std::size_t KEYS = 2'000;
constexpr double NEVER = std::numeric_limits<double>::infinity();

class Random
{
  public:
    explicit Random(const std::uint64_t seed) : m_generator(seed)
    {}

    double uniform()
    {
        return static_cast<double>(m_generator() >> 11) * 0x1.0p-53;
    }

    double interval(const double rate)
    {
        return rate > 0.0 ? -std::log1p(-uniform()) / rate : NEVER;
    }

  private:
    std::mt19937_64 m_generator;
};

/** Draws keys with given probabilities. */
class Keys
{
  public:
    explicit Keys(const std::vector<double>& weights) : m_sums(weights.size())
    {
        std::partial_sum(weights.begin(), weights.end(), m_sums.begin());
    }

    Key draw(Random& random) const
    {
        const auto found = std::upper_bound(m_sums.begin(), m_sums.end(), random.uniform() * m_sums.back());
        return static_cast<Key>(std::min<std::ptrdiff_t>(found - m_sums.begin(), std::ssize(m_sums) - 1));
    }

  private:
    std::vector<double> m_sums;
};

struct Market
{
    std::string name;
    std::vector<double> trades; // each key's share
};

/** The first keys have a given share of the trades between them, falling as 1 / rank; the others have the rest, alike.
 */
Market concentrated(std::string name, const std::size_t top, const double share)
{
    std::vector<double> trades(KEYS);
    double topSum = 0.0;
    double restSum = 0.0;
    for (std::size_t key = 0; key < KEYS; ++key)
    {
        trades[key] = 1.0 / static_cast<double>(key < top ? key + 1 : key - top + 1);
        (key < top ? topSum : restSum) += trades[key];
    }
    for (std::size_t key = 0; key < KEYS; ++key)
    {
        trades[key] *= key < top ? share / topSum : (1.0 - share) / restSum;
    }
    return { std::move(name), std::move(trades) };
}

struct Scenario
{
    double load = 1.0;
    double burstEvery = 0.0; // sends between bursts in which every key has an update; 0 is no bursts
    double duration = 200'000.0;
    double warmUp = 40'000.0;
    std::vector<double> history; // counts to start from
    std::uint64_t seed = 1;
    std::vector<double> sizes = {}; // of each key's updates, on average, in any unit; without any, all are alike
    double costExponent = 0.0;      // a bucket is charged size^this for an update
};

struct Update
{
    double since; // when the oldest update that it stands for arrived
    double size;
};

struct Outcome
{
    double meanAge = 0.0;
    double age99 = 0.0;
    double longestWait = 0.0;
    double merged = 0.0; // share of the updates
};

/**
 * Updates are half from trading, so that they follow the trades, and half from quoting, which all keys have alike.
 * There is a trade for every ten sends.
 */
Outcome simulate(const Market& market, const Scenario& scenario, const Settings& settings)
{
    Random random(scenario.seed);
    std::vector<double> updates(KEYS);
    for (std::size_t key = 0; key < KEYS; ++key)
    {
        updates[key] = 0.5 * market.trades[key] + 0.5 / static_cast<double>(KEYS);
    }
    const Keys updateKeys(updates);
    const Keys tradeKeys(market.trades);

    double meanSize = 1.0;
    if (!scenario.sizes.empty())
    {
        meanSize = std::inner_product(updates.begin(), updates.end(), scenario.sizes.begin(), 0.0);
    }

    Scheduler<Update> scheduler(KEYS, settings);
    for (Key key = 0; key < scenario.history.size(); ++key)
    {
        scheduler.count(key, scenario.history[key]);
    }
    scheduler.rebalance();

    constexpr double TRADE_RATE = 0.1;
    double nextUpdate = random.interval(scenario.load);
    double nextTrade = random.interval(TRADE_RATE);
    double nextBurst = scenario.burstEvery > 0.0 ? scenario.burstEvery : NEVER;
    std::vector<double> behindSince(KEYS, NEVER); // of what waits
    Key onItsWay = 0;
    double onItsWaySince = NEVER;

    std::vector<double> ages;
    Outcome outcome;
    std::uint64_t offered = 0;
    std::uint64_t replaced = 0;
    const auto offer = [&](const Key key, const double now) {
        const double size = scenario.sizes.empty()
                                ? 1.0
                                : scenario.sizes[key] / meanSize * (0.5 + random.uniform()); // half to 1.5 times
        const bool isReplacing =
            scheduler.offer(key, { now, size }, [](Update& waiting, Update&& newer) { waiting.size = newer.size; });
        if (!isReplacing)
        {
            behindSince[key] = now;
        }
        if (now >= scenario.warmUp)
        {
            ++offered;
            replaced += isReplacing ? 1 : 0;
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
                }
                nextTrade = event + random.interval(TRADE_RATE);
            }
            else if (event == nextUpdate)
            {
                offer(updateKeys.draw(random), event);
                nextUpdate = event + random.interval(scenario.load);
            }
            else
            {
                for (Key key = 0; key < KEYS; ++key)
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
        const auto item =
            scheduler.next([&](const Update& update) { return std::pow(update.size, scenario.costExponent); });
        if (now >= scenario.warmUp)
        {
            outcome.longestWait = std::max(outcome.longestWait, now - item->value.since);
        }
        onItsWay = item->key;
        onItsWaySince = item->value.since;
        behindSince[item->key] = NEVER;
        now += item->value.size;
    }

    std::ranges::sort(ages);
    outcome.meanAge = std::accumulate(ages.begin(), ages.end(), 0.0) / static_cast<double>(ages.size());
    outcome.age99 = ages[ages.size() * 99 / 100];
    outcome.merged = static_cast<double>(replaced) / static_cast<double>(offered);
    return outcome;
}

struct Way
{
    std::string name;
    Settings settings;
};

void show(const std::string& first, const std::string& name, const Outcome& outcome)
{
    std::printf("%-10s %-24s %10.1f %10.0f %12.0f %8.1f %%\n", first.c_str(), name.c_str(), outcome.meanAge,
                outcome.age99, outcome.longestWait, 100.0 * outcome.merged);
}

void header(const std::string& title, const char* const first)
{
    std::printf("\n%s\n%-10s %-24s %10s %10s %12s %10s\n", title.c_str(), first, "", "mean age", "99 % age",
                "longest wait", "merged");
}

} // namespace

// The argument is the seed; 1 without one.
int main(const int argumentCount, const char* const* const arguments)
{
    const std::uint64_t seed = argumentCount > 1 ? std::stoull(arguments[1]) : 1;
    const std::vector<Market> markets{ concentrated("One key has 90 % of the trades", 1, 0.9),
                                       concentrated("Ten keys have 85 %", 10, 0.85),
                                       { "All keys trade alike", std::vector(KEYS, 1.0 / KEYS) } };
    const std::vector<Way> ways{ { "plain conflation", { .buckets = 1 } },
                                 { "by trades, 10", { .exponent = 1.0 } },
                                 { "square root, 2", { .buckets = 2 } },
                                 { "square root, 10", {} },
                                 { "square root, 20", { .buckets = 20 } },
                                 { "limits 10, 100", { .limits = { 10, 100 } } },
                                 { "limits 10 to 10,000", { .limits = { 10, 100, 1'000, 10'000 } } },
                                 { "limits by factor, 10", {} },
                                 { "limits from past day", {} } }; // the last two are filled in for each market

    std::printf("%zu keys. Ages and waits are in sends. A lone number after a way is that of its buckets.\n", KEYS);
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
        for (const double load : { 0.5, 0.9, 1.0, 2.0, 4.0 })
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
                      {}));
    }
}
