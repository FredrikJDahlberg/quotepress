// What the scheduler itself costs, per message, while every key waits: the worst case for front().

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <vector>

#include "org/limitless/quotepress/AllMessages.hpp"
#include "org/limitless/quotepress/DrrScheduler.hpp"
#include "org/limitless/quotepress/LatestMessages.hpp"
#include "org/limitless/quotepress/Scheduler.hpp"
#include "org/limitless/quotepress/WheelScheduler.hpp"

namespace {

using namespace org::limitless::quotepress;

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
        const auto keyAt = [&](const std::uint64_t i) { return static_cast<Key>(i * 2'654'435'761u % KEYS); };
        Scheduler scheduler(KEYS);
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
        const double once = nanosOf(500'000, [&](const int i) {
            scheduler.poll(1, [&](const Key key) {
                const auto message = messageAt(static_cast<std::uint64_t>(i));
                std::memcpy(output.data(), message.data(), message.size());
                sum += static_cast<std::int64_t>(output[0]);
                scheduler.schedule(key);
                return 1;
            });
        });
        const auto copied = [&](auto& kept) {
            return nanosOf(500'000, [&](const int i) {
                const auto message = kept.front();
                std::memcpy(output.data(), message->bytes.data(), message->bytes.size());
                sum += static_cast<std::int64_t>(output[0]);
                kept.pop();
                sum += kept.offer(message->key, messageAt(static_cast<std::uint64_t>(i))) ? 1 : 0;
            });
        };
        const double ofLatest = copied(messages);
        const double ofAll = copied(all);
        std::printf("%8zu %8zu %11.1f ns %11.1f ns %11.1f ns\n", KEYS, largest, once, ofLatest, ofAll);
    }
}

} // namespace

int main()
{
    std::printf("%8s %8s %14s %14s %14s %14s %14s %14s\n", "keys", "buckets", "send", "by wheel", "by DRR",
                "waits already", "count", "rebalance");
    std::int64_t sum = 0;
    for (const std::size_t keys : { 1'000u, 10'000u, 100'000u, 1'000'000u })
    {
        for (const std::uint32_t buckets : { 2u, 10u, 20u })
        {
            Scheduler scheduler(keys, { .buckets = buckets });
            for (Key key = 0; key < keys; ++key)
            {
                scheduler.count(key, 1e6 / (key + 1.0));
            }
            scheduler.rebalance();
            // Spread out, so that the order in memory is no help.
            const auto keyAt = [&](const std::uint64_t i) { return static_cast<Key>(i * 2'654'435'761u % keys); };
            for (std::uint64_t i = 0; i < keys; ++i)
            {
                scheduler.schedule(keyAt(i));
            }
            const double send = nanosOf(500'000, [&](int) {
                scheduler.poll(1, [&](const Key key) {
                    sum += key;
                    scheduler.schedule(key); // it has more to send
                    return 1;
                });
            });
            const auto sendBy = [&](auto other) {
                for (Key key = 0; key < keys; ++key)
                {
                    other.count(key, 1e6 / (key + 1.0));
                }
                other.rebalance();
                for (std::uint64_t i = 0; i < keys; ++i)
                {
                    other.schedule(keyAt(i));
                }
                return nanosOf(500'000, [&](int) {
                    other.poll(1, [&](const Key key) {
                        sum += key;
                        other.schedule(key); // it has more to send
                        return 1;
                    });
                });
            };
            const double byWheel = sendBy(WheelScheduler(keys, { .buckets = buckets }));
            const double byDrr = sendBy(DrrScheduler(keys, { .buckets = buckets }));
            const double again = nanosOf(
                500'000, [&](const int i) { sum += scheduler.schedule(keyAt(static_cast<std::uint64_t>(i))) ? 1 : 0; });
            const double count =
                nanosOf(500'000, [&](const int i) { scheduler.count(keyAt(static_cast<std::uint64_t>(i))); });
            const double rebalance = nanosOf(2'000, [&](int) { scheduler.rebalance(); });
            std::printf("%8zu %8u %11.1f ns %11.1f ns %11.1f ns %11.1f ns %11.1f ns %11.0f ns\n", keys, buckets, send,
                        byWheel, byDrr, again, count, rebalance);
        }
    }
    compareMessages(sum);
    return sum == 0 ? 1 : 0; // uses the results, so that the work is not optimized away
}
