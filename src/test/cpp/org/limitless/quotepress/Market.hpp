// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

// What the simulations have in common: made-up markets, and random numbers that are the same everywhere.

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <random>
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
    std::vector<double> trades; // each key's share
    std::size_t popular = 0;    // the first so many dominate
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

/** The mean, or NaN of nothing. */
inline double meanOf(const std::vector<double>& values)
{
    return std::accumulate(values.begin(), values.end(), 0.0) / static_cast<double>(values.size());
}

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
