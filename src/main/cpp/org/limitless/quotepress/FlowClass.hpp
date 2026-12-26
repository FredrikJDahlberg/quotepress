// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <cstddef>
#include <vector>

#include "org/limitless/quotepress/Popularity.hpp"

namespace org::limitless::quotepress {

/** Flows that have a share of the bandwidth together: see Scheduler. */
struct FlowClass
{
    std::size_t flows;  // how many, at most; may be 0
    double share = 1.0; // of the bandwidth, relative to the shares of the other classes; above 0

    /**
     * Whether the flows are weighted, by their counts or as given. If not, they take turns: for flows that change all
     * the time but are seldom counted, such as the books of warrants that a market maker quotes.
     */
    bool isWeighted = true;

    Settings settings = {}; // if weighted
};

/** How many flows there are in all classes. */
[[nodiscard]] inline std::size_t flowsIn(const std::vector<FlowClass>& classes) noexcept
{
    std::size_t flows = 0;
    for (const FlowClass& each : classes)
    {
        flows += each.flows;
    }
    return flows;
}

} // namespace org::limitless::quotepress
