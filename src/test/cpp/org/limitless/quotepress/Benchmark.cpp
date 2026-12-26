// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// What the scheduler itself costs, per message, while every key waits: the worst case for front().

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <numeric>
#include <random>
#include <span>
#include <vector>

#include "org/limitless/quotepress/AllMessages.hpp"
#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/LatestMessages.hpp"
#include "org/limitless/quotepress/Scheduler.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace {

using namespace org::limitless::quotepress;

// In no order that the processor could foresee.
std::vector<Key> shuffled(const std::size_t keys, const std::uint32_t seed)
{
    std::vector<Key> order(keys);
    std::iota(order.begin(), order.end(), Key{ 0 });
    std::ranges::shuffle(order, std::mt19937(seed));
    return order;
}

template<typename Work>
double nanosOf(const int times, Work&& work, const std::size_t warmUp = 0)
{
    for (std::size_t i = 0; i < warmUp; ++i)
    {
        work(static_cast<int>(i));
    }
    std::vector<double> results;
    for (int run = 0; run < 9; ++run)
    {
        const auto start = std::chrono::steady_clock::now();
        for (int i = 0; i < times; ++i)
        {
            work(i);
        }
        const std::chrono::duration<double, std::nano> taken = std::chrono::steady_clock::now() - start;
        results.push_back(taken.count() / times);
    }
    std::ranges::sort(results);
    return results[results.size() / 2];
}

