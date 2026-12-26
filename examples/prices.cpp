// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

// Sends the latest prices of some shares over an output that has room for only a third of them. The share with the
// most trades gets the most of it. The scheduler is used alone: each message is written once, from the latest price.

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include "org/limitless/quotepress/WheelScheduler.hpp"

using namespace org::limitless::quotepress;

struct Share
{
    std::string symbol;
    double price = 100.0;
    int sent = 0;
};

struct PriceMessage
{
    Key key;
    std::uint32_t reserved;
    double price;
};

int main()
{
    // Flows are numbered from 0 on, so symbols need a number each.
    std::vector<Share> shares;
    std::unordered_map<std::string, Key> keys;
    for (const char* symbol : { "ACME", "BOLT", "CORK", "DUNE", "ECHO", "FERN" })
    {
        keys.emplace(symbol, static_cast<Key>(shares.size()));
        shares.push_back({ .symbol = symbol });
    }

    WheelScheduler scheduler(shares.size());
    std::array<std::byte, 2 * sizeof(PriceMessage)> packet{}; // has room for two of the six prices

    constexpr int PACKETS = 10'000;
    for (int step = 0; step < PACKETS; ++step)
    {
        // All prices change. One that waits already keeps its turn, and is sent with its latest price.
        for (Key key = 0; key < shares.size(); ++key)
        {
            shares[key].price += step % 2 == 0 ? 0.01 : -0.01;
            scheduler.schedule(key);
        }

        // Trades make a share popular: most are in ACME, some in BOLT.
        scheduler.count(keys.at(step % 4 == 0 ? "BOLT" : "ACME"));

        // The output has room for a packet.
        const std::size_t used = scheduler.fill(packet, [&](const Key key, const std::span<std::byte> left) {
            const PriceMessage message{ .key = key, .reserved = 0, .price = shares[key].price };
            if (left.size() < sizeof(message))
            {
                return std::size_t{ 0 }; // no room: it goes first in the next packet
            }
            std::memcpy(left.data(), &message, sizeof(message));
            ++shares[key].sent;
            return sizeof(message);
        });
        if (used == 0)
        {
            return 1;
        }
        // Send the first `used` bytes of the packet here.
    }

    std::printf("Each price changed %d times. Sent:\n", PACKETS);
    for (const Share& share : shares)
    {
        std::printf("%s %6d\n", share.symbol.c_str(), share.sent);
    }
    return 0;
}
