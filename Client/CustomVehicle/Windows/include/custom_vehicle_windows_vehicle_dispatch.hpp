#pragma once

#include <cstddef>
#include <cstdint>

namespace custom_vehicle::gta_sa::vehicle
{
inline constexpr std::uintptr_t VehicleDeleteRwObjectAddress = 0x006D6410u;
inline constexpr std::uintptr_t VehicleSetModelIndexAddress = 0x006D6A40u;
inline constexpr std::uintptr_t AutomobileSetModelIndexAddress = 0x006A6590u;
inline constexpr std::uintptr_t BikeSetModelIndexAddress = 0x006B8970u;
inline constexpr std::uintptr_t BoatSetModelIndexAddress = 0x006F1140u;
inline constexpr std::uintptr_t TrainSetModelIndexAddress = 0x006F5530u;
inline constexpr std::uintptr_t VehicleGetRemapIndexAddress = 0x006D0B70u;
inline constexpr std::uintptr_t VehicleSetRemapAddress = 0x006D0C00u;
inline constexpr std::uintptr_t VehicleAddUpgradeAddress = 0x006E3290u;
inline constexpr std::size_t VehicleUpgradesOffset = 0x043Au;
inline constexpr std::size_t VehicleFlagsOffset = 0x042Cu;
inline constexpr std::size_t VehicleUpgradeCount = 15u;
inline constexpr std::size_t VehicleSetModelIndexVtableSlot = 5u;
inline constexpr std::size_t VehicleDeleteRwObjectVtableSlot = 8u;

[[nodiscard]] constexpr std::uint32_t vehiclePoolIndexFromReference(
    std::int32_t reference) noexcept
{
    return static_cast<std::uint32_t>(reference) >> 8u;
}

[[nodiscard]] constexpr std::uint8_t vehiclePoolStateFromReference(
    std::int32_t reference) noexcept
{
    return static_cast<std::uint8_t>(static_cast<std::uint32_t>(reference) & 0xFFu);
}

// GTA SA 1.0 US vftable addresses. Derived classes inherit one of the
// specialised SetModelIndex implementations; unknown vftables are rejected.
inline constexpr std::uintptr_t VehicleVtableAddress = 0x00871E80u;
inline constexpr std::uintptr_t AutomobileVtableAddress = 0x00871120u;
inline constexpr std::uintptr_t PlaneVtableAddress = 0x00871948u;
inline constexpr std::uintptr_t HeliVtableAddress = 0x00871680u;
inline constexpr std::uintptr_t MonsterTruckVtableAddress = 0x008717D8u;
inline constexpr std::uintptr_t QuadBikeVtableAddress = 0x00871AE8u;
inline constexpr std::uintptr_t TrailerVtableAddress = 0x00871C28u;
inline constexpr std::uintptr_t BikeVtableAddress = 0x00871360u;
inline constexpr std::uintptr_t BmxVtableAddress = 0x00871528u;
inline constexpr std::uintptr_t BoatVtableAddress = 0x008721A0u;
inline constexpr std::uintptr_t TrainVtableAddress = 0x00872370u;

[[nodiscard]] constexpr std::uintptr_t resolveSetModelIndexFunction(
    std::uintptr_t vtable) noexcept
{
    // The generic CVehicle base is intentionally unsupported: require one of
    // the concrete vtables whose setter and DeleteRwObject entries are audited.
    if (vtable == AutomobileVtableAddress
        || vtable == PlaneVtableAddress
        || vtable == HeliVtableAddress
        || vtable == MonsterTruckVtableAddress
        || vtable == QuadBikeVtableAddress
        || vtable == TrailerVtableAddress)
    {
        return AutomobileSetModelIndexAddress;
    }
    if (vtable == BikeVtableAddress || vtable == BmxVtableAddress)
    {
        return BikeSetModelIndexAddress;
    }
    if (vtable == BoatVtableAddress)
    {
        return BoatSetModelIndexAddress;
    }
    if (vtable == TrainVtableAddress)
    {
        return TrainSetModelIndexAddress;
    }
    return 0u;
}
} // namespace custom_vehicle::gta_sa::vehicle
