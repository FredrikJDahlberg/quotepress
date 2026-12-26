// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// Sends the latest prices of some shares and of many warrants over the same output, which has room for few of them. The
// prices of the warrants change all the time, but the shares have a class of their own, with most of the bandwidth.

#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <span>
#include <vector>

#include "org/limitless/quotepress/LatestMessages.hpp"
#include "org/limitless/quotepress/Scheduler.hpp"

using namespace org::limitless::quotepress;

int main()
{
    constexpr Key SHARES = 5;
    constexpr Key WARRANTS = 1'000;
    constexpr Key ALL = SHARES + WARRANTS;

    // Flows 0 to 4 are the shares, weighted by their trades. The rest are the warrants, which take turns.
    const std::vector<FlowClass> classes{ { .flows = SHARES, .share = 75 },
                                          { .flows = WARRANTS, .share = 25, .isWeighted = false } };
    LatestMessages<Scheduler<>> prices(classes, sizeof(double));

    std::vector<int> sent(ALL, 0);
    constexpr int STEPS = 100'000;
    for (int step = 0; step < STEPS; ++step)
    {
        // All prices change. A newer one replaces one that waits.
        const double price = 100.0 + step % 2;
        for (Key key = 0; key < ALL; ++key)
        {
            prices.offer(key, std::as_bytes(std::span(&price, 1)));
        }

        // Trades make a share popular: most are in the first.
        prices.count(step % 4 == 0 ? 1 : 0);

        // The output has room for four messages.
        prices.poll(4, [&](const Message& message) {
            ++sent[message.key]; // send message.bytes here
            return message.bytes.size();
        });
    }

    std::printf("Each price changed %d times. Sent:\n", STEPS);
    for (Key key = 0; key < SHARES; ++key)
    {
        std::printf("share %u          %6d\n", key, sent[key]);
    }
    const auto [least, most] = std::minmax_element(sent.begin() + SHARES, sent.end());
    std::printf("each warrant     %6d to %d\n", *least, *most);
    return 0;
}