// Sending a message of up to the largest size: written into the output when it is the key's turn, or copied into
// LatestMessages or AllMessages when it comes and from there to the output.
void compareMessages(std::int64_t& sum)
{
    std::printf("\n%8s %8s %14s %14s %14s\n", "keys", "largest", "written once", "latest", "all");
    for (const std::size_t largest : { 64u, 1'100u })
    {
        constexpr std::size_t KEYS = 10'000;
        const std::vector<std::byte> input(largest, std::byte{ 1 });
        std::vector<std::byte> output(largest);
        const auto messageAt = [&](const std::uint64_t i) {
            return std::span(input).first(largest / 4 + i * 2'654'435'761u % (largest - largest / 4));
        };
        const std::vector<Key> order = shuffled(KEYS, 1);
        const auto keyAt = [&](const std::uint64_t i) { return order[i % KEYS]; };
        WheelScheduler scheduler(KEYS);
        LatestMessages messages(KEYS, largest);
        AllMessages all(KEYS, largest, { .messages = KEYS });
        for (std::uint64_t i = 0; i < KEYS; ++i)
        {
            scheduler.count(keyAt(i), 1e6 / (keyAt(i) + 1.0));
            messages.count(keyAt(i), 1e6 / (keyAt(i) + 1.0));
            all.count(keyAt(i), 1e6 / (keyAt(i) + 1.0));
        }
        scheduler.rebalance();
        messages.rebalance();
        all.rebalance();
        for (std::uint64_t i = 0; i < KEYS; ++i)
        {
            scheduler.schedule(keyAt(i));
            messages.offer(keyAt(i), messageAt(i));
            sum += all.offer(keyAt(i), messageAt(i)) ? 1 : 0;
        }
        const double once = nanosOf(
            500'000,
            [&](const int i) {
                scheduler.poll(1, [&](const Key key) {
                    const auto message = messageAt(static_cast<std::uint64_t>(i));
                    std::memcpy(output.data(), message.data(), message.size());
                    sum += static_cast<std::int64_t>(output[0]);
                    scheduler.schedule(key);
                    return 1;
                });
            },
            3 * KEYS);
        const auto copied = [&](auto& kept) {
            return nanosOf(
                500'000,
                [&](const int i) {
                    const auto message = kept.front();
                    std::memcpy(output.data(), message->bytes.data(), message->bytes.size());
                    sum += static_cast<std::int64_t>(output[0]);
                    kept.pop();
                    sum += kept.offer(message->key, messageAt(static_cast<std::uint64_t>(i))) ? 1 : 0;
                },
                3 * KEYS);
        };
        const double ofLatest = copied(messages);
        const double ofAll = copied(all);
        std::printf("%8zu %8zu %11.1f ns %11.1f ns %11.1f ns\n", KEYS, largest, once, ofLatest, ofAll);
    }
}

} // namespace

int main()
{
    std::printf("%8s %8s %14s %14s %14s %14s %14s %14s %14s %14s\n", "keys", "buckets", "by wheel", "by DRR",
                "by fixed DRR", "one class", "three classes", "waits already", "count", "rebalance");
    std::int64_t sum = 0;
    for (const std::size_t keys : { 1'000u, 10'000u, 100'000u, 1'000'000u })
    {
        const std::vector<Key> popular = shuffled(keys, 1); // from the most to the least
        const std::vector<Key> order = shuffled(keys, 2);
        const auto keyAt = [&](const std::uint64_t i) { return order[i % keys]; };
        const std::size_t warmUp = 3 * keys; // long enough that the flows are spread as they stay
        for (const std::uint32_t buckets : { 2u, 10u, 20u })
        {
            WheelScheduler scheduler(keys, { .buckets = buckets });
            for (Key key = 0; key < keys; ++key)
            {
                scheduler.count(popular[key], 1e6 / (key + 1.0));
            }
            scheduler.rebalance();
            for (std::uint64_t i = 0; i < keys; ++i)
            {
                scheduler.schedule(keyAt(i));
            }
            const double byWheel = nanosOf(
                500'000,
                [&](int) {
                    scheduler.poll(1, [&](const Key key) {
                        sum += key;
                        scheduler.schedule(key); // it has more to send
                        return 1;
                    });
                },
                warmUp);
            const auto sendBy = [&](auto other) {
                for (Key key = 0; key < keys; ++key)
                {
                    other.count(popular[key], 1e6 / (key + 1.0));
                }
                other.rebalance();
                for (std::uint64_t i = 0; i < keys; ++i)
                {
                    other.schedule(keyAt(i));
                }
                return nanosOf(
                    500'000,
                    [&](int) {
                        other.poll(1, [&](const Key key) {
                            sum += key;
                            other.schedule(key); // it has more to send
                            return 1;
                        });
                    },
                    warmUp);
            };
            const double byDrr = sendBy(DrrScheduler(keys, { .buckets = buckets }));
            const double byFixedDrr = sendBy(FixedDrrScheduler(keys, { .buckets = buckets }, 16, 1.0));
            const Settings settings{ .buckets = buckets };
            const double byOneClass = sendBy(Scheduler({ { .flows = keys, .settings = settings } }));
            const double byThree =
                sendBy(Scheduler({ { .flows = keys / 10, .share = 0.75, .settings = settings },
                                   { .flows = keys / 5, .share = 0.15, .isWeighted = false },
                                   { .flows = keys - keys / 10 - keys / 5, .share = 0.10, .isWeighted = false } }));
            const double again = nanosOf(
                500'000, [&](const int i) { sum += scheduler.schedule(keyAt(static_cast<std::uint64_t>(i))) ? 1 : 0; });
            const double count =
                nanosOf(500'000, [&](const int i) { scheduler.count(keyAt(static_cast<std::uint64_t>(i))); });
            const double rebalance = nanosOf(2'000, [&](int) { scheduler.rebalance(); });
            std::printf("%8zu %8u %11.1f ns %11.1f ns %11.1f ns %11.1f ns %11.1f ns %11.1f ns %11.1f ns %11.0f ns\n",
                        keys, buckets, byWheel, byDrr, byFixedDrr, byOneClass, byThree, again, count, rebalance);
        }
    }
    compareMessages(sum);
    return sum == 0 ? 1 : 0; // uses the results, so that the work is not optimized away
}
