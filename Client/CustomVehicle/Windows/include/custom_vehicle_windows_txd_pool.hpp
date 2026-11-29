#pragma once

#include <cstdint>

namespace custom_vehicle::gta_sa::detail
{
/*
 * Mirrors the pinned CPool::FindFreeSlot scan order:
 * start at m_LastFreeSlot (or zero when -1), then wrap to [0, start).
 *
 * Returns the selected index, -1 when the pool is full, or -2 when the
 * capacity/cursor pair is inconsistent. The predicate must read slot state only.
 */
template <typename IsEmpty>
constexpr std::int32_t findTxdPoolFreeSlot(
    std::int32_t capacity,
    std::int32_t last_free_slot,
    IsEmpty is_empty) noexcept
{
    if (capacity <= 0 || last_free_slot < -1 || last_free_slot >= capacity)
    {
        return -2;
    }

    const auto start = last_free_slot == -1 ? 0 : last_free_slot;
    for (std::int32_t index = start; index < capacity; ++index)
    {
        if (is_empty(index))
        {
            return index;
        }
    }

    for (std::int32_t index = 0; index < start; ++index)
    {
        if (is_empty(index))
        {
            return index;
        }
    }

    return -1;
}
} // namespace custom_vehicle::gta_sa::detail
