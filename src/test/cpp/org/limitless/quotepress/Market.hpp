// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

// What the simulations have in common: made-up markets, and random numbers that are the same everywhere.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <limits>
#include <numeric>
#include <random>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "org/limitless/quotepress/Popularity.hpp"
#include "org/limitless/quotepress/RoundRobin.hpp"

namespace org::limitless::quotepress {

inline constexpr std::size_t KEYS = 2'000;
inline constexpr double NEVER = std::numeric_limits<double>::infinity();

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
    std::vector<double> trades;       // each key's share
    std::size_t popular = 0;          // the first so many dominate
    std::vector<double> updates = {}; // each key's share, if measured
    double tradesPerUpdate = 0.0;     // if measured
};

/** The first keys have a given share of the trades between them, falling as 1 / rank; the others have the rest, alike.
 */
inline Market concentrated(std::string name, const std::size_t top, const double share)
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
    return { std::move(name), std::move(trades), top };
}

/**
 * A market that was measured: a file with the line "updates,trades", and then a line with both numbers for each key.
 * The most traded keys come first.
 *
 * @throws std::runtime_error if it cannot be read
 */
inline Market measured(const std::string& path)
{
    std::ifstream file(path);
    std::string line;
    if (!std::getline(file, line) || line != "updates,trades")
    {
        throw std::runtime_error(path + " must start with the line updates,trades");
    }
    std::vector<std::pair<double, double>> keys; // trades and updates
    double updates = 0.0;
    double trades = 0.0;
    while (std::getline(file, line))
    {
        std::istringstream numbers(line);
        double ofUpdates = 0.0;
        double ofTrades = 0.0;
        char comma = 0;
        if (!(numbers >> ofUpdates >> comma >> ofTrades) || comma != ',' || !(ofUpdates >= 0.0) || !(ofTrades >= 0.0))
        {
            throw std::runtime_error(path + " has a line that is not two numbers: " + line);
        }
        keys.emplace_back(ofTrades, ofUpdates);
        updates += ofUpdates;
        trades += ofTrades;
    }
    if (!(updates > 0.0) || !(trades > 0.0))
    {
        throw std::runtime_error(path + " has no updates or no trades");
    }
    std::ranges::sort(keys, std::greater{});
    Market market{ .name = path, .trades = {}, .tradesPerUpdate = trades / updates };
    for (const auto& [ofTrades, ofUpdates] : keys)
    {
        market.trades.push_back(ofTrades / trades);
        market.updates.push_back(ofUpdates / updates);
    }
    return market;
}

struct Percentiles // NaN of nothing
{
    double p50 = 0.0;
    double p90 = 0.0;
    double p99 = 0.0;
    double p999 = 0.0;
};

/** Of a percentile, at least that share of the values are no higher. */
inline Percentiles percentilesOf(std::vector<double> values)
{
    if (values.empty())
    {
        constexpr double NONE = std::numeric_limits<double>::quiet_NaN();
        return { NONE, NONE, NONE, NONE };
    }
    std::ranges::sort(values);
    const auto at = [&](const std::size_t perMille) { return values[(values.size() * perMille + 999) / 1'000 - 1]; };
    return { at(500), at(900), at(990), at(999) };
}

/** The seeds of the runs whose values are put together: a number, or a range such as 1-8. */
struct Seeds
{
    std::uint64_t first = 1;
    std::uint64_t last = 1;

    explicit Seeds(const std::string& text)
    {
        const auto dash = text.find('-');
        first = std::stoull(text.substr(0, dash));
        last = dash == std::string::npos ? first : std::stoull(text.substr(dash + 1));
        if (last < first)
        {
            throw std::invalid_argument("The last seed is before the first: " + text);
        }
    }
};

/** What the schedulers are compared with: the keys take turns in the order they came, and counting changes nothing. */
class FirstCome : public RoundRobin
{
  public:
    explicit FirstCome(const std::size_t keyCount) : RoundRobin(keyCount), m_popularity(keyCount, { .buckets = 1 })
    {}

    void count(Key /* key */, double /* amount */ = 1.0)
    {}

    [[nodiscard]] static bool isRebalanceDue() noexcept
    {
        return false;
    }

    void rebalance()
    {}

    void fade(double /* factor */)
    {}

    /** All alike. */
    [[nodiscard]] const Popularity& popularity() const noexcept
    {
        return m_popularity;
    }

  private:
    Popularity m_popularity;
};

} // namespace org::limitless::quotepress
