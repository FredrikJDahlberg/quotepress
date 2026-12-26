// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cassert>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace org::limitless::quotepress {

/** The number of a flow, from 0 to the number of flows - 1. A flow is whatever has messages of its own, such as an
 * account or a sensor. */
using Key = std::uint32_t;

inline constexpr std::uint32_t MAX_BUCKETS = 64;

/** None of these depends on how fast a system is. */
struct Settings
{
    /**
     * What each flow is to get of what is sent while all have something to send, such as in percent: one number above 0
     * for each flow, in proportion to each other. For when it is known which flows matter, as with currencies, and
     * there is nothing to count. Then nothing is counted, and no other setting is used. Without any, the counts decide.
     */
    std::vector<double> weights = {};
    /** Unless limits are given. 20 tell flows apart down to 1 / 500,000 of the highest count, and 10 to 1 / 500. */
    std::uint32_t buckets = 20;
    /**
     * The count from which a flow is in bucket 1, 2 and so on, such as 10 and 100 for three buckets. They are rounded
     * to within about 6 %. risingLimits() makes some, and Popularity::limits() gives those of a past day. Without any,
     * the limits follow the highest count: half of it, a quarter and so on.
     */
    std::vector<double> limits = {};
    double reserve = 0.1; // the share of all sends that goes to the flows alike; above 0, at most 1
    /**
     * 1 shares by count, so that popular flows wait the least. 0 treats all alike. 0.5, the square root, takes some
     * from the popular for the others: then latency is the lowest on average, but more of the popular flows' waits.
     */
    double exponent = 1.0;
    double growth = 0.1;        // a rebalance is due when the counts have grown by this share
    double historyPerKey = 100; // the counts are halved when they average more than this
    /**
     * Whether poll() and fill() rebalance when it is due, which takes some microseconds. If not, or with front() and
     * pop(), the application has to: counts have little effect until then.
     */
    bool rebalancesItself = true;
};

/**
 * Limits for Settings::limits that rise by the same factor from bucket to bucket: 3, 10 and 10 give 10 and 100.
 *
 * @throws std::invalid_argument for fewer than 2 buckets, a first limit that is not above 0 or a factor below 1
 */
[[nodiscard]] inline std::vector<double> risingLimits(const std::uint32_t buckets, const double first,
                                                      const double factor)
{
    if (buckets < 2 || buckets > MAX_BUCKETS || !(first > 0.0) || !(factor >= 1.0))
    {
        throw std::invalid_argument("limits need 2 to 64 buckets, a first limit above 0 and a factor of at least 1");
    }
    std::vector<double> limits{ first };
    while (limits.size() + 1 < buckets)
    {
        limits.push_back(limits.back() * factor);
    }
    return limits;
}

/**
 * The factor with which the buckets above the first limit reach the count that the most counted flow is expected to
 * have, say from the past. At least 1.
 */
[[nodiscard]] inline double factorFor(const std::uint32_t buckets, const double first, const double highestCount)
{
    return buckets < 2 ? 1.0 : std::max(1.0, std::pow(highestCount / first, 1.0 / (buckets - 1)));
}

/**
 * Puts flows into buckets by how often they are counted and gives each bucket its share of the
 * sends. A flow is in the bucket whose limits its count is between, so it moves up at once when it passes one. Bucket 0
 * has the least counted flows.
 *
 * Limits that are not given are half of the highest count, a quarter and so on, to within about 12 %; bucket 0 has the
 * rest. So the most counted flows are told apart, however many counts there are. Flows are never sorted: a table has
 * the number of flows and their counts for each range of counts, eight for every doubling, so the time a rebalance
 * takes does not depend on the number of flows.
 *
 * A bucket's share is what its flows would get if each had a rate proportional to count^exponent, plus the reserve.
 */
class Popularity
{
  public:
    /** @throws std::invalid_argument for no flows or unusable settings */
    Popularity(const std::size_t keyCount, const Settings& settings) : m_settings(settings), m_counts(keyCount, 0.0)
    {
        const auto isBetween = [](const double value, const double low, const double high) {
            return value >= low && value <= high; // false for a NaN
        };
        if (keyCount == 0 || keyCount >= UINT32_MAX)
        {
            throw std::invalid_argument("there must be at least one key, and fewer than 2^32 - 1");
        }
        if (!settings.limits.empty())
        {
            m_settings.buckets =
                static_cast<std::uint32_t>(std::min<std::size_t>(settings.limits.size(), MAX_BUCKETS)) + 1;
        }
        if (m_settings.buckets == 0 || m_settings.buckets > MAX_BUCKETS)
        {
            throw std::invalid_argument("there must be 1 to 64 buckets");
        }
        if (!std::ranges::all_of(settings.limits, [&](const double limit) { return isBetween(limit, 0.01, 1e12); }) ||
            !std::ranges::is_sorted(settings.limits))
        {
            throw std::invalid_argument("the limits must be above 0 and ascending");
        }
        if (!isBetween(settings.reserve, 1e-6, 1.0) || !isBetween(settings.exponent, 0.0, 1.0) ||
            !isBetween(settings.growth, 0.0, 1e6) || !isBetween(settings.historyPerKey, 1.0, 1e12))
        {
            throw std::invalid_argument("a setting is out of range");
        }
        if (!settings.weights.empty())
        {
            if (!settings.limits.empty())
            {
                throw std::invalid_argument("limits are for counts, and there are none with weights");
            }
            setWeights(settings.weights);
            return;
        }
        m_buckets.resize(m_settings.buckets);
        m_bucketOfRange.resize(RANGES);
        m_ranges[0].keys = keyCount;
        rebalance();
    }

