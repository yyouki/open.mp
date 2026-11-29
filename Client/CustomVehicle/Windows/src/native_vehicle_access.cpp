#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <custom_vehicle_windows_native.hpp>

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>

namespace
{
inline constexpr std::uintptr_t GtaSa10UsImageBase = 0x00400000u;
inline constexpr std::uintptr_t CpoolsGetVehicleAddress = 0x0054FFF0u;
inline constexpr std::size_t EntityModelIndexOffset = 0x22u;
inline constexpr std::size_t EntityInfoOffset = 0x36u;
inline constexpr std::uint8_t EntityTypeMask = 0x07u;
inline constexpr std::uint8_t EntityTypeVehicle = 0x02u;

struct EntityProbeLayout
{
    std::uint8_t reserved_before_model_index[EntityModelIndexOffset];
    std::uint16_t model_index;
    std::uint8_t reserved_before_entity_info[EntityInfoOffset - EntityModelIndexOffset - sizeof(std::uint16_t)];
    std::uint8_t entity_info;
};

struct VehiclePoolLayout
{
    void* storage;
    void* slot_states;
    std::uint32_t capacity;
    std::int32_t last_free_slot;
    std::uint8_t owns_allocations;
    std::uint8_t deal_with_no_memory;
    std::uint8_t reserved[2];
};

inline constexpr std::uint32_t MinimumVehiclePoolCapacity = 110u;
inline constexpr std::uint32_t MaximumVehiclePoolCapacity = 4096u;

static_assert(offsetof(VehiclePoolLayout, storage) == 0x00u);
static_assert(offsetof(VehiclePoolLayout, slot_states) == 0x04u);
static_assert(offsetof(VehiclePoolLayout, capacity) == 0x08u);
static_assert(offsetof(VehiclePoolLayout, last_free_slot) == 0x0Cu);
static_assert(offsetof(VehiclePoolLayout, owns_allocations) == 0x10u);
static_assert(offsetof(VehiclePoolLayout, deal_with_no_memory) == 0x11u);
static_assert(sizeof(VehiclePoolLayout) == 0x14u);

static_assert(offsetof(EntityProbeLayout, model_index) == EntityModelIndexOffset);
static_assert(offsetof(EntityProbeLayout, entity_info) == EntityInfoOffset);
static_assert(sizeof(EntityProbeLayout) == 0x38u);
static_assert(sizeof(void*) == 4u, "GTA SA 1.0 US requires a 32-bit process");

bool isReadableProtection(DWORD protection) noexcept
{
    switch (protection & 0xFFu)
    {
        case PAGE_READONLY:
        case PAGE_READWRITE:
        case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return true;
        default:
            return false;
    }
}

bool isCommittedReadableRange(const void* address, std::size_t size) noexcept
{
    if (address == nullptr || size == 0u)
    {
        return false;
    }

    const auto requested_start = reinterpret_cast<std::uintptr_t>(address);
    if (size > std::numeric_limits<std::uintptr_t>::max() - requested_start)
    {
        return false;
    }
    const auto requested_end = requested_start + size;
    auto cursor = requested_start;

    // Walk each VirtualQuery region so a small object crossing a region boundary
    // is accepted only when every byte remains committed and readable.
    while (cursor < requested_end)
    {
        MEMORY_BASIC_INFORMATION memory_info {};
        if (VirtualQuery(reinterpret_cast<const void*>(cursor), &memory_info, sizeof(memory_info))
            != sizeof(memory_info))
        {
            return false;
        }

        if (memory_info.State != MEM_COMMIT
            || (memory_info.Protect & PAGE_GUARD) != 0u
            || !isReadableProtection(memory_info.Protect))
        {
            return false;
        }

        const auto region_start = reinterpret_cast<std::uintptr_t>(memory_info.BaseAddress);
        const auto region_size = static_cast<std::uintptr_t>(memory_info.RegionSize);
        if (cursor < region_start
            || region_size > std::numeric_limits<std::uintptr_t>::max() - region_start)
        {
            return false;
        }

        const auto region_end = region_start + region_size;
        if (region_end <= cursor)
        {
            return false;
        }

        cursor = region_end < requested_end ? region_end : requested_end;
    }

    return true;
}

bool isExecutableProtection(DWORD protection) noexcept
{
    switch (protection & 0xFFu)
    {
        case PAGE_EXECUTE:
        case PAGE_EXECUTE_READ:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return true;
        default:
            return false;
    }
}

bool hasExpectedGtaExecutableImageLayout() noexcept
{
    // The SDK registers this callback only after its exact SHA-256 profile gate.
    // This local check independently validates the expected PE32 layout and code section.
    const auto module = GetModuleHandleW(nullptr);
    if (module == nullptr
        || reinterpret_cast<std::uintptr_t>(module) != GtaSa10UsImageBase
        || !isCommittedReadableRange(module, sizeof(IMAGE_DOS_HEADER)))
    {
        return false;
    }

    const auto* dos_header = reinterpret_cast<const IMAGE_DOS_HEADER*>(module);
    if (dos_header->e_magic != IMAGE_DOS_SIGNATURE
        || dos_header->e_lfanew < static_cast<LONG>(sizeof(IMAGE_DOS_HEADER))
        || dos_header->e_lfanew > 0x00100000)
    {
        return false;
    }

    const auto nt_offset = static_cast<std::uintptr_t>(dos_header->e_lfanew);
    const auto nt_address = GtaSa10UsImageBase + nt_offset;
    if (!isCommittedReadableRange(
            reinterpret_cast<const void*>(nt_address),
            sizeof(IMAGE_NT_HEADERS32)))
    {
        return false;
    }

    const auto* nt_headers = reinterpret_cast<const IMAGE_NT_HEADERS32*>(nt_address);
    if (nt_headers->Signature != IMAGE_NT_SIGNATURE
        || nt_headers->FileHeader.Machine != IMAGE_FILE_MACHINE_I386
        || nt_headers->OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC
        || nt_headers->OptionalHeader.ImageBase != GtaSa10UsImageBase
        || nt_headers->OptionalHeader.SizeOfImage == 0u)
    {
        return false;
    }

    const auto function_rva = CpoolsGetVehicleAddress - GtaSa10UsImageBase;
    if (function_rva >= nt_headers->OptionalHeader.SizeOfImage)
    {
        return false;
    }

    const auto section_count = nt_headers->FileHeader.NumberOfSections;
    const auto* first_section = IMAGE_FIRST_SECTION(nt_headers);
    const auto section_bytes = static_cast<std::size_t>(section_count) * sizeof(IMAGE_SECTION_HEADER);
    if (section_count == 0u
        || !isCommittedReadableRange(first_section, section_bytes))
    {
        return false;
    }

    bool function_in_executable_section = false;
    for (std::uint16_t index = 0; index < section_count; ++index)
    {
        const auto& section = first_section[index];
        if ((section.Characteristics & IMAGE_SCN_MEM_EXECUTE) == 0u)
        {
            continue;
        }

        const auto section_start = static_cast<std::uint64_t>(section.VirtualAddress);
        const auto section_size = static_cast<std::uint64_t>(
            section.Misc.VirtualSize > section.SizeOfRawData
                ? section.Misc.VirtualSize
                : section.SizeOfRawData);
        const auto section_end = section_start + section_size;
        if (static_cast<std::uint64_t>(function_rva) >= section_start
            && static_cast<std::uint64_t>(function_rva) < section_end)
        {
            function_in_executable_section = true;
            break;
        }
    }

    if (!function_in_executable_section)
    {
        return false;
    }

    MEMORY_BASIC_INFORMATION function_memory {};
    const auto* function_address = reinterpret_cast<const void*>(CpoolsGetVehicleAddress);
    return VirtualQuery(function_address, &function_memory, sizeof(function_memory)) == sizeof(function_memory)
        && function_memory.State == MEM_COMMIT
        && (function_memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0u
        && isExecutableProtection(function_memory.Protect);
}
} // namespace

extern "C" std::int32_t custom_vehicle_windows_native_read_vehicle_model_id(
    std::int32_t gta_vehicle_handle,
    std::int32_t* output_model_id) noexcept
{
    if (output_model_id == nullptr || gta_vehicle_handle <= 0)
    {
        return -1;
    }
    *output_model_id = -1;

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    constexpr std::uintptr_t VehiclePoolPointerAddress = 0x00B74494u;
    const auto* vehicle_pool_pointer = reinterpret_cast<const void*>(VehiclePoolPointerAddress);
    if (!isCommittedReadableRange(vehicle_pool_pointer, sizeof(void*)))
    {
        return -2;
    }

    VehiclePoolLayout vehicle_pool {};
    void* vehicle_pool_address = nullptr;
    std::memcpy(&vehicle_pool_address, vehicle_pool_pointer, sizeof(vehicle_pool_address));
    if (!isCommittedReadableRange(vehicle_pool_address, sizeof(vehicle_pool)))
    {
        return -2;
    }
    std::memcpy(&vehicle_pool, vehicle_pool_address, sizeof(vehicle_pool));
    if (vehicle_pool.capacity < MinimumVehiclePoolCapacity
        || vehicle_pool.capacity > MaximumVehiclePoolCapacity
        || !isCommittedReadableRange(vehicle_pool.storage, 1u)
        || !isCommittedReadableRange(vehicle_pool.slot_states, vehicle_pool.capacity))
    {
        return -2;
    }

    using GetVehicleFunction = void* (__cdecl*)(std::int32_t);
    const auto get_vehicle = reinterpret_cast<GetVehicleFunction>(CpoolsGetVehicleAddress);
    void* vehicle = get_vehicle(gta_vehicle_handle);
    if (!isCommittedReadableRange(vehicle, sizeof(EntityProbeLayout)))
    {
        return 0;
    }

    EntityProbeLayout snapshot {};
    std::memcpy(&snapshot, vehicle, sizeof(snapshot));
    if ((snapshot.entity_info & EntityTypeMask) != EntityTypeVehicle)
    {
        return 0;
    }

    *output_model_id = static_cast<std::int32_t>(snapshot.model_index);
    return 1;
}
