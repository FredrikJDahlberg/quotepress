// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstddef>
#include <span>

#include "org/limitless/quotepress/Popularity.hpp"

namespace org::limitless::quotepress {

/** What a UDP datagram can carry over IPv4: 65,535 bytes less the headers of IP and UDP. */
inline constexpr std::size_t MAX_MESSAGE_SIZE = 65'535 - 20 - 8;

struct Message
{
    Key key;
    std::span<const std::byte> bytes;
};

} // namespace org::limitless::quotepress