    /**
     * Gives the flows these weights from now on: see Settings::weights. Also if they were counted until now.
     *
     * @throws std::invalid_argument unless there is one for each flow, from 1e-12 to 1e12, with at most 65,536
     * different ones. Then nothing has changed.
     */
    void setWeights(const std::vector<double>& weights)
    {
        if (weights.size() != m_counts.size())
        {
            throw std::invalid_argument("there must be a weight for each flow: " + std::to_string(weights.size()) +
                                        " were given for " + std::to_string(m_counts.size()) + " flows");
        }
        const auto bad =
            std::ranges::find_if_not(weights, [](const double weight) { return weight >= 1e-12 && weight <= 1e12; });
        if (bad != weights.end())
        {
            throw std::invalid_argument("the weight of flow " + std::to_string(bad - weights.begin()) +
                                        " must be from 1e-12 to 1e12");
        }
        std::vector<double> different = weights;
        std::ranges::sort(different);
        different.erase(std::unique(different.begin(), different.end()), different.end());
        if (different.size() > MAX_WEIGHTS)
        {
            throw std::invalid_argument("there are too many different weights");
        }
        // Flows with the same weight are a bucket, which is a range of its own.
        std::vector<std::uint16_t> rangeOfWeight(weights.size());
        std::vector<std::uint16_t> bucketOfRange(different.size());
        std::vector<Bucket> buckets(different.size());
        double sum = 0.0;
        for (std::size_t key = 0; key < weights.size(); ++key)
        {
            const auto place = std::ranges::lower_bound(different, weights[key]) - different.begin();
            rangeOfWeight[key] = static_cast<std::uint16_t>(place);
            ++buckets[static_cast<std::size_t>(place)].keys;
            sum += weights[key];
        }
        for (std::size_t index = 0; index < buckets.size(); ++index)
        {
            bucketOfRange[index] = static_cast<std::uint16_t>(index);
            buckets[index].share = static_cast<double>(buckets[index].keys) * different[index] / sum;
        }
        m_rangeOfWeight = std::move(rangeOfWeight);
        m_bucketOfRange = std::move(bucketOfRange);
        m_buckets = std::move(buckets);
        m_total = m_totalThen = 0.0;
        ++m_rescales;
    }

    /** Whether the flows have weights that were given, rather than by their counts. */
    [[nodiscard]] bool hasWeights() const noexcept
    {
        return !m_rangeOfWeight.empty();
    }

    /**
     * Also how to start from past counts: add them, scaled to the weight they are to have, and rebalance. Does nothing
     * if there are weights.
     *
     * @param amount from 0 to 1e100, which an assert checks. Without asserts, any other is ignored.
     */
    void count(const Key key, const double amount = 1.0)
    {
        const bool isUsable =
            amount >= 0.0 && amount <= MAX_AMOUNT; // false for a NaN, which would spread to all shares
        assert(isUsable && "an amount must be from 0 to 1e100");
        if (!isUsable || hasWeights())
        {
            return;
        }
        double& value = m_counts[key];
        const double added = amount * m_unit;
        auto& from = m_ranges[rangeOf(value)];
        const double before = value;
        value += added;
        auto& to = m_ranges[rangeOf(value)];
        --from.keys;
        from.count = from.keys == 0 ? 0.0 : from.count - before; // leaves no rounding behind
        ++to.keys;
        to.count += value;
        m_total += added;
    }

    /** Whether poll() and fill() do it when it is due. */
    [[nodiscard]] bool rebalancesItself() const noexcept
    {
        return m_settings.rebalancesItself;
    }

    /** Whether the counts have grown enough since the last rebalance to be worth another. */
    [[nodiscard]] bool isRebalanceDue() const noexcept
    {
        return m_total > m_totalThen && m_total - m_totalThen >= m_settings.growth * m_totalThen;
    }

