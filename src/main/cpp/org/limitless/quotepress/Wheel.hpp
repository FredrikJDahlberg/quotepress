// Copyright 2026 Fredrik Dahlberg
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

#include "org/limitless/quotepress/Popularity.hpp"

namespace org::limitless::quotepress {

/**
 * Flows in the order of their turns, and those with the same turn in the order they were added. A hierarchical timing
 * wheel (Varghese and Lauck, 1987), but turns need not be times: it goes straight to the next flow, however far off its
 * turn is.
 *
 * Level 0 has a slot for each of 64 turns, level 1 for each 64 times 64 and so on. A flow is moved down a level when
 * its slot is reached, so no operation depends on the number of flows, and a flow is moved at most ten times.
 *
 * @tparam Extra what else is kept of a flow, next to its turn in memory
 */
template<typename Extra>
class BasicWheel
{
  public:
    static constexpr Key NONE = std::numeric_limits<Key>::max();

    explicit BasicWheel(const std::size_t keyCount) : m_nodes(keyCount)
    {}

    [[nodiscard]] bool isEmpty() const noexcept
    {
        return m_levels == 0;
    }

    /** The turn of the last first(), or where it was started. */
    [[nodiscard]] std::uint64_t now() const noexcept
    {
        return m_now;
    }

    /** Its last, if the flow is not in it. */
    [[nodiscard]] std::uint64_t turnOf(const Key key) const
    {
        return m_nodes[key].turn;
    }

    /** Only while the flow is not in it. */
    void setTurn(const Key key, const std::uint64_t turn)
    {
        m_nodes[key].turn = turn;
    }

    /** Also while the flow is not in it. */
    [[nodiscard]] Extra& extraOf(const Key key)
    {
        return m_nodes[key].extra;
    }

    [[nodiscard]] const Extra& extraOf(const Key key) const
    {
        return m_nodes[key].extra;
    }

    /** Only while it is empty. */
    void start(const std::uint64_t now) noexcept
    {
        m_now = now;
    }

    /** @param turn not before now(). The flow must not be in it already. */
    void add(const Key key, const std::uint64_t turn)
    {
        const Place place = placeOf(turn);
        auto& list = m_lists[place.level][place.slot];
        auto& node = m_nodes[key];
        node.turn = turn;
        node.previous = list.last;
        node.next = NONE;
        (list.last != NONE ? m_nodes[list.last].next : list.first) = key;
        list.last = key;
        m_slots[place.level] |= std::uint64_t{ 1 } << place.slot;
        m_levels |= 1u << place.level;
    }

    /** The flow must be in it. */
    void remove(const Key key)
    {
        const auto& node = m_nodes[key];
        const Place place = placeOf(node.turn);
        auto& list = m_lists[place.level][place.slot];
        (node.previous != NONE ? m_nodes[node.previous].next : list.first) = node.next;
        (node.next != NONE ? m_nodes[node.next].previous : list.last) = node.previous;
        if (list.first == NONE)
        {
            clear(place);
        }
    }

    /** Leaves the flow in, and moves now() to its turn. NONE if it is empty. */
    [[nodiscard]] Key first()
    {
        while (m_levels != 0)
        {
            // Everything in a lower level is before everything in the higher ones.
            const auto level = static_cast<std::uint32_t>(std::countr_zero(m_levels));
            const auto slot = static_cast<std::uint32_t>(std::countr_zero(m_slots[level]));
            const std::uint32_t shift = level * BITS;
            const std::uint64_t above = shift + BITS >= 64 ? 0 : m_now >> (shift + BITS) << (shift + BITS);
            m_now = above | std::uint64_t{ slot } << shift;
            auto& list = m_lists[level][slot];
            if (level == 0)
            {
                return list.first;
            }
            Key key = list.first;
            list = {};
            clear({ level, slot });
            while (key != NONE)
            {
                const Key next = m_nodes[key].next;
                add(key, m_nodes[key].turn);
                key = next;
            }
        }
        return NONE;
    }

  private:
    static constexpr std::uint32_t BITS = 6;
    static constexpr std::uint32_t LEVELS = 11; // for all 64 bits of a turn

    struct Node
    {
        std::uint64_t turn = 0;
        Key previous = NONE;
        Key next = NONE;
        [[no_unique_address]] Extra extra{};
    };

    struct List
    {
        Key first = NONE;
        Key last = NONE;
    };

    struct Place
    {
        std::uint32_t level;
        std::uint32_t slot;
    };

    // The level is that of the highest digit, of six bits, that differs from now(). It stays the same until now()
    // reaches the slot, which is when the flow is moved: so where a flow is need not be stored.
    [[nodiscard]] Place placeOf(const std::uint64_t turn) const noexcept
    {
        const std::uint64_t differing = turn ^ m_now;
        const std::uint32_t level =
            differing == 0 ? 0 : static_cast<std::uint32_t>(std::bit_width(differing) - 1) / BITS;
        return { level, static_cast<std::uint32_t>(turn >> (level * BITS) & 63) };
    }

    void clear(const Place place) noexcept
    {
        m_slots[place.level] &= ~(std::uint64_t{ 1 } << place.slot);
        if (m_slots[place.level] == 0)
        {
            m_levels &= ~(1u << place.level);
        }
    }

    std::vector<Node> m_nodes;
    std::array<std::array<List, 64>, LEVELS> m_lists{};
    std::array<std::uint64_t, LEVELS> m_slots{}; // a bit for each list that is not empty
    std::uint32_t m_levels = 0;                  // a bit for each level that has any
    std::uint64_t m_now = 0;
};

struct NoExtra
{};

using Wheel = BasicWheel<NoExtra>;

} // namespace org::limitless::quotepress
