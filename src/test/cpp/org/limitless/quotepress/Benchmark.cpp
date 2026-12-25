// What the scheduler itself costs, per update, while every key waits: the worst case for next().

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "org/limitless/quotepress/Scheduler.hpp"

namespace {

using namespace org::limitless::quotepress;

struct Update
{
    std::int64_t price;
    std::int64_t quantity;
    std::int64_t time;
};

template<typename Work>
double nanosOf(const int times, Work&& work)
{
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

} // namespace

int main()
{
    std::printf("%8s %8s %14s %14s %14s %14s\n", "keys", "buckets", "send + offer", "replace", "count", "rebalance");
    std::int64_t sum = 0;
    for (const std::size_t keys : { 1'000u, 10'000u, 100'000u, 1'000'000u })
    {
        for (const std::uint32_t buckets : { 2u, 10u, 20u })
        {
            Scheduler<Update> scheduler(keys, { .buckets = buckets });
            for (Key key = 0; key < keys; ++key)
            {
                scheduler.count(key, 1e6 / (key + 1.0));
            }
            scheduler.rebalance();
            // Spread out, so that the order in memory is no help.
            const auto keyAt = [&](const std::uint64_t i) { return static_cast<Key>(i * 2'654'435'761u % keys); };
            for (std::uint64_t i = 0; i < keys; ++i)
            {
                scheduler.offer(keyAt(i), { keyAt(i), 1, 0 });
            }
            const double send = nanosOf(500'000, [&](const int i) {
                const auto item = scheduler.next();
                sum += item->value.price;
                scheduler.offer(item->key, { item->value.price, i, i });
            });
            const double replace = nanosOf(500'000, [&](const int i) {
                sum += scheduler.offer(keyAt(static_cast<std::uint64_t>(i)), { i, i, i }) ? 1 : 0;
            });
            const double count =
                nanosOf(500'000, [&](const int i) { scheduler.count(keyAt(static_cast<std::uint64_t>(i))); });
            const double rebalance = nanosOf(2'000, [&](int) { scheduler.rebalance(); });
            std::printf("%8zu %8u %11.1f ns %11.1f ns %11.1f ns %11.0f ns\n", keys, buckets, send, replace, count,
                        rebalance);
        }
    }
    return sum == 0 ? 1 : 0; // uses the results, so that the work is not optimized away
}