    /** Sets the limits, unless they were given, and the shares. Does nothing if there are weights. */
    void rebalance()
    {
        if (hasWeights())
        {
            return;
        }
        // Rather than halve all counts, let the counts to come weigh twice as much.
        while (m_total > m_settings.historyPerKey * static_cast<double>(m_counts.size()) * m_unit)
        {
            m_unit *= 2.0;
        }
        if (m_unit > MAX_UNIT)
        {
            rescale();
        }
        m_totalThen = m_total;

        if (m_settings.limits.empty())
        {
            chooseLimits();
        }
        else
        {
            for (std::uint32_t bucket = 1; bucket < bucketCount(); ++bucket)
            {
                m_firstRange[bucket] = nearestRange(m_settings.limits[bucket - 1] * m_unit);
            }
        }
        sumBuckets();
        assignShares();
    }

    /**
     * Lets all counts so far weigh less than those to come, and rebalances. Flows that are not counted any more then
     * lose their rank little by little. For when counts are few, so that historyPerKey is seldom reached: call it at
     * regular times, but not while nothing can be counted, or all is forgotten. Too often does harm: a flow that is
     * to keep its rank should be counted ten times or more for each halving.
     *
     * @param factor what is left of the counts, such as 0.5
     * @throws std::invalid_argument if it is not from 0.001 to 1
     */
    void fade(const double factor)
    {
        if (!(factor >= 0.001 && factor <= 1.0))
        {
            throw std::invalid_argument("the factor must be from 0.001 to 1");
        }
        m_unit /= factor; // rather than go through all counts
        rebalance();
    }

    [[nodiscard]] std::size_t keyCount() const noexcept
    {
        return m_counts.size();
    }

    [[nodiscard]] std::uint32_t bucketCount() const noexcept
    {
        return static_cast<std::uint32_t>(m_buckets.size());
    }

    /**
     * For a scheduler to keep with what else it has of the flow, so that a send need not look up the count. It changes
     * when the flow is counted, and for all flows when rescales() does.
     */
    [[nodiscard]] std::uint16_t rangeOfKey(const Key key) const
    {
        return hasWeights() ? m_rangeOfWeight[key] : static_cast<std::uint16_t>(rangeOf(m_counts[key]));
    }

    /** As of the last rebalance. */
    [[nodiscard]] std::uint32_t bucketOfRange(const std::uint16_t range) const noexcept
    {
        return m_bucketOfRange[range];
    }

    /** How many times the ranges of all flows have changed: by new weights, or by a rebalance, which is rare. */
    [[nodiscard]] std::uint32_t rescales() const noexcept
    {
        return m_rescales;
    }

    /** By the count that the flow has now, or by its weight: those with the same are a bucket, from the lowest on. */
    [[nodiscard]] std::uint32_t bucketOf(const Key key) const
    {
        return m_bucketOfRange[rangeOfKey(key)];
    }

    /** The limits as of the last rebalance, for Settings::limits. Buckets with the same limit are empty but the last.
     * None if there are weights.
     */
    [[nodiscard]] std::vector<double> limits() const
    {
        std::vector<double> limits;
        for (std::uint32_t bucket = 1; !hasWeights() && bucket < bucketCount(); ++bucket)
        {
            limits.push_back(startOf(m_firstRange[bucket]) / m_unit);
        }
        return limits;
    }

    /** At the last rebalance. */
    [[nodiscard]] std::size_t keysIn(const std::uint32_t bucket) const
    {
        return m_buckets[bucket].keys;
    }

    /**
     * Of the sends, while every bucket has flows waiting. Those of the buckets with flows add up to 1. A bucket
     * without has what a flow would get that has just reached it.
     */
    [[nodiscard]] double shareOf(const std::uint32_t bucket) const
    {
        return m_buckets[bucket].share;
    }

    /** What every flow gets at least: its part of the reserve, or what the lowest weight gives. */
    [[nodiscard]] double leastShare() const
    {
        return hasWeights() ? m_buckets[0].share / static_cast<double>(m_buckets[0].keys)
                            : m_settings.reserve / static_cast<double>(m_counts.size());
    }

  private:
    // Range 0 is for flows never counted. The others start at 2^LOWEST_POWER, eight for every doubling: the exponent
    // and the first three bits of the fraction of a double. Counts beyond either end are in the range at that end.
    static constexpr int LOWEST_POWER = -8;
    static constexpr std::size_t RANGES_PER_DOUBLING = 8;
    static constexpr std::size_t RANGES = 1 + 128 * RANGES_PER_DOUBLING;
    static constexpr int RANGE_SHIFT = 52 - 3;
    static constexpr std::uint64_t LOWEST_BITS = static_cast<std::uint64_t>(1023 + LOWEST_POWER) << 3;
    static constexpr std::size_t MAX_WEIGHTS = 65'536;
    static constexpr double MAX_UNIT = 0x1.0p64;
    static constexpr double MAX_AMOUNT = 1e100;

