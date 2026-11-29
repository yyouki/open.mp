#include <custom_vehicle_windows_txd_pool.hpp>

#include <array>
#include <cstddef>
#include <cstdint>

namespace
{
constexpr std::uint8_t Empty = 0x80u;

constexpr std::array<std::uint8_t, 5> SlotStates {
    0x00u,
    Empty,
    0x00u,
    Empty,
    0x00u
};

constexpr auto findSlot = [](std::int32_t index) constexpr {
    return (SlotStates[static_cast<std::size_t>(index)] & Empty) != 0u;
};

static_assert(
    custom_vehicle::gta_sa::detail::findTxdPoolFreeSlot(5, -1, findSlot) == 1,
    "A fresh CPool cursor must scan from index zero.");
static_assert(
    custom_vehicle::gta_sa::detail::findTxdPoolFreeSlot(5, 2, findSlot) == 3,
    "The CPool scan must prefer free entries at or after the cursor.");
static_assert(
    custom_vehicle::gta_sa::detail::findTxdPoolFreeSlot(5, 4, findSlot) == 1,
    "The CPool scan must wrap to the range before the cursor.");
static_assert(
    custom_vehicle::gta_sa::detail::findTxdPoolFreeSlot(
        5,
        4,
        [](std::int32_t) constexpr { return false; }) == -1,
    "A full pool must return the no-free-slot sentinel.");
static_assert(
    custom_vehicle::gta_sa::detail::findTxdPoolFreeSlot(5, 5, findSlot) == -2,
    "An out-of-range allocation cursor must be rejected.");
} // namespace