    struct Bucket
    {
        std::size_t keys = 0;
        double count = 0.0;
        double share = 0.0;
    };

    struct Range
    {
        std::size_t keys = 0;
        double count = 0.0;
    };

    [[nodiscard]] static std::size_t rangeOf(const double count) noexcept
    {
        if (count <= 0.0)
        {
            return 0;
        }
        const std::uint64_t bits = std::bit_cast<std::uint64_t>(count) >> RANGE_SHIFT;
        return bits <= LOWEST_BITS ? 1 : std::min<std::size_t>(bits - LOWEST_BITS + 1, RANGES - 1);
    }

    [[nodiscard]] static double startOf(const std::size_t range) noexcept
    {
        return std::bit_cast<double>((LOWEST_BITS + range - 1) << RANGE_SHIFT);
    }

    [[nodiscard]] static std::size_t nearestRange(const double limit) noexcept
    {
        const std::size_t range = rangeOf(limit);
        return range + 1 < RANGES && startOf(range + 1) - limit < limit - startOf(range) ? range + 1 : range;
    }

    /** Needed so rarely, after about 64 halvings, that going through all flows does not matter. */
    void rescale()
    {
        m_ranges.fill({});
        m_total = 0.0;
        for (double& value : m_counts)
        {
            value /= m_unit;
            auto& range = m_ranges[rangeOf(value)];
            ++range.keys;
            range.count += value;
            m_total += value;
        }
        m_unit = 1.0;
        ++m_rescales;
    }

    /** From the highest count down: half of it, a quarter and so on. */
    void chooseLimits()
    {
        std::size_t highest = RANGES - 1;
        while (highest > 1 && m_ranges[highest].keys == 0)
        {
            --highest;
        }
        std::size_t lowest = 1;
        while (lowest < highest && m_ranges[lowest].keys == 0)
        {
            ++lowest;
        }
        std::size_t range = highest;
        for (std::uint32_t bucket = bucketCount() - 1; bucket > 0; --bucket)
        {
            // Below the lowest count, the other buckets are empty, and bucket 0 has the flows never counted.
            range = range > lowest + RANGES_PER_DOUBLING ? range - RANGES_PER_DOUBLING : lowest;
            m_firstRange[bucket] = range;
        }
    }

    void sumBuckets()
    {
        std::ranges::fill(m_buckets, Bucket{});
        std::uint32_t bucket = 0;
        for (std::size_t range = 0; range < RANGES; ++range)
        {
            while (bucket + 1 < bucketCount() && m_firstRange[bucket + 1] <= range)
            {
                ++bucket;
            }
            m_bucketOfRange[range] = static_cast<std::uint16_t>(bucket);
            m_buckets[bucket].keys += m_ranges[range].keys;
            m_buckets[bucket].count += m_ranges[range].count;
        }
    }

    void assignShares()
    {
        // One more for every flow than was counted: a flow that was not counted yet is not one that never will, and few
        // counts say little. Without this, more buckets would make for worse shares.
        std::array<double, MAX_BUCKETS> rates{}; // of each of the bucket's flows
        double sum = 0.0;
        for (std::uint32_t index = 0; index < bucketCount(); ++index)
        {
            const auto& bucket = m_buckets[index];
            const auto keys = static_cast<double>(bucket.keys);
            const double limit = index == 0 ? 0.0 : startOf(m_firstRange[index]);
            const double perKey = (bucket.keys != 0 ? bucket.count / keys : limit) / m_unit + 1.0;
            rates[index] = std::pow(perKey, m_settings.exponent);
            sum += keys * rates[index];
        }
        for (std::uint32_t index = 0; index < bucketCount(); ++index)
        {
            auto& bucket = m_buckets[index];
            const auto keys = static_cast<double>(std::max<std::size_t>(bucket.keys, 1));
            bucket.share = keys * (leastShare() + (1.0 - m_settings.reserve) * rates[index] / sum);
        }
    }

    Settings m_settings;
    std::vector<double> m_counts; // in units of 1 / m_unit
    std::array<Range, RANGES> m_ranges{};
    std::vector<std::uint16_t> m_rangeOfWeight; // of each flow, if there are weights
    std::vector<std::uint16_t> m_bucketOfRange;
    std::array<std::size_t, MAX_BUCKETS> m_firstRange{}; // of each bucket but 0
    std::vector<Bucket> m_buckets;
    double m_unit = 1.0; // what a count of 1 adds now
    std::uint32_t m_rescales = 0;
    double m_total = 0.0;
    double m_totalThen = 0.0; // at the last rebalance
};

} // namespace org::limitless::quotepress
