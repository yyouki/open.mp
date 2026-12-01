#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>

#include <custom_vehicle_windows_native.hpp>
#include <custom_vehicle_windows_rw_stream.hpp>
#include <gta_sa_vehicle_model_info_layout.hpp>
#include <custom_vehicle_windows_txd_pool.hpp>

#include <array>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <limits>
#include <new>

namespace
{
inline constexpr std::uintptr_t GtaSa10UsImageBase = 0x00400000u;
inline constexpr std::uintptr_t CpoolsGetVehicleAddress = 0x0054FFF0u;
inline constexpr std::uintptr_t TxdStoreAddTxdSlotAddress = 0x00731C80u;
inline constexpr std::uintptr_t TxdStoreRemoveTxdSlotAddress = 0x00731CD0u;
inline constexpr std::uintptr_t TxdStoreAddRefAddress = 0x00731A00u;
inline constexpr std::uintptr_t TxdStoreRemoveRefAddress = 0x00731A30u;
inline constexpr std::uintptr_t TxdStoreLoadTxdAddress = 0x00731DD0u;
inline constexpr std::uintptr_t TxdStoreRemoveTxdAddress = 0x00731E90u;
inline constexpr std::uintptr_t CStreamingRemoveModelAddress = 0x004089A0u;
inline constexpr std::uintptr_t RwStreamOpenAddress = 0x007ECEF0u;
inline constexpr std::uintptr_t RwStreamCloseAddress = 0x007ECE20u;
inline constexpr std::uintptr_t KeyGenGetUppercaseKeyAddress = 0x0053CF30u;
inline constexpr std::uintptr_t BaseModelInfoAddRefAddress = 0x004C4BA0u;
inline constexpr std::uintptr_t BaseModelInfoRemoveRefAddress = 0x004C4BB0u;
inline constexpr std::uintptr_t BaseModelInfoDeleteCollisionModelAddress = 0x004C4C40u;
inline constexpr std::uintptr_t TxdStorePushCurrentTxdAddress = 0x007316A0u;
inline constexpr std::uintptr_t TxdStorePopCurrentTxdAddress = 0x007316B0u;
inline constexpr std::uintptr_t TxdStoreSetCurrentTxdAddress = 0x007319C0u;
inline constexpr std::uintptr_t CollisionPluginSetModelInfoAddress = 0x0041B350u;
inline constexpr std::uintptr_t VehicleModelInfoUseCommonTxdCallbackAddress = 0x004C75A0u;
inline constexpr std::uintptr_t VehicleModelInfoStopCommonTxdCallbackAddress = 0x004C75C0u;
inline constexpr std::uintptr_t RpClumpStreamReadAddress = 0x0074B420u;
inline constexpr std::uintptr_t RpClumpDestroyAddress = 0x0074A310u;
inline constexpr std::uintptr_t VehicleModelInfoSetClumpAddress = 0x004C95C0u;
inline constexpr std::uintptr_t VehicleModelInfoDeleteRwObjectAddress = 0x004C9890u;
inline constexpr std::uintptr_t VehicleGetRemapIndexAddress = 0x006D0B70u;
inline constexpr std::uintptr_t VehicleSetRemapAddress = 0x006D0C00u;
inline constexpr std::uintptr_t VehicleAddUpgradeAddress = 0x006E3290u;
inline constexpr std::uintptr_t VehicleModelInfoGetNumWheelUpgradesAddress = 0x004C8740u;
inline constexpr std::uintptr_t VehicleModelInfoGetWheelUpgradeAddress = 0x004C8750u;
inline constexpr std::uintptr_t AutomobileSetModelIndexAddress = 0x006A6590u;
inline constexpr std::uintptr_t BikeSetModelIndexAddress = 0x006B8970u;
inline constexpr std::uintptr_t BoatSetModelIndexAddress = 0x006F1140u;
inline constexpr std::uintptr_t TrainSetModelIndexAddress = 0x006F5530u;
inline constexpr std::uintptr_t VehicleStructurePoolPointerAddress = 0x00B4E680u;
inline constexpr std::size_t EntityModelIndexOffset = 0x22u;
inline constexpr std::size_t EntityInfoOffset = 0x36u;
inline constexpr std::uint8_t EntityTypeMask = 0x07u;
inline constexpr std::uint8_t EntityTypeVehicle = 0x02u;
inline constexpr std::size_t EntityRwObjectOffset = 0x18u;

struct EntityProbeLayout
{
    std::uint8_t reserved_before_rw_object[EntityRwObjectOffset];
    std::uint32_t rw_object;
    std::uint8_t reserved_before_model_index[EntityModelIndexOffset - EntityRwObjectOffset - sizeof(std::uint32_t)];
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

struct TxdPoolLayout
{
    void* storage;
    void* slot_states;
    std::uint32_t capacity;
    std::int32_t last_free_slot;
    std::uint8_t owns_allocations;
    std::uint8_t deal_with_no_memory;
    std::uint8_t reserved[2];
};

struct TxdDefProbeLayout
{
    std::uint32_t rw_dictionary;
    std::int16_t reference_count;
    std::int16_t parent_index;
    std::uint32_t name_hash;
};

struct VehicleStructurePoolProbeLayout
{
    void* storage;
    void* slot_states;
    std::uint32_t capacity;
    std::int32_t last_free_slot;
    std::uint8_t owns_allocations;
    std::uint8_t deal_with_no_memory;
    std::uint8_t reserved[2];
};

struct StreamingInfoProbeLayout
{
    std::int16_t next_index;
    std::int16_t previous_index;
    std::int16_t next_index_on_cd;
    std::uint8_t flags;
    std::uint8_t image_id;
    std::uint32_t cd_offset;
    std::uint32_t cd_size;
    std::uint8_t load_state;
    std::uint8_t reserved[3];
};

inline constexpr std::size_t PhysicalLayoutSize = 0x138u;
inline constexpr std::size_t VehicleAudioLayoutSize = 0x24Cu;
inline constexpr std::size_t VehicleHandlingPointerBytes = 2u * sizeof(void*);
inline constexpr std::size_t VehicleHandlingFlagsSize = 0x04u;
inline constexpr std::size_t VehicleAutoPilotLayoutSize = 0x98u;
inline constexpr std::size_t VehicleFlagsUnionSize = 0x08u;
inline constexpr std::size_t VehicleCreationTimeSize = 0x04u;
inline constexpr std::size_t VehicleColourBytes = 4u;
inline constexpr std::size_t VehicleExtrasOffset =
    PhysicalLayoutSize + VehicleAudioLayoutSize + VehicleHandlingPointerBytes
    + VehicleHandlingFlagsSize + VehicleAutoPilotLayoutSize + VehicleFlagsUnionSize
    + VehicleCreationTimeSize + VehicleColourBytes;
inline constexpr std::size_t VehicleUpgradeModelsOffset = VehicleExtrasOffset + 2u;
inline constexpr std::size_t VehicleUpgradeModelCount = 15u;
inline constexpr std::size_t VehicleUpgradeModelBytes =
    VehicleUpgradeModelCount * sizeof(std::int16_t);

struct VehicleUpgradeStateLayout
{
    std::uint8_t extras[2];
    std::int16_t upgrade_models[VehicleUpgradeModelCount];
};

inline constexpr std::int32_t VehicleUpgradeInvalidModelId = -1;
inline constexpr std::int32_t VehicleWheelUpgradeModId = 2;
inline constexpr std::uint32_t VehicleUsesDummyFlag = 1u << 8;
inline constexpr std::uint32_t VehicleModIdMask = 0x1Fu << 10;

inline constexpr std::uintptr_t TxdPoolPointerAddress = 0x00C8800Cu;
inline constexpr std::uintptr_t StreamingInfoTableAddress = 0x008E4CC0u;
inline constexpr std::uint32_t TxdPoolExpectedCapacity = 5000u;
inline constexpr std::int32_t FirstTxdStreamingResourceId = 20000;
inline constexpr std::int32_t TxdPoolSlotCount = 5000;
inline constexpr std::int32_t StreamingInfoEntryCount = 26316;
inline constexpr std::uint8_t PoolSlotEmptyMask = 0x80u;
inline constexpr std::uint8_t StreamingLoadStateNotLoaded = 0u;
inline constexpr std::uint8_t StreamingLoadStateLoaded = 1u;
inline constexpr std::size_t MaximumTxdMemoryBytes = 512u * 1024u * 1024u;

struct BackendTxdSlotOwnership
{
    bool owned = false;
    std::uint32_t name_hash = 0u;
    std::int32_t custom_model_id = -1;
    bool loaded = false;
    bool loader_reference_held = false;
};

inline constexpr std::int32_t FirstCustomVehicleModelId = 30001;
inline constexpr std::int32_t LastCustomVehicleModelId = 32767;
inline constexpr std::size_t CustomVehicleModelCount =
    static_cast<std::size_t>(LastCustomVehicleModelId - FirstCustomVehicleModelId + 1);

struct BackendVehicleModelInfoOwnership
{
    bool owned = false;
    std::int32_t custom_model_id = -1;
    std::int32_t native_model_slot = -1;
    std::int32_t base_model_id = -1;
    void* source_model_info = nullptr;
    bool source_reference_held = false;
    std::uint32_t shared_collision_model = 0u;
    std::uint16_t shared_collision_flags = 0u;
    bool clump_attached = false;
    void* pending_unattached_clump = nullptr;
    custom_vehicle::gta_sa::VehicleModelInfoLayout* clone = nullptr;
};

// Native ownership ledgers are accessed only by the verified GTA game thread.
std::array<BackendTxdSlotOwnership, TxdPoolSlotCount> AllocatedTxdSlotsByThisBackend {};
std::array<BackendVehicleModelInfoOwnership, CustomVehicleModelCount>
    AllocatedVehicleModelInfoByThisBackend {};

static_assert(sizeof(TxdPoolLayout) == 0x14u);
static_assert(offsetof(TxdPoolLayout, storage) == 0x00u);
static_assert(offsetof(TxdPoolLayout, slot_states) == 0x04u);
static_assert(offsetof(TxdPoolLayout, capacity) == 0x08u);
static_assert(offsetof(TxdPoolLayout, last_free_slot) == 0x0Cu);
static_assert(offsetof(TxdPoolLayout, owns_allocations) == 0x10u);
static_assert(offsetof(TxdPoolLayout, deal_with_no_memory) == 0x11u);
static_assert(sizeof(TxdDefProbeLayout) == 0x0Cu);
static_assert(sizeof(StreamingInfoProbeLayout) == 0x14u);
static_assert(sizeof(VehicleStructurePoolProbeLayout) == 0x14u);
static_assert(offsetof(VehicleStructurePoolProbeLayout, storage) == 0x00u);
static_assert(offsetof(VehicleStructurePoolProbeLayout, slot_states) == 0x04u);
static_assert(offsetof(VehicleStructurePoolProbeLayout, capacity) == 0x08u);
static_assert(offsetof(VehicleStructurePoolProbeLayout, last_free_slot) == 0x0Cu);
static_assert(offsetof(VehicleStructurePoolProbeLayout, owns_allocations) == 0x10u);
static_assert(offsetof(VehicleStructurePoolProbeLayout, deal_with_no_memory) == 0x11u);
static_assert(sizeof(custom_vehicle::gta_sa::VehicleModelInfoLayout) == 0x308u);
static_assert(sizeof(custom_vehicle::gta_sa::VehicleStructureLayout) == 0x314u);
static_assert(FirstTxdStreamingResourceId + TxdPoolSlotCount <= StreamingInfoEntryCount);

inline constexpr std::uint32_t MinimumVehiclePoolCapacity = 110u;
inline constexpr std::uint32_t MaximumVehiclePoolCapacity = 4096u;
inline constexpr std::uint32_t VehicleStructurePoolExpectedCapacity = 50u;
inline constexpr std::int32_t FirstDynamicVehicleModelInfoSlot = 612;
inline constexpr std::int32_t LastVehicleModelInfoSlot =
    static_cast<std::int32_t>(custom_vehicle::gta_sa::ModelInfoPointerTableCount - 1u);

static_assert(offsetof(VehiclePoolLayout, storage) == 0x00u);
static_assert(offsetof(VehiclePoolLayout, slot_states) == 0x04u);
static_assert(offsetof(VehiclePoolLayout, capacity) == 0x08u);
static_assert(offsetof(VehiclePoolLayout, last_free_slot) == 0x0Cu);
static_assert(offsetof(VehiclePoolLayout, owns_allocations) == 0x10u);
static_assert(offsetof(VehiclePoolLayout, deal_with_no_memory) == 0x11u);
static_assert(sizeof(VehiclePoolLayout) == 0x14u);

static_assert(offsetof(EntityProbeLayout, rw_object) == EntityRwObjectOffset);
static_assert(offsetof(EntityProbeLayout, model_index) == EntityModelIndexOffset);
static_assert(offsetof(EntityProbeLayout, entity_info) == EntityInfoOffset);
static_assert(sizeof(EntityProbeLayout) == 0x38u);
static_assert(VehicleExtrasOffset == 0x438u);
static_assert(VehicleUpgradeModelsOffset == 0x43Au);
static_assert(sizeof(VehicleUpgradeStateLayout) == 0x20u);
static_assert(VehicleUpgradeModelBytes == 0x1Eu);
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

bool isWritableProtection(DWORD protection) noexcept
{
    switch (protection & 0xFFu)
    {
        case PAGE_READWRITE:
        case PAGE_WRITECOPY:
        case PAGE_EXECUTE_READWRITE:
        case PAGE_EXECUTE_WRITECOPY:
            return true;
        default:
            return false;
    }
}

bool isCommittedWritableRange(const void* address, std::size_t size) noexcept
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
            || !isWritableProtection(memory_info.Protect))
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

bool isExecutableImageFunction(
    const IMAGE_NT_HEADERS32& nt_headers,
    const IMAGE_SECTION_HEADER* sections,
    std::uint16_t section_count,
    std::uintptr_t address) noexcept
{
    if (address < GtaSa10UsImageBase)
    {
        return false;
    }

    const auto function_rva = address - GtaSa10UsImageBase;
    if (function_rva >= nt_headers.OptionalHeader.SizeOfImage)
    {
        return false;
    }

    bool function_in_executable_section = false;
    for (std::uint16_t index = 0; index < section_count; ++index)
    {
        const auto& section = sections[index];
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
    const auto* function_address = reinterpret_cast<const void*>(address);
    return VirtualQuery(function_address, &function_memory, sizeof(function_memory)) == sizeof(function_memory)
        && function_memory.State == MEM_COMMIT
        && (function_memory.Protect & (PAGE_GUARD | PAGE_NOACCESS)) == 0u
        && isExecutableProtection(function_memory.Protect);
}

bool hasExpectedGtaExecutableImageLayout() noexcept
{
    // The SDK registers this callback only after its exact SHA-256 profile gate.
    // This local check independently validates the expected PE32 layout and every
    // native entry point used by the Windows x86 backend.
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

    const auto section_count = nt_headers->FileHeader.NumberOfSections;
    const auto* first_section = IMAGE_FIRST_SECTION(nt_headers);
    const auto section_bytes = static_cast<std::size_t>(section_count) * sizeof(IMAGE_SECTION_HEADER);
    if (section_count == 0u
        || !isCommittedReadableRange(first_section, section_bytes))
    {
        return false;
    }

    return isExecutableImageFunction(
            *nt_headers, first_section, section_count, CpoolsGetVehicleAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TxdStoreAddTxdSlotAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TxdStoreRemoveTxdSlotAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TxdStoreAddRefAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TxdStoreRemoveRefAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TxdStoreLoadTxdAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TxdStoreRemoveTxdAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, CStreamingRemoveModelAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, RwStreamOpenAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, RwStreamCloseAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, KeyGenGetUppercaseKeyAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, BaseModelInfoAddRefAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, BaseModelInfoRemoveRefAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, BaseModelInfoDeleteCollisionModelAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TxdStorePushCurrentTxdAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TxdStorePopCurrentTxdAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TxdStoreSetCurrentTxdAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, CollisionPluginSetModelInfoAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, VehicleModelInfoUseCommonTxdCallbackAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, VehicleModelInfoStopCommonTxdCallbackAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, RpClumpStreamReadAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, RpClumpDestroyAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, VehicleModelInfoSetClumpAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, VehicleModelInfoDeleteRwObjectAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, AutomobileSetModelIndexAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, BikeSetModelIndexAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, BoatSetModelIndexAddress)
        && isExecutableImageFunction(
            *nt_headers, first_section, section_count, TrainSetModelIndexAddress)
        && isExecutableImageFunction(
            *nt_headers,
            first_section,
            section_count,
            VehicleGetRemapIndexAddress)
        && isExecutableImageFunction(
            *nt_headers,
            first_section,
            section_count,
            VehicleSetRemapAddress)
        && isExecutableImageFunction(
            *nt_headers,
            first_section,
            section_count,
            VehicleAddUpgradeAddress)
        && isExecutableImageFunction(
            *nt_headers,
            first_section,
            section_count,
            VehicleModelInfoGetNumWheelUpgradesAddress)
        && isExecutableImageFunction(
            *nt_headers,
            first_section,
            section_count,
            VehicleModelInfoGetWheelUpgradeAddress)
        && isExecutableImageFunction(
            *nt_headers,
            first_section,
            section_count,
            custom_vehicle::gta_sa::VehicleEntityDeleteRwObjectAddress);
}

bool readValidatedTxdPool(TxdPoolLayout& output) noexcept
{
    const auto* pool_pointer_address = reinterpret_cast<const void*>(TxdPoolPointerAddress);
    if (!isCommittedReadableRange(pool_pointer_address, sizeof(void*)))
    {
        return false;
    }

    void* pool_address = nullptr;
    std::memcpy(&pool_address, pool_pointer_address, sizeof(pool_address));
    if (!isCommittedReadableRange(pool_address, sizeof(TxdPoolLayout)))
    {
        return false;
    }

    TxdPoolLayout pool {};
    std::memcpy(&pool, pool_address, sizeof(pool));
    if (pool.capacity != TxdPoolExpectedCapacity
        || pool.last_free_slot < -1
        || pool.last_free_slot >= static_cast<std::int32_t>(TxdPoolExpectedCapacity))
    {
        return false;
    }

    constexpr std::size_t TxdPoolStorageBytes =
        static_cast<std::size_t>(TxdPoolExpectedCapacity) * sizeof(TxdDefProbeLayout);
    if (!isCommittedWritableRange(pool.storage, TxdPoolStorageBytes)
        || !isCommittedWritableRange(pool.slot_states, TxdPoolExpectedCapacity))
    {
        return false;
    }

    output = pool;
    return true;
}

bool getTxdStreamingInfoAddress(
    std::int32_t txd_pool_slot,
    StreamingInfoProbeLayout*& output) noexcept
{
    output = nullptr;
    if (txd_pool_slot < 0 || txd_pool_slot >= TxdPoolSlotCount)
    {
        return false;
    }

    const auto resource_id = FirstTxdStreamingResourceId + txd_pool_slot;
    if (resource_id < 0 || resource_id >= StreamingInfoEntryCount)
    {
        return false;
    }

    const auto streaming_offset =
        static_cast<std::size_t>(resource_id) * sizeof(StreamingInfoProbeLayout);
    if (streaming_offset > std::numeric_limits<std::uintptr_t>::max() - StreamingInfoTableAddress)
    {
        return false;
    }

    auto* streaming_info_address = reinterpret_cast<void*>(StreamingInfoTableAddress + streaming_offset);
    if (!isCommittedWritableRange(streaming_info_address, sizeof(StreamingInfoProbeLayout)))
    {
        return false;
    }

    output = static_cast<StreamingInfoProbeLayout*>(streaming_info_address);
    return true;
}

bool isTxdStreamingInfoInitialized(std::int32_t txd_pool_slot) noexcept
{
    StreamingInfoProbeLayout* streaming_info_address = nullptr;
    if (!getTxdStreamingInfoAddress(txd_pool_slot, streaming_info_address))
    {
        return false;
    }

    StreamingInfoProbeLayout streaming_info {};
    std::memcpy(&streaming_info, streaming_info_address, sizeof(streaming_info));
    return streaming_info.next_index == -1
        && streaming_info.previous_index == -1
        && streaming_info.next_index_on_cd == -1
        && streaming_info.flags == 0u
        && streaming_info.image_id == 0u
        && streaming_info.cd_offset == 0u
        && streaming_info.cd_size == 0u
        && streaming_info.load_state == StreamingLoadStateNotLoaded;
}

bool isTxdStreamingInfoLoadedFromMemory(std::int32_t txd_pool_slot) noexcept
{
    StreamingInfoProbeLayout* streaming_info_address = nullptr;
    if (!getTxdStreamingInfoAddress(txd_pool_slot, streaming_info_address))
    {
        return false;
    }

    StreamingInfoProbeLayout streaming_info {};
    std::memcpy(&streaming_info, streaming_info_address, sizeof(streaming_info));
    return streaming_info.next_index == -1
        && streaming_info.previous_index == -1
        && streaming_info.next_index_on_cd == -1
        && streaming_info.flags == 0u
        && streaming_info.image_id == 0u
        && streaming_info.cd_offset == 0u
        && streaming_info.cd_size == 0u
        && streaming_info.load_state == StreamingLoadStateLoaded;
}

bool readTxdSlotDefinition(
    const TxdPoolLayout& pool,
    std::int32_t txd_pool_slot,
    TxdDefProbeLayout& output) noexcept
{
    if (txd_pool_slot < 0 || txd_pool_slot >= static_cast<std::int32_t>(pool.capacity))
    {
        return false;
    }

    const auto storage_start = reinterpret_cast<std::uintptr_t>(pool.storage);
    const auto slot_offset = static_cast<std::size_t>(txd_pool_slot) * sizeof(TxdDefProbeLayout);
    if (slot_offset > std::numeric_limits<std::uintptr_t>::max() - storage_start)
    {
        return false;
    }

    const auto* slot_address = reinterpret_cast<const void*>(storage_start + slot_offset);
    if (!isCommittedReadableRange(slot_address, sizeof(TxdDefProbeLayout)))
    {
        return false;
    }

    std::memcpy(&output, slot_address, sizeof(output));
    return true;
}

std::int32_t findNextFreeTxdPoolSlot(const TxdPoolLayout& pool) noexcept
{
    const auto* slot_states = static_cast<const std::uint8_t*>(pool.slot_states);
    return custom_vehicle::gta_sa::detail::findTxdPoolFreeSlot(
        static_cast<std::int32_t>(pool.capacity),
        pool.last_free_slot,
        [slot_states](std::int32_t index) noexcept {
            return (slot_states[index] & PoolSlotEmptyMask) != 0u;
        });
}

bool findBackendTxdSlot(
    std::int32_t custom_model_id,
    std::int32_t& output_txd_pool_slot,
    BackendTxdSlotOwnership*& output_ownership) noexcept
{
    output_txd_pool_slot = -1;
    output_ownership = nullptr;
    for (std::int32_t slot = 0; slot < TxdPoolSlotCount; ++slot)
    {
        auto& ownership = AllocatedTxdSlotsByThisBackend[static_cast<std::size_t>(slot)];
        if (ownership.owned && ownership.custom_model_id == custom_model_id)
        {
            output_txd_pool_slot = slot;
            output_ownership = &ownership;
            return true;
        }
    }
    return false;
}

bool isAllocatedTxdSlotEmptyAndSafe(
    const TxdPoolLayout& pool,
    std::int32_t txd_pool_slot,
    std::uint32_t expected_name_hash) noexcept
{
    if (txd_pool_slot < 0 || txd_pool_slot >= static_cast<std::int32_t>(pool.capacity))
    {
        return false;
    }

    const auto* slot_states = static_cast<const std::uint8_t*>(pool.slot_states);
    if ((slot_states[txd_pool_slot] & PoolSlotEmptyMask) != 0u)
    {
        return false;
    }

    TxdDefProbeLayout definition {};
    return readTxdSlotDefinition(pool, txd_pool_slot, definition)
        && definition.rw_dictionary == 0u
        && definition.reference_count == 0
        && definition.parent_index == -1
        && definition.name_hash == expected_name_hash
        && isTxdStreamingInfoInitialized(txd_pool_slot);
}
} // namespace

namespace
{
bool readVehicleStructurePool(
    VehicleStructurePoolProbeLayout& output,
    std::uint8_t*& output_slot_states) noexcept
{
    output = VehicleStructurePoolProbeLayout {};
    output_slot_states = nullptr;

    const auto* pointer_address =
        reinterpret_cast<const void*>(VehicleStructurePoolPointerAddress);
    if (!isCommittedReadableRange(pointer_address, sizeof(void*)))
    {
        return false;
    }

    void* pool_address = nullptr;
    std::memcpy(&pool_address, pointer_address, sizeof(pool_address));
    if (!isCommittedReadableRange(pool_address, sizeof(VehicleStructurePoolProbeLayout)))
    {
        return false;
    }

    VehicleStructurePoolProbeLayout pool {};
    std::memcpy(&pool, pool_address, sizeof(pool));
    if (pool.capacity != VehicleStructurePoolExpectedCapacity
        || pool.last_free_slot < -1
        || pool.last_free_slot >= static_cast<std::int32_t>(VehicleStructurePoolExpectedCapacity)
        || pool.owns_allocations != 1u
        || pool.deal_with_no_memory > 1u)
    {
        return false;
    }

    constexpr std::size_t storage_bytes =
        static_cast<std::size_t>(VehicleStructurePoolExpectedCapacity)
        * sizeof(custom_vehicle::gta_sa::VehicleStructureLayout);
    if (!isCommittedWritableRange(pool.storage, storage_bytes)
        || !isCommittedWritableRange(pool.slot_states, VehicleStructurePoolExpectedCapacity))
    {
        return false;
    }

    output = pool;
    output_slot_states = static_cast<std::uint8_t*>(pool.slot_states);
    return true;
}
} // namespace

namespace
{
bool isModelStreamingInfoInitialized(std::int32_t native_model_slot) noexcept
{
    if (native_model_slot < 0
        || native_model_slot >= StreamingInfoEntryCount)
    {
        return false;
    }

    const auto offset =
        static_cast<std::size_t>(native_model_slot) * sizeof(StreamingInfoProbeLayout);
    if (offset > std::numeric_limits<std::uintptr_t>::max() - StreamingInfoTableAddress)
    {
        return false;
    }

    const auto* info_address =
        reinterpret_cast<const void*>(StreamingInfoTableAddress + offset);
    if (!isCommittedReadableRange(info_address, sizeof(StreamingInfoProbeLayout)))
    {
        return false;
    }

    StreamingInfoProbeLayout info {};
    std::memcpy(&info, info_address, sizeof(info));
    return info.next_index == -1
        && info.previous_index == -1
        && info.next_index_on_cd == -1
        && info.flags == 0u
        && info.image_id == 0u
        && info.cd_offset == 0u
        && info.cd_size == 0u
        && info.load_state == StreamingLoadStateNotLoaded;
}
} // namespace

extern "C" std::int32_t custom_vehicle_windows_native_is_model_info_slot_vacant(
    std::int32_t native_model_slot) noexcept
{
    if (native_model_slot < FirstDynamicVehicleModelInfoSlot
        || native_model_slot > LastVehicleModelInfoSlot)
    {
        return -1;
    }
    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    constexpr std::uintptr_t table_base =
        custom_vehicle::gta_sa::ModelInfoPointerTableAddress;
    const auto offset = static_cast<std::uintptr_t>(native_model_slot) * sizeof(void*);
    if (offset > std::numeric_limits<std::uintptr_t>::max() - table_base)
    {
        return -2;
    }

    const auto* slot_address = reinterpret_cast<const void*>(table_base + offset);
    if (!isCommittedReadableRange(slot_address, sizeof(void*)))
    {
        return -2;
    }

    void* model_info = nullptr;
    std::memcpy(&model_info, slot_address, sizeof(model_info));
    if (model_info != nullptr)
    {
        return 0;
    }

    // The same numeric ID indexes CStreamingInfo. A null model-info pointer is
    // not vacant if streaming still has archive metadata, list links, flags, or
    // a pending/loaded state for this slot.
    return isModelStreamingInfoInitialized(native_model_slot) ? 1 : 0;
}

extern "C" std::int32_t custom_vehicle_windows_native_get_vehicle_structure_pool_status(
    std::int32_t* output_capacity,
    std::int32_t* output_free_slots) noexcept
{
    if (output_capacity == nullptr
        || output_free_slots == nullptr
        || !isCommittedWritableRange(output_capacity, sizeof(*output_capacity))
        || !isCommittedWritableRange(output_free_slots, sizeof(*output_free_slots))
        || output_capacity == output_free_slots)
    {
        return -1;
    }
    *output_capacity = 0;
    *output_free_slots = 0;

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    VehicleStructurePoolProbeLayout pool {};
    std::uint8_t* slot_states = nullptr;
    if (!readVehicleStructurePool(pool, slot_states))
    {
        return 0;
    }

    std::int32_t free_slots = 0;
    for (std::uint32_t index = 0; index < pool.capacity; ++index)
    {
        if ((slot_states[index] & PoolSlotEmptyMask) != 0u)
        {
            ++free_slots;
        }
    }

    *output_capacity = static_cast<std::int32_t>(pool.capacity);
    *output_free_slots = free_slots;
    return 1;
}

namespace
{
std::size_t customVehicleModelOwnershipIndex(std::int32_t custom_model_id) noexcept
{
    return static_cast<std::size_t>(custom_model_id - FirstCustomVehicleModelId);
}

bool readModelInfoPointer(
    std::int32_t native_model_slot,
    void*& output_model_info,
    bool require_writable_slot) noexcept
{
    output_model_info = nullptr;
    // This low-level reader accepts any valid table index so it can read
    // stock base models (400-611) as well as dynamic destinations. Public
    // create/destroy APIs enforce the narrower dynamic-slot range themselves.
    if (native_model_slot < 0 || native_model_slot > LastVehicleModelInfoSlot)
    {
        return false;
    }

    constexpr std::uintptr_t table_base =
        custom_vehicle::gta_sa::ModelInfoPointerTableAddress;
    const auto offset = static_cast<std::uintptr_t>(native_model_slot) * sizeof(void*);
    if (offset > std::numeric_limits<std::uintptr_t>::max() - table_base)
    {
        return false;
    }

    void* const entry_address = reinterpret_cast<void*>(table_base + offset);
    const bool accessible = require_writable_slot
        ? isCommittedWritableRange(entry_address, sizeof(void*))
        : isCommittedReadableRange(entry_address, sizeof(void*));
    if (!accessible)
    {
        return false;
    }

    std::memcpy(&output_model_info, entry_address, sizeof(output_model_info));
    return true;
}

bool readVehicleBaseModelInfo(
    std::int32_t base_model_id,
    custom_vehicle::gta_sa::VehicleModelInfoLayout*& output_model_info,
    std::uint16_t& output_reference_count) noexcept
{
    output_model_info = nullptr;
    output_reference_count = 0;

    // The custom vehicle manifest permits a stock vehicle model as the clone source.
    if (base_model_id < 400 || base_model_id > 611)
    {
        return false;
    }

    void* source_address = nullptr;
    if (!readModelInfoPointer(base_model_id, source_address, false)
        || source_address == nullptr
        || !isCommittedReadableRange(
            source_address, sizeof(custom_vehicle::gta_sa::VehicleModelInfoLayout)))
    {
        return false;
    }

    auto* source = static_cast<custom_vehicle::gta_sa::VehicleModelInfoLayout*>(source_address);
    custom_vehicle::gta_sa::VehicleModelInfoLayout snapshot {};
    std::memcpy(&snapshot, source, sizeof(snapshot));

    const auto& model_base = snapshot.clump_model_info.base;
    if (model_base.vtable != custom_vehicle::gta_sa::VehicleModelInfoVTableAddress
        || snapshot.vehicle_type < 0
        || snapshot.vehicle_type >= 12
        || model_base.reference_count == std::numeric_limits<std::uint16_t>::max()
        || model_base.collision_model == 0u
        || !isCommittedReadableRange(
            reinterpret_cast<const void*>(static_cast<std::uintptr_t>(model_base.collision_model)),
            0x30u))
    {
        return false;
    }

    const std::int16_t source_txd_slot = model_base.texture_dictionary_index;
    if (source_txd_slot < 0 || source_txd_slot >= TxdPoolSlotCount)
    {
        return false;
    }

    TxdPoolLayout txd_pool {};
    TxdDefProbeLayout source_txd {};
    if (!readValidatedTxdPool(txd_pool)
        || (static_cast<const std::uint8_t*>(txd_pool.slot_states)[source_txd_slot] & PoolSlotEmptyMask) != 0u
        || !readTxdSlotDefinition(txd_pool, source_txd_slot, source_txd)
        || source_txd.rw_dictionary == 0u
        || source_txd.reference_count < 0
        || source_txd.reference_count == std::numeric_limits<std::int16_t>::max()
        || !isTxdStreamingInfoLoadedFromMemory(source_txd_slot))
    {
        return false;
    }

    output_model_info = source;
    output_reference_count = model_base.reference_count;
    return true;
}

bool customModelHasLoadedTxd(
    std::int32_t custom_model_id,
    std::int32_t& output_txd_pool_slot) noexcept
{
    output_txd_pool_slot = -1;
    BackendTxdSlotOwnership* ownership = nullptr;
    if (!findBackendTxdSlot(custom_model_id, output_txd_pool_slot, ownership)
        || ownership == nullptr
        || !ownership->owned
        || ownership->custom_model_id != custom_model_id
        || !ownership->loaded
        || !ownership->loader_reference_held)
    {
        return false;
    }

    TxdPoolLayout pool {};
    TxdDefProbeLayout definition {};
    return readValidatedTxdPool(pool)
        && readTxdSlotDefinition(pool, output_txd_pool_slot, definition)
        && definition.name_hash == ownership->name_hash
        && definition.rw_dictionary != 0u
        && definition.reference_count >= 1
        && definition.parent_index == -1
        && isTxdStreamingInfoLoadedFromMemory(output_txd_pool_slot);
}
} // namespace

extern "C" std::int32_t custom_vehicle_windows_native_create_vehicle_model_info(
    std::int32_t custom_model_id,
    std::int32_t native_model_slot,
    std::int32_t base_model_id) noexcept
{
    if (custom_model_id < FirstCustomVehicleModelId
        || custom_model_id > LastCustomVehicleModelId
        || native_model_slot < FirstDynamicVehicleModelInfoSlot
        || native_model_slot > LastVehicleModelInfoSlot
        || base_model_id < 400
        || base_model_id > 611)
    {
        return -1;
    }

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    auto& ownership =
        AllocatedVehicleModelInfoByThisBackend[customVehicleModelOwnershipIndex(custom_model_id)];
    if (ownership.owned)
    {
        void* current_model_info = nullptr;
        if (ownership.custom_model_id == custom_model_id
            && ownership.native_model_slot == native_model_slot
            && ownership.base_model_id == base_model_id
            && ownership.source_reference_held
            && ownership.clone != nullptr
            && ownership.source_model_info != nullptr
            && readModelInfoPointer(native_model_slot, current_model_info, false)
            && current_model_info == ownership.clone)
        {
            return 2;
        }
        return -3;
    }

    if (custom_vehicle_windows_native_is_model_info_slot_vacant(native_model_slot) != 1)
    {
        return 0;
    }

    std::int32_t txd_pool_slot = -1;
    if (!customModelHasLoadedTxd(custom_model_id, txd_pool_slot))
    {
        return 0;
    }

    custom_vehicle::gta_sa::VehicleModelInfoLayout* source_model_info = nullptr;
    std::uint16_t source_reference_count = 0;
    if (!readVehicleBaseModelInfo(base_model_id, source_model_info, source_reference_count))
    {
        return 0;
    }

    auto* clone = new (std::nothrow) custom_vehicle::gta_sa::VehicleModelInfoLayout {};
    if (clone == nullptr)
    {
        return 0;
    }

    custom_vehicle::gta_sa::VehicleModelInfoLayout source_snapshot {};
    std::memcpy(&source_snapshot, source_model_info, sizeof(source_snapshot));
    if (!custom_vehicle::gta_sa::prepareVehicleModelInfoClone(
            source_snapshot,
            static_cast<std::int16_t>(txd_pool_slot),
            *clone))
    {
        delete clone;
        return -3;
    }

    // Give the new registry entry a distinct model-name key; all other vehicle
    // properties remain copied from the selected stock base model.
    char custom_model_name[32] {};
    const int name_length = std::snprintf(
        custom_model_name,
        sizeof(custom_model_name),
        "CV_%d",
        custom_model_id);
    if (name_length <= 0 || static_cast<std::size_t>(name_length) >= sizeof(custom_model_name))
    {
        delete clone;
        return -3;
    }

    using GetUppercaseKeyFunction = std::uint32_t (__cdecl*)(const char*);
    const auto get_uppercase_key =
        reinterpret_cast<GetUppercaseKeyFunction>(KeyGenGetUppercaseKeyAddress);
    clone->clump_model_info.base.model_name_hash = get_uppercase_key(custom_model_name);

    using ModelInfoReferenceFunction = void (__thiscall*)(void*);
    const auto add_model_reference =
        reinterpret_cast<ModelInfoReferenceFunction>(BaseModelInfoAddRefAddress);
    const auto remove_model_reference =
        reinterpret_cast<ModelInfoReferenceFunction>(BaseModelInfoRemoveRefAddress);

    add_model_reference(source_model_info);
    custom_vehicle::gta_sa::VehicleModelInfoLayout source_after_add {};
    std::memcpy(&source_after_add, source_model_info, sizeof(source_after_add));
    const auto expected_source_reference_count =
        static_cast<std::uint16_t>(source_reference_count + 1u);
    if (source_after_add.clump_model_info.base.reference_count != expected_source_reference_count)
    {
        remove_model_reference(source_model_info);
        delete clone;
        return -3;
    }

    // Re-check both native table and streaming metadata immediately before publishing.
    if (custom_vehicle_windows_native_is_model_info_slot_vacant(native_model_slot) != 1)
    {
        remove_model_reference(source_model_info);
        delete clone;
        return 0;
    }

    void* table_entry = nullptr;
    if (!readModelInfoPointer(native_model_slot, table_entry, true) || table_entry != nullptr)
    {
        remove_model_reference(source_model_info);
        delete clone;
        return -2;
    }

    constexpr std::uintptr_t table_base =
        custom_vehicle::gta_sa::ModelInfoPointerTableAddress;
    const auto table_offset = static_cast<std::uintptr_t>(native_model_slot) * sizeof(void*);
    if (table_offset > std::numeric_limits<std::uintptr_t>::max() - table_base)
    {
        remove_model_reference(source_model_info);
        delete clone;
        return -2;
    }

    auto* table_entry_address = reinterpret_cast<void*>(table_base + table_offset);
    std::memcpy(table_entry_address, &clone, sizeof(clone));

    ownership.owned = true;
    ownership.custom_model_id = custom_model_id;
    ownership.native_model_slot = native_model_slot;
    ownership.base_model_id = base_model_id;
    ownership.source_model_info = source_model_info;
    ownership.source_reference_held = true;
    ownership.shared_collision_model = clone->clump_model_info.base.collision_model;
    ownership.shared_collision_flags = static_cast<std::uint16_t>(
        clone->clump_model_info.base.flags
        & (custom_vehicle::gta_sa::BaseModelInfoDontWriteZBufferFlag
            | custom_vehicle::gta_sa::BaseModelInfoOwnsCollisionModelFlag
            | custom_vehicle::gta_sa::ClumpModelInfoOwnsLoadedCollisionFlag
            | custom_vehicle::gta_sa::BaseModelInfoIsLodFlag));
    ownership.clump_attached = false;
    ownership.clone = clone;

    return 1;
}

extern "C" std::int32_t custom_vehicle_windows_native_destroy_vehicle_model_info(
    std::int32_t custom_model_id,
    std::int32_t native_model_slot) noexcept
{
    if (custom_model_id < FirstCustomVehicleModelId
        || custom_model_id > LastCustomVehicleModelId
        || native_model_slot < FirstDynamicVehicleModelInfoSlot
        || native_model_slot > LastVehicleModelInfoSlot)
    {
        return -1;
    }

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    auto& ownership =
        AllocatedVehicleModelInfoByThisBackend[customVehicleModelOwnershipIndex(custom_model_id)];
    if (!ownership.owned)
    {
        void* current_model_info = nullptr;
        return readModelInfoPointer(native_model_slot, current_model_info, false)
                && current_model_info == nullptr
                && isModelStreamingInfoInitialized(native_model_slot)
            ? 1
            : 0;
    }

    if (ownership.custom_model_id != custom_model_id
        || ownership.native_model_slot != native_model_slot
        || ownership.clone == nullptr
        || ownership.source_model_info == nullptr
        || !ownership.source_reference_held)
    {
        return -3;
    }

    auto* clone = ownership.clone;
    if (!isCommittedReadableRange(clone, sizeof(*clone)))
    {
        return -2;
    }

    custom_vehicle::gta_sa::VehicleModelInfoLayout clone_snapshot {};
    std::memcpy(&clone_snapshot, clone, sizeof(clone_snapshot));
    if (clone_snapshot.clump_model_info.base.renderware_object != 0u
        || clone_snapshot.vehicle_structure != nullptr
        || ownership.clump_attached
        || ownership.pending_unattached_clump != nullptr
        || clone_snapshot.clump_model_info.base.collision_model
            != ownership.shared_collision_model)
    {
        // A clone with a clump, vehicle structure, or unreturned private
        // collision resource must pass the native DFF unload stage first.
        return 0;
    }

    void* current_model_info = nullptr;
    if (!readModelInfoPointer(native_model_slot, current_model_info, true)
        || current_model_info != clone
        || !isModelStreamingInfoInitialized(native_model_slot))
    {
        return 0;
    }

    void* current_base_model_info = nullptr;
    if (!readModelInfoPointer(ownership.base_model_id, current_base_model_info, false)
        || current_base_model_info != ownership.source_model_info
        || !isCommittedReadableRange(
            ownership.source_model_info, sizeof(custom_vehicle::gta_sa::VehicleModelInfoLayout)))
    {
        return 0;
    }

    auto* source_model_info =
        static_cast<custom_vehicle::gta_sa::VehicleModelInfoLayout*>(ownership.source_model_info);
    custom_vehicle::gta_sa::VehicleModelInfoLayout source_snapshot {};
    std::memcpy(&source_snapshot, source_model_info, sizeof(source_snapshot));
    // Other vehicles may add/remove references to the same stock base model
    // while this clone is alive. Require a live reference to release, but do not
    // compare the global model count with the value observed at clone creation.
    const auto source_txd_slot = source_snapshot.clump_model_info.base.texture_dictionary_index;
    if (source_snapshot.clump_model_info.base.reference_count == 0
        || source_txd_slot < 0
        || source_txd_slot >= TxdPoolSlotCount)
    {
        return 0;
    }

    TxdPoolLayout source_txd_pool {};
    TxdDefProbeLayout source_txd {};
    if (!readValidatedTxdPool(source_txd_pool)
        || !readTxdSlotDefinition(source_txd_pool, source_txd_slot, source_txd)
        || source_txd.rw_dictionary == 0u
        || source_txd.reference_count <= 0
        || !isTxdStreamingInfoLoadedFromMemory(source_txd_slot))
    {
        return 0;
    }

    constexpr std::uintptr_t table_base =
        custom_vehicle::gta_sa::ModelInfoPointerTableAddress;
    const auto table_offset = static_cast<std::uintptr_t>(native_model_slot) * sizeof(void*);
    if (table_offset > std::numeric_limits<std::uintptr_t>::max() - table_base)
    {
        return -2;
    }

    auto* table_entry_address = reinterpret_cast<void*>(table_base + table_offset);
    void* empty_model_info = nullptr;
    std::memcpy(table_entry_address, &empty_model_info, sizeof(empty_model_info));

    using ModelInfoReferenceFunction = void (__thiscall*)(void*);
    const auto remove_model_reference =
        reinterpret_cast<ModelInfoReferenceFunction>(BaseModelInfoRemoveRefAddress);
    remove_model_reference(source_model_info);

    // RemoveRef must release exactly the reference retained by this clone.
    // The native call is pinned to the verified 1.0 US x86 entry point.
    delete clone;
    ownership = BackendVehicleModelInfoOwnership {};
    return 1;
}

namespace
{
inline constexpr std::uint16_t VehicleCollisionOwnershipMask =
    custom_vehicle::gta_sa::BaseModelInfoDontWriteZBufferFlag
    | custom_vehicle::gta_sa::BaseModelInfoOwnsCollisionModelFlag
    | custom_vehicle::gta_sa::BaseModelInfoIsLodFlag
    | custom_vehicle::gta_sa::ClumpModelInfoOwnsLoadedCollisionFlag;

bool destroyUnattachedDffClump(
    BackendVehicleModelInfoOwnership& ownership,
    void* clump) noexcept
{
    if (clump == nullptr)
    {
        return true;
    }

    using DestroyClumpFunction = std::int32_t (__cdecl*)(void*);
    if (reinterpret_cast<DestroyClumpFunction>(RpClumpDestroyAddress)(clump) != 0)
    {
        return true;
    }

    // Do not restore/free collision or clone ownership while the RW clump
    // destroy operation reports failure. A later unload call can retry.
    ownership.pending_unattached_clump = clump;
    return false;
}

bool retryUnattachedDffClumpDestroy(
    BackendVehicleModelInfoOwnership& ownership) noexcept
{
    if (ownership.pending_unattached_clump == nullptr)
    {
        return true;
    }

    using DestroyClumpFunction = std::int32_t (__cdecl*)(void*);
    if (reinterpret_cast<DestroyClumpFunction>(RpClumpDestroyAddress)(
            ownership.pending_unattached_clump) == 0)
    {
        return false;
    }

    ownership.pending_unattached_clump = nullptr;
    return true;
}

bool restoreSharedVehicleCollision(
    BackendVehicleModelInfoOwnership& ownership) noexcept
{
    auto* clone = ownership.clone;
    if (clone == nullptr
        || !isCommittedWritableRange(clone, sizeof(*clone)))
    {
        return false;
    }

    auto& model_base = clone->clump_model_info.base;
    if (model_base.collision_model != ownership.shared_collision_model
        && model_base.collision_model != 0u)
    {
        // The DFF collision plugin uses SetColModel(newModel, true), which sets
        // bIsLod. DeleteCollisionModel frees that private CColModel only when
        // this bit is set, then clears the pointer.
        if ((model_base.flags & custom_vehicle::gta_sa::BaseModelInfoIsLodFlag) == 0u
            || !isCommittedReadableRange(
                reinterpret_cast<const void*>(static_cast<std::uintptr_t>(
                    model_base.collision_model)),
                0x30u))
        {
            return false;
        }

        using DeleteCollisionModelFunction = void (__thiscall*)(void*);
        const auto delete_collision_model =
            reinterpret_cast<DeleteCollisionModelFunction>(BaseModelInfoDeleteCollisionModelAddress);
        delete_collision_model(clone);
        if (model_base.collision_model != 0u)
        {
            return false;
        }
    }

    model_base.collision_model = ownership.shared_collision_model;
    model_base.flags = static_cast<std::uint16_t>(
        (model_base.flags & ~VehicleCollisionOwnershipMask)
        | ownership.shared_collision_flags);
    return true;
}

class VehicleDffGlobalContext final
{
public:
    explicit VehicleDffGlobalContext(
        std::int32_t txd_pool_slot,
        custom_vehicle::gta_sa::VehicleModelInfoLayout* model_info) noexcept
    {
        using VoidFunction = void (__cdecl*)();
        using SetCurrentTxdFunction = void (__cdecl*)(std::int32_t);
        using SetCollisionModelInfoFunction = void (__cdecl*)(void*);

        reinterpret_cast<VoidFunction>(TxdStorePushCurrentTxdAddress)();
        current_txd_pushed_ = true;

        reinterpret_cast<SetCurrentTxdFunction>(TxdStoreSetCurrentTxdAddress)(txd_pool_slot);

        reinterpret_cast<SetCollisionModelInfoFunction>(CollisionPluginSetModelInfoAddress)(model_info);
        collision_context_set_ = true;

        reinterpret_cast<VoidFunction>(VehicleModelInfoUseCommonTxdCallbackAddress)();
        common_txd_callback_set_ = true;
    }

    VehicleDffGlobalContext(const VehicleDffGlobalContext&) = delete;
    VehicleDffGlobalContext& operator=(const VehicleDffGlobalContext&) = delete;

    void restoreParserContexts() noexcept
    {
        using VoidFunction = void (__cdecl*)();
        using SetCollisionModelInfoFunction = void (__cdecl*)(void*);

        // Match CFileLoader::LoadClumpFile: restore collision and the common
        // texture callback immediately after RpClumpStreamRead.
        if (collision_context_set_)
        {
            reinterpret_cast<SetCollisionModelInfoFunction>(CollisionPluginSetModelInfoAddress)(nullptr);
            collision_context_set_ = false;
        }
        if (common_txd_callback_set_)
        {
            reinterpret_cast<VoidFunction>(VehicleModelInfoStopCommonTxdCallbackAddress)();
            common_txd_callback_set_ = false;
        }
    }

    ~VehicleDffGlobalContext()
    {
        using VoidFunction = void (__cdecl*)();
        restoreParserContexts();

        // CStreaming keeps this DFF's TXD current until after SetClump returns.
        if (current_txd_pushed_)
        {
            reinterpret_cast<VoidFunction>(TxdStorePopCurrentTxdAddress)();
        }
    }

private:
    bool current_txd_pushed_ = false;
    bool collision_context_set_ = false;
    bool common_txd_callback_set_ = false;
};

class VehicleDffMemoryStream final
{
public:
    explicit VehicleDffMemoryStream(
        const std::uint8_t* bytes,
        std::size_t size) noexcept
    {
        using OpenFunction = void* (__cdecl*)(
            std::uint32_t,
            std::uint32_t,
            const custom_vehicle::gta_sa::rw::StreamMemoryLayout*);

        memory_.position = 0u;
        memory_.size = static_cast<std::uint32_t>(size);
        memory_.memory_block = const_cast<std::uint8_t*>(bytes);
        stream_ = reinterpret_cast<OpenFunction>(RwStreamOpenAddress)(
            custom_vehicle::gta_sa::rw::StreamTypeMemory,
            custom_vehicle::gta_sa::rw::StreamAccessRead,
            &memory_);
    }

    VehicleDffMemoryStream(const VehicleDffMemoryStream&) = delete;
    VehicleDffMemoryStream& operator=(const VehicleDffMemoryStream&) = delete;

    ~VehicleDffMemoryStream()
    {
        if (stream_ != nullptr)
        {
            (void)close();
        }
    }

    void* get() const noexcept { return stream_; }

    bool close() noexcept
    {
        if (stream_ == nullptr)
        {
            return true;
        }

        using CloseFunction = std::int32_t (__cdecl*)(void*, void*);
        const auto stream = stream_;
        stream_ = nullptr;
        return reinterpret_cast<CloseFunction>(RwStreamCloseAddress)(stream, nullptr) != 0;
    }

private:
    custom_vehicle::gta_sa::rw::StreamMemoryLayout memory_ {};
    void* stream_ = nullptr;
};
} // namespace

extern "C" std::int32_t custom_vehicle_windows_native_load_vehicle_dff_from_memory(
    std::int32_t custom_model_id,
    std::int32_t native_model_slot,
    const std::uint8_t* dff_bytes,
    std::size_t dff_size) noexcept
{
    if (custom_model_id < FirstCustomVehicleModelId
        || custom_model_id > LastCustomVehicleModelId
        || native_model_slot < FirstDynamicVehicleModelInfoSlot
        || native_model_slot > LastVehicleModelInfoSlot
        || dff_bytes == nullptr
        || dff_size == 0u
        || dff_size > MaximumTxdMemoryBytes
        || dff_size > std::numeric_limits<std::uint32_t>::max()
        || !isCommittedReadableRange(dff_bytes, dff_size))
    {
        return -1;
    }

    if (!custom_vehicle::gta_sa::rw::hasValidClumpChunkEnvelope(dff_bytes, dff_size))
    {
        return 0;
    }

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    auto& ownership =
        AllocatedVehicleModelInfoByThisBackend[customVehicleModelOwnershipIndex(custom_model_id)];
    if (!ownership.owned
        || ownership.custom_model_id != custom_model_id
        || ownership.native_model_slot != native_model_slot
        || ownership.clone == nullptr
        || !ownership.source_reference_held
        || ownership.clump_attached)
    {
        return -3;
    }

    auto* clone = ownership.clone;
    if (!isCommittedWritableRange(clone, sizeof(*clone)))
    {
        return -2;
    }

    void* current_model_info = nullptr;
    if (!readModelInfoPointer(native_model_slot, current_model_info, false)
        || current_model_info != clone)
    {
        return -3;
    }

    custom_vehicle::gta_sa::VehicleModelInfoLayout model_snapshot {};
    std::memcpy(&model_snapshot, clone, sizeof(model_snapshot));
    if (model_snapshot.clump_model_info.base.renderware_object != 0u
        || model_snapshot.vehicle_structure != nullptr
        || model_snapshot.clump_model_info.base.collision_model
            != ownership.shared_collision_model)
    {
        return -3;
    }

    std::int32_t txd_pool_slot = -1;
    if (!customModelHasLoadedTxd(custom_model_id, txd_pool_slot))
    {
        return 0;
    }

    // SetClump allocates one CVehicleStructure. Preflight before parsing so an
    // embedded collision plugin cannot leave a parsed clump waiting for a slot.
    std::int32_t structure_capacity = 0;
    std::int32_t structure_free_slots = 0;
    if (custom_vehicle_windows_native_get_vehicle_structure_pool_status(
            &structure_capacity, &structure_free_slots) != 1
        || structure_capacity != static_cast<std::int32_t>(
            custom_vehicle::gta_sa::VehicleStructurePoolInitialCapacity)
        || structure_free_slots <= 0)
    {
        return 0;
    }

    // Detach the shared base collision pointer while the GTA collision plugin
    // parses. If the DFF contains a collision chunk, the plugin installs a
    // private CColModel on this clone; otherwise we restore the base pointer.
    clone->clump_model_info.base.collision_model = 0u;
    clone->clump_model_info.base.flags = static_cast<std::uint16_t>(
        clone->clump_model_info.base.flags & ~VehicleCollisionOwnershipMask);

    VehicleDffGlobalContext dff_context(txd_pool_slot, clone);
    VehicleDffMemoryStream stream(dff_bytes, dff_size);
    if (stream.get() == nullptr)
    {
        (void)restoreSharedVehicleCollision(ownership);
        return -4;
    }

    using ReadClumpFunction = void* (__cdecl*)(void*);
    void* clump = reinterpret_cast<ReadClumpFunction>(RpClumpStreamReadAddress)(stream.get());
    const bool stream_closed = stream.close();

    // Collision/plugin globals are restored now, but current TXD remains pushed
    // until this function returns after CVehicleModelInfo::SetClump and TXD ref
    // transfer. This mirrors CStreaming::ConvertBufferToObject + FileLoader.
    dff_context.restoreParserContexts();

    if (clump == nullptr || !stream_closed)
    {
        if (!destroyUnattachedDffClump(ownership, clump))
        {
            return -8; // Retain clump/collision ownership for a later unload retry.
        }
        if (!restoreSharedVehicleCollision(ownership))
        {
            return -5; // Keep the clone and native collision state reserved for cleanup.
        }
        return 0;
    }

    auto& loaded_model_base = clone->clump_model_info.base;
    if (loaded_model_base.collision_model == 0u)
    {
        // DFF contains no embedded collision: this clone continues sharing the
        // pinned base model's collision resource.
        if (!restoreSharedVehicleCollision(ownership))
        {
            if (!destroyUnattachedDffClump(ownership, clump))
            {
                return -8;
            }
            return -5;
        }
    }
    else if (loaded_model_base.collision_model != ownership.shared_collision_model)
    {
        if (!isCommittedReadableRange(
                reinterpret_cast<const void*>(static_cast<std::uintptr_t>(
                    loaded_model_base.collision_model)),
                0x30u)
            || (loaded_model_base.flags
                & custom_vehicle::gta_sa::BaseModelInfoIsLodFlag) == 0u)
        {
            if (!destroyUnattachedDffClump(ownership, clump))
            {
                return -8;
            }
            (void)restoreSharedVehicleCollision(ownership);
            return -5;
        }

        // CVehicleModelInfo::DeleteRwObject delegates collision teardown only
        // when this clump ownership bit is set. The DFF plugin's SetColModel
        // sets bIsLod; we add the separate ownership bit for the private model.
        // The collision plugin sets bDontWriteZBuffer when it installs
        // the private model. Preserve that parser-owned bit; only transfer
        // collision deletion ownership to CClumpModelInfo.
        loaded_model_base.flags = static_cast<std::uint16_t>(
            (loaded_model_base.flags
                & ~custom_vehicle::gta_sa::BaseModelInfoOwnsCollisionModelFlag)
            | custom_vehicle::gta_sa::ClumpModelInfoOwnsLoadedCollisionFlag
            | custom_vehicle::gta_sa::BaseModelInfoIsLodFlag);
    }

    // The pool snapshot and SetClump attempt occur in the same game-thread
    // callback, with no other GTA game code interleaved.
    using SetClumpFunction = void (__thiscall*)(void*, void*);
    reinterpret_cast<SetClumpFunction>(VehicleModelInfoSetClumpAddress)(clone, clump);
    ownership.clump_attached = true;

    custom_vehicle::gta_sa::VehicleModelInfoLayout attached_snapshot {};
    std::memcpy(&attached_snapshot, clone, sizeof(attached_snapshot));
    if (attached_snapshot.clump_model_info.base.renderware_object
            != static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(clump))
        || attached_snapshot.vehicle_structure == nullptr
        || !isCommittedWritableRange(
            attached_snapshot.vehicle_structure,
            sizeof(custom_vehicle::gta_sa::VehicleStructureLayout)))
    {
        // The native method may have partially attached the clump; use the GTA
        // destructor when either ownership field was published.
        if (attached_snapshot.clump_model_info.base.renderware_object != 0u
            || attached_snapshot.vehicle_structure != nullptr)
        {
            using DeleteRwObjectFunction = void (__thiscall*)(void*);
            reinterpret_cast<DeleteRwObjectFunction>(VehicleModelInfoDeleteRwObjectAddress)(clone);

            custom_vehicle::gta_sa::VehicleModelInfoLayout after_rollback {};
            std::memcpy(&after_rollback, clone, sizeof(after_rollback));
            if (after_rollback.clump_model_info.base.renderware_object != 0u
                || after_rollback.vehicle_structure != nullptr)
            {
                return -6; // Keep clump_attached true so unload can retry.
            }
        }
        else if (!destroyUnattachedDffClump(ownership, clump))
        {
            return -8;
        }

        ownership.clump_attached = false;
        if (!restoreSharedVehicleCollision(ownership))
        {
            return -5;
        }
        return -6;
    }

    // SetClump calls CBaseModelInfo::AddTexDictionaryRef. Transfer the
    // temporary TXD loader reference only after that model-owned reference
    // is observable. On failure, unwind the attached clump and keep the loader
    // reference so the native state remains retryable.
    if (custom_vehicle_windows_native_release_txd_loader_reference(custom_model_id) != 1)
    {
        using DeleteRwObjectFunction = void (__thiscall*)(void*);
        reinterpret_cast<DeleteRwObjectFunction>(VehicleModelInfoDeleteRwObjectAddress)(clone);

        custom_vehicle::gta_sa::VehicleModelInfoLayout after_rollback {};
        std::memcpy(&after_rollback, clone, sizeof(after_rollback));
        if (after_rollback.clump_model_info.base.renderware_object != 0u
            || after_rollback.vehicle_structure != nullptr)
        {
            return -7; // Keep clump_attached true so unload can retry.
        }
        ownership.clump_attached = false;

        if (!restoreSharedVehicleCollision(ownership))
        {
            return -5;
        }
        return -7;
    }

    ownership.clump_attached = true;
    return 1;
}

extern "C" std::int32_t custom_vehicle_windows_native_unload_vehicle_dff(
    std::int32_t custom_model_id,
    std::int32_t native_model_slot) noexcept
{
    if (custom_model_id < FirstCustomVehicleModelId
        || custom_model_id > LastCustomVehicleModelId
        || native_model_slot < FirstDynamicVehicleModelInfoSlot
        || native_model_slot > LastVehicleModelInfoSlot)
    {
        return -1;
    }

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    auto& ownership =
        AllocatedVehicleModelInfoByThisBackend[customVehicleModelOwnershipIndex(custom_model_id)];
    if (!ownership.owned
        || ownership.custom_model_id != custom_model_id
        || ownership.native_model_slot != native_model_slot
        || ownership.clone == nullptr)
    {
        return -3;
    }

    auto* clone = ownership.clone;
    if (!isCommittedWritableRange(clone, sizeof(*clone)))
    {
        return -2;
    }

    void* current_model_info = nullptr;
    if (!readModelInfoPointer(native_model_slot, current_model_info, false)
        || current_model_info != clone)
    {
        return -3;
    }

    if (!retryUnattachedDffClumpDestroy(ownership))
    {
        return -8;
    }

    if (ownership.clump_attached)
    {
        using DeleteRwObjectFunction = void (__thiscall*)(void*);
        reinterpret_cast<DeleteRwObjectFunction>(VehicleModelInfoDeleteRwObjectAddress)(clone);
    }

    custom_vehicle::gta_sa::VehicleModelInfoLayout after_delete {};
    std::memcpy(&after_delete, clone, sizeof(after_delete));
    if (after_delete.clump_model_info.base.renderware_object != 0u
        || after_delete.vehicle_structure != nullptr)
    {
        return 0;
    }

    if (!restoreSharedVehicleCollision(ownership))
    {
        return -5;
    }

    ownership.clump_attached = false;
    return 1;
}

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

extern "C" std::int32_t custom_vehicle_windows_native_preflight_vehicle_model_swap(
    std::int32_t gta_vehicle_handle,
    std::int32_t expected_base_model_id,
    std::int32_t custom_model_id,
    std::int32_t native_model_slot,
    std::uint32_t* output_entity_vtable,
    std::uint32_t* output_set_model_index_address,
    std::uint32_t* output_delete_rw_object_address,
    std::int32_t* output_vehicle_type,
    std::uint8_t* output_dispatch_family) noexcept
{
    if (output_entity_vtable == nullptr
        || output_set_model_index_address == nullptr
        || output_delete_rw_object_address == nullptr
        || output_vehicle_type == nullptr
        || output_dispatch_family == nullptr
        || !isCommittedWritableRange(output_entity_vtable, sizeof(*output_entity_vtable))
        || !isCommittedWritableRange(
            output_set_model_index_address, sizeof(*output_set_model_index_address))
        || !isCommittedWritableRange(
            output_delete_rw_object_address, sizeof(*output_delete_rw_object_address))
        || !isCommittedWritableRange(output_vehicle_type, sizeof(*output_vehicle_type))
        || !isCommittedWritableRange(output_dispatch_family, sizeof(*output_dispatch_family))
        || gta_vehicle_handle <= 0
        || expected_base_model_id < 400
        || expected_base_model_id > 611
        || custom_model_id < FirstCustomVehicleModelId
        || custom_model_id > LastCustomVehicleModelId
        || native_model_slot < FirstDynamicVehicleModelInfoSlot
        || native_model_slot > LastVehicleModelInfoSlot)
    {
        return -1;
    }

    const std::array<const void*, 5> output_addresses{
        output_entity_vtable,
        output_set_model_index_address,
        output_delete_rw_object_address,
        output_vehicle_type,
        output_dispatch_family
    };
    const std::array<std::size_t, 5> output_sizes{
        sizeof(*output_entity_vtable),
        sizeof(*output_set_model_index_address),
        sizeof(*output_delete_rw_object_address),
        sizeof(*output_vehicle_type),
        sizeof(*output_dispatch_family)
    };
    for (std::size_t left = 0; left < output_addresses.size(); ++left)
    {
        const auto left_start =
            reinterpret_cast<std::uintptr_t>(output_addresses[left]);
        const auto left_end = left_start + output_sizes[left];
        for (std::size_t right = left + 1u; right < output_addresses.size(); ++right)
        {
            const auto right_start =
                reinterpret_cast<std::uintptr_t>(output_addresses[right]);
            const auto right_end = right_start + output_sizes[right];
            if (left_start < right_end && right_start < left_end)
            {
                return -1;
            }
        }
    }

    *output_entity_vtable = 0u;
    *output_set_model_index_address = 0u;
    *output_delete_rw_object_address = 0u;
    *output_vehicle_type = -1;
    *output_dispatch_family = static_cast<std::uint8_t>(
        custom_vehicle::gta_sa::VehicleEntityDispatchFamily::Unknown);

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
    void* const vehicle = get_vehicle(gta_vehicle_handle);
    if (!isCommittedReadableRange(vehicle, sizeof(EntityProbeLayout)))
    {
        return 0;
    }

    EntityProbeLayout entity_snapshot {};
    std::memcpy(&entity_snapshot, vehicle, sizeof(entity_snapshot));
    if ((entity_snapshot.entity_info & EntityTypeMask) != EntityTypeVehicle
        || static_cast<std::int32_t>(entity_snapshot.model_index) != expected_base_model_id)
    {
        return 0;
    }

    std::uint32_t entity_vtable = 0u;
    std::memcpy(&entity_vtable, vehicle, sizeof(entity_vtable));
    const auto dispatch_profile =
        custom_vehicle::gta_sa::vehicleEntityDispatchProfile(entity_vtable);
    if (dispatch_profile.family == custom_vehicle::gta_sa::VehicleEntityDispatchFamily::Unknown
        || dispatch_profile.set_model_index_address == 0u)
    {
        return 0;
    }

    constexpr std::size_t set_model_index_slot_offset =
        custom_vehicle::gta_sa::VehicleEntitySetModelIndexVtableSlot * sizeof(std::uint32_t);
    if (entity_vtable == 0u
        || set_model_index_slot_offset
            > std::numeric_limits<std::uintptr_t>::max() - entity_vtable
        || !isCommittedReadableRange(
            reinterpret_cast<const void*>(static_cast<std::uintptr_t>(entity_vtable)),
            set_model_index_slot_offset + sizeof(std::uint32_t)))
    {
        return -2;
    }

    std::uint32_t live_set_model_index_address = 0u;
    const auto live_set_model_index_entry = reinterpret_cast<const void*>(
        static_cast<std::uintptr_t>(entity_vtable) + set_model_index_slot_offset);
    std::memcpy(
        &live_set_model_index_address,
        live_set_model_index_entry,
        sizeof(live_set_model_index_address));
    if (live_set_model_index_address != dispatch_profile.set_model_index_address)
    {
        return -3;
    }

    constexpr std::size_t delete_rw_object_slot_offset =
        custom_vehicle::gta_sa::VehicleEntityDeleteRwObjectVtableSlot * sizeof(std::uint32_t);
    if (delete_rw_object_slot_offset
        > std::numeric_limits<std::uintptr_t>::max() - entity_vtable
        || !isCommittedReadableRange(
            reinterpret_cast<const void*>(static_cast<std::uintptr_t>(entity_vtable)),
            delete_rw_object_slot_offset + sizeof(std::uint32_t)))
    {
        return -2;
    }

    std::uint32_t live_delete_rw_object_address = 0u;
    const auto live_delete_rw_object_entry = reinterpret_cast<const void*>(
        static_cast<std::uintptr_t>(entity_vtable) + delete_rw_object_slot_offset);
    std::memcpy(
        &live_delete_rw_object_address,
        live_delete_rw_object_entry,
        sizeof(live_delete_rw_object_address));
    if (live_delete_rw_object_address != dispatch_profile.delete_rw_object_address
        || live_delete_rw_object_address
            != custom_vehicle::gta_sa::VehicleEntityDeleteRwObjectAddress)
    {
        return -3;
    }

    void* base_model_info_address = nullptr;
    if (!readModelInfoPointer(expected_base_model_id, base_model_info_address, false)
        || base_model_info_address == nullptr
        || !isCommittedReadableRange(
            base_model_info_address,
            sizeof(custom_vehicle::gta_sa::VehicleModelInfoLayout)))
    {
        return -2;
    }

    void* custom_model_info_address = nullptr;
    if (!readModelInfoPointer(native_model_slot, custom_model_info_address, false))
    {
        return -2;
    }
    if (custom_model_info_address == nullptr
        || !isCommittedReadableRange(
            custom_model_info_address,
            sizeof(custom_vehicle::gta_sa::VehicleModelInfoLayout)))
    {
        return 0;
    }

    const auto& ownership =
        AllocatedVehicleModelInfoByThisBackend[customVehicleModelOwnershipIndex(custom_model_id)];
    if (!ownership.owned
        || ownership.custom_model_id != custom_model_id
        || ownership.native_model_slot != native_model_slot
        || ownership.base_model_id != expected_base_model_id
        || !ownership.source_reference_held
        || ownership.source_model_info != base_model_info_address
        || !ownership.clump_attached
        || ownership.clone == nullptr
        || ownership.clone != custom_model_info_address)
    {
        return -3;
    }

    custom_vehicle::gta_sa::VehicleModelInfoLayout base_model_info {};
    custom_vehicle::gta_sa::VehicleModelInfoLayout custom_model_info {};
    std::memcpy(&base_model_info, base_model_info_address, sizeof(base_model_info));
    std::memcpy(&custom_model_info, custom_model_info_address, sizeof(custom_model_info));

    const std::int32_t vehicle_type = base_model_info.vehicle_type;
    if (base_model_info.clump_model_info.base.vtable
            != custom_vehicle::gta_sa::VehicleModelInfoVTableAddress
        || custom_model_info.clump_model_info.base.vtable
            != custom_vehicle::gta_sa::VehicleModelInfoVTableAddress
        || custom_model_info.vehicle_type != vehicle_type
        || vehicle_type < 0
        || vehicle_type > 11
        || !custom_vehicle::gta_sa::isVehicleTypeCompatibleWithDispatchFamily(
            vehicle_type,
            dispatch_profile.family))
    {
        return 0;
    }

    const auto custom_clump_address =
        static_cast<std::uintptr_t>(custom_model_info.clump_model_info.base.renderware_object);
    if (custom_clump_address == 0u
        || custom_model_info.vehicle_structure == nullptr
        || !isCommittedReadableRange(
            reinterpret_cast<const void*>(custom_clump_address), sizeof(std::uint32_t))
        || !isCommittedReadableRange(
            custom_model_info.vehicle_structure,
            sizeof(custom_vehicle::gta_sa::VehicleStructureLayout)))
    {
        return 0;
    }

    *output_entity_vtable = entity_vtable;
    *output_set_model_index_address = live_set_model_index_address;
    *output_delete_rw_object_address = live_delete_rw_object_address;
    *output_vehicle_type = vehicle_type;
    *output_dispatch_family = static_cast<std::uint8_t>(dispatch_profile.family);
    return 1;
}

namespace
{
bool readVehicleUpgradeState(
    void* vehicle,
    VehicleUpgradeStateLayout& output,
    EntityProbeLayout& entity_snapshot) noexcept
{
    output = VehicleUpgradeStateLayout {};
    entity_snapshot = EntityProbeLayout {};
    if (!isCommittedReadableRange(vehicle, sizeof(EntityProbeLayout)))
    {
        return false;
    }
    std::memcpy(&entity_snapshot, vehicle, sizeof(entity_snapshot));

    const auto* state_address =
        static_cast<const std::uint8_t*>(vehicle) + VehicleExtrasOffset;
    if (!isCommittedReadableRange(state_address, sizeof(output)))
    {
        return false;
    }
    std::memcpy(&output, state_address, sizeof(output));

    for (std::size_t index = 0; index < VehicleUpgradeModelCount; ++index)
    {
        const std::int32_t model_id = output.upgrade_models[index];
        if (model_id == VehicleUpgradeInvalidModelId)
        {
            continue;
        }
        if (model_id < 0
            || model_id >= static_cast<std::int32_t>(
                custom_vehicle::gta_sa::ModelInfoPointerTableCount))
        {
            return false;
        }

        for (std::size_t previous = 0; previous < index; ++previous)
        {
            if (output.upgrade_models[previous] == output.upgrade_models[index])
            {
                return false;
            }
        }
    }

    return true;
}

bool isVehicleUpgradeCompatibleWithModel(
    std::int32_t upgrade_model_id,
    const custom_vehicle::gta_sa::VehicleModelInfoLayout& target_model) noexcept
{
    void* upgrade_model_info_address = nullptr;
    if (!readModelInfoPointer(upgrade_model_id, upgrade_model_info_address, false)
        || upgrade_model_info_address == nullptr
        || !isCommittedReadableRange(
            upgrade_model_info_address,
            sizeof(custom_vehicle::gta_sa::BaseModelInfoLayout)))
    {
        return false;
    }

    custom_vehicle::gta_sa::BaseModelInfoLayout upgrade_model_info {};
    std::memcpy(&upgrade_model_info, upgrade_model_info_address, sizeof(upgrade_model_info));

    const std::uint32_t flags = upgrade_model_info.flags;
    const auto mod_id = static_cast<std::int32_t>((flags & VehicleModIdMask) >> 10u);
    if (mod_id < 0 || mod_id >= 18)
    {
        return false;
    }

    if ((flags & VehicleUsesDummyFlag) != 0u && mod_id == VehicleWheelUpgradeModId)
    {
        const auto wheel_class = static_cast<std::int32_t>(target_model.wheel_upgrade_class);
        if (wheel_class < 0 || wheel_class >= 4)
        {
            return false;
        }

        using GetNumWheelUpgradesFunction = std::int32_t (__cdecl*)(std::int32_t);
        using GetWheelUpgradeFunction = std::int32_t (__cdecl*)(std::int32_t, std::int32_t);
        const auto get_num_wheel_upgrades =
            reinterpret_cast<GetNumWheelUpgradesFunction>(
                VehicleModelInfoGetNumWheelUpgradesAddress);
        const auto get_wheel_upgrade =
            reinterpret_cast<GetWheelUpgradeFunction>(
                VehicleModelInfoGetWheelUpgradeAddress);

        const auto wheel_upgrade_count = get_num_wheel_upgrades(wheel_class);
        if (wheel_upgrade_count < 0 || wheel_upgrade_count > 15)
        {
            return false;
        }
        for (std::int32_t index = 0; index < wheel_upgrade_count; ++index)
        {
            if (get_wheel_upgrade(wheel_class, index) == upgrade_model_id)
            {
                return true;
            }
        }
        return false;
    }

    for (const auto supported_upgrade : target_model.upgrades)
    {
        if (supported_upgrade == upgrade_model_id)
        {
            return true;
        }
    }
    return false;
}

bool validateVehicleSwapSnapshot(
    void* vehicle,
    const VehicleUpgradeStateLayout& snapshot,
    const EntityProbeLayout& entity_snapshot,
    const custom_vehicle::gta_sa::VehicleModelInfoLayout& target_model,
    std::int32_t& output_remap_index,
    std::size_t& output_upgrade_count) noexcept
{
    output_remap_index = -1;
    output_upgrade_count = 0;

    using GetRemapIndexFunction = std::int32_t (__thiscall*)(void*);
    const auto get_remap_index =
        reinterpret_cast<GetRemapIndexFunction>(VehicleGetRemapIndexAddress);
    const auto remap_index = get_remap_index(vehicle);
    if (remap_index < -1 || remap_index >= 4)
    {
        return false;
    }

    output_remap_index = remap_index;
    if (remap_index >= 0)
    {
        const auto remap_txd_slot = target_model.remap_txd_slots[remap_index];
        if (remap_txd_slot < 0
            || remap_txd_slot >= TxdPoolSlotCount
            || custom_vehicle_windows_native_is_txd_slot_vacant(remap_txd_slot) != 0)
        {
            return false;
        }
    }

    for (const auto upgrade_model_id : snapshot.upgrade_models)
    {
        if (upgrade_model_id == VehicleUpgradeInvalidModelId)
        {
            continue;
        }
        ++output_upgrade_count;
        if (!isVehicleUpgradeCompatibleWithModel(upgrade_model_id, target_model))
        {
            return false;
        }
    }

    // GetUpgrade/AddVehicleUpgrade operate on the vehicle's RenderWare clump.
    // A vehicle without an RW object may only be swapped while it has no active
    // upgrades or remap state to reconstruct.
    if (entity_snapshot.rw_object == 0u)
    {
        return output_upgrade_count == 0u && remap_index == -1;
    }

    return isCommittedReadableRange(
        reinterpret_cast<const void*>(static_cast<std::uintptr_t>(entity_snapshot.rw_object)),
        sizeof(std::uint32_t));
}

bool vehicleUpgradeStateMatches(
    void* vehicle,
    const VehicleUpgradeStateLayout& expected) noexcept
{
    VehicleUpgradeStateLayout actual {};
    EntityProbeLayout entity {};
    if (!readVehicleUpgradeState(vehicle, actual, entity))
    {
        return false;
    }

    if (actual.extras[0] != expected.extras[0]
        || actual.extras[1] != expected.extras[1])
    {
        return false;
    }

    std::array<bool, VehicleUpgradeModelCount> matched {};
    for (const auto expected_id : expected.upgrade_models)
    {
        if (expected_id == VehicleUpgradeInvalidModelId)
        {
            continue;
        }

        bool found = false;
        for (std::size_t index = 0; index < VehicleUpgradeModelCount; ++index)
        {
            if (!matched[index] && actual.upgrade_models[index] == expected_id)
            {
                matched[index] = true;
                found = true;
                break;
            }
        }
        if (!found)
        {
            return false;
        }
    }

    for (std::size_t index = 0; index < VehicleUpgradeModelCount; ++index)
    {
        if (actual.upgrade_models[index] != VehicleUpgradeInvalidModelId && !matched[index])
        {
            return false;
        }
    }
    return true;
}

bool restoreVehicleUpgradeState(
    void* vehicle,
    std::int32_t expected_model_id,
    const VehicleUpgradeStateLayout& snapshot,
    std::int32_t remap_index,
    bool expected_rw_object) noexcept
{
    EntityProbeLayout entity {};
    VehicleUpgradeStateLayout current {};
    if (!readVehicleUpgradeState(vehicle, current, entity)
        || static_cast<std::int32_t>(entity.model_index) != expected_model_id
        || (expected_rw_object && entity.rw_object == 0u))
    {
        return false;
    }

    auto* state_address = static_cast<std::uint8_t*>(vehicle) + VehicleExtrasOffset;
    if (!isCommittedWritableRange(state_address, sizeof(snapshot)))
    {
        return false;
    }

    // SetModelIndex selects the target model's default extras. Restore the two
    // per-vehicle extras before reinstalling the saved upgrade list.
    std::memcpy(state_address, snapshot.extras, sizeof(snapshot.extras));

    using SetRemapFunction = void (__thiscall*)(void*, std::int32_t);
    using GetRemapIndexFunction = std::int32_t (__thiscall*)(void*);
    const auto set_remap = reinterpret_cast<SetRemapFunction>(VehicleSetRemapAddress);
    const auto get_remap_index =
        reinterpret_cast<GetRemapIndexFunction>(VehicleGetRemapIndexAddress);

    set_remap(vehicle, remap_index);
    if (get_remap_index(vehicle) != remap_index)
    {
        return false;
    }

    using AddVehicleUpgradeFunction = void (__thiscall*)(void*, std::int32_t);
    const auto add_vehicle_upgrade =
        reinterpret_cast<AddVehicleUpgradeFunction>(VehicleAddUpgradeAddress);

    // AddVehicleUpgrade also installs linked upgrade models. Skip an ID that
    // has already appeared through a linked-upgrade pair.
    for (const auto upgrade_model_id : snapshot.upgrade_models)
    {
        if (upgrade_model_id == VehicleUpgradeInvalidModelId)
        {
            continue;
        }

        EntityProbeLayout current_entity {};
        VehicleUpgradeStateLayout current_state {};
        if (!readVehicleUpgradeState(vehicle, current_state, current_entity)
            || current_entity.rw_object == 0u)
        {
            return false;
        }

        bool already_installed = false;
        for (const auto installed_id : current_state.upgrade_models)
        {
            if (installed_id == upgrade_model_id)
            {
                already_installed = true;
                break;
            }
        }
        if (!already_installed)
        {
            add_vehicle_upgrade(vehicle, upgrade_model_id);
        }
    }

    EntityProbeLayout after_restore_entity {};
    VehicleUpgradeStateLayout after_restore {};
    if (!readVehicleUpgradeState(vehicle, after_restore, after_restore_entity)
        || static_cast<std::int32_t>(after_restore_entity.model_index) != expected_model_id
        || (expected_rw_object && after_restore_entity.rw_object == 0u)
        || !vehicleUpgradeStateMatches(vehicle, snapshot)
        || get_remap_index(vehicle) != remap_index)
    {
        return false;
    }
    return true;
}

bool rollbackVehicleModelSwap(
    void* vehicle,
    std::int32_t base_model_id,
    std::int32_t custom_native_model_slot,
    std::uint32_t delete_rw_object_address,
    std::uint32_t set_model_index_address,
    const VehicleUpgradeStateLayout& snapshot,
    std::int32_t remap_index,
    bool expected_rw_object) noexcept
{
    EntityProbeLayout entity {};
    if (!isCommittedReadableRange(vehicle, sizeof(entity)))
    {
        return false;
    }
    std::memcpy(&entity, vehicle, sizeof(entity));

    using DeleteRwObjectFunction = void (__thiscall*)(void*);
    using SetModelIndexFunction = void (__thiscall*)(void*, std::uint32_t);
    const auto delete_rw_object =
        reinterpret_cast<DeleteRwObjectFunction>(delete_rw_object_address);
    const auto set_model_index =
        reinterpret_cast<SetModelIndexFunction>(set_model_index_address);

    if (static_cast<std::int32_t>(entity.model_index) == custom_native_model_slot
        || entity.rw_object != 0u)
    {
        delete_rw_object(vehicle);
    }

    EntityProbeLayout after_delete {};
    std::memcpy(&after_delete, vehicle, sizeof(after_delete));
    if (after_delete.rw_object != 0u)
    {
        return false;
    }

    if (static_cast<std::int32_t>(after_delete.model_index) != base_model_id)
    {
        set_model_index(vehicle, static_cast<std::uint32_t>(base_model_id));
    }

    EntityProbeLayout after_model_restore {};
    std::memcpy(&after_model_restore, vehicle, sizeof(after_model_restore));
    if (static_cast<std::int32_t>(after_model_restore.model_index) != base_model_id)
    {
        return false;
    }

    return restoreVehicleUpgradeState(
        vehicle,
        base_model_id,
        snapshot,
        remap_index,
        expected_rw_object);
}
} // namespace

extern "C" std::int32_t custom_vehicle_windows_native_swap_vehicle_model(
    std::int32_t gta_vehicle_handle,
    std::int32_t expected_base_model_id,
    std::int32_t custom_model_id,
    std::int32_t native_model_slot) noexcept
{
    if (gta_vehicle_handle <= 0
        || expected_base_model_id < 400
        || expected_base_model_id > 611
        || custom_model_id < FirstCustomVehicleModelId
        || custom_model_id > LastCustomVehicleModelId
        || native_model_slot < FirstDynamicVehicleModelInfoSlot
        || native_model_slot > LastVehicleModelInfoSlot)
    {
        return -1;
    }

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    std::uint32_t entity_vtable = 0u;
    std::uint32_t set_model_index_address = 0u;
    std::uint32_t delete_rw_object_address = 0u;
    std::int32_t vehicle_type = -1;
    std::uint8_t dispatch_family = 0u;
    const auto preflight = custom_vehicle_windows_native_preflight_vehicle_model_swap(
        gta_vehicle_handle,
        expected_base_model_id,
        custom_model_id,
        native_model_slot,
        &entity_vtable,
        &set_model_index_address,
        &delete_rw_object_address,
        &vehicle_type,
        &dispatch_family);
    if (preflight != 1)
    {
        return preflight == -1 || preflight == -2 ? preflight : 0;
    }

    using GetVehicleFunction = void* (__cdecl*)(std::int32_t);
    const auto get_vehicle = reinterpret_cast<GetVehicleFunction>(CpoolsGetVehicleAddress);
    void* const vehicle = get_vehicle(gta_vehicle_handle);
    if (!isCommittedWritableRange(vehicle, sizeof(EntityProbeLayout)))
    {
        return 0;
    }

    auto& ownership =
        AllocatedVehicleModelInfoByThisBackend[customVehicleModelOwnershipIndex(custom_model_id)];
    if (!ownership.owned
        || ownership.custom_model_id != custom_model_id
        || ownership.native_model_slot != native_model_slot
        || ownership.base_model_id != expected_base_model_id
        || !ownership.source_reference_held
        || !ownership.clump_attached
        || ownership.clone == nullptr
        || !isCommittedReadableRange(ownership.clone, sizeof(*ownership.clone)))
    {
        return -3;
    }

    custom_vehicle::gta_sa::VehicleModelInfoLayout target_model {};
    std::memcpy(&target_model, ownership.clone, sizeof(target_model));
    if (target_model.clump_model_info.base.renderware_object == 0u
        || target_model.vehicle_structure == nullptr
        || !isCommittedReadableRange(
            target_model.vehicle_structure,
            sizeof(custom_vehicle::gta_sa::VehicleStructureLayout)))
    {
        return 0;
    }

    VehicleUpgradeStateLayout snapshot {};
    EntityProbeLayout entity_snapshot {};
    if (!readVehicleUpgradeState(vehicle, snapshot, entity_snapshot)
        || (entity_snapshot.entity_info & EntityTypeMask) != EntityTypeVehicle
        || static_cast<std::int32_t>(entity_snapshot.model_index) != expected_base_model_id)
    {
        return 0;
    }

    std::int32_t remap_index = -1;
    std::size_t upgrade_count = 0u;
    if (!validateVehicleSwapSnapshot(
            vehicle,
            snapshot,
            entity_snapshot,
            target_model,
            remap_index,
            upgrade_count))
    {
        // Unsupported/incompatible mods or remap state are rejected before
        // DeleteRwObject changes the current vehicle.
        return 0;
    }

    const bool had_rw_object = entity_snapshot.rw_object != 0u;
    using DeleteRwObjectFunction = void (__thiscall*)(void*);
    using SetModelIndexFunction = void (__thiscall*)(void*, std::uint32_t);
    const auto delete_rw_object =
        reinterpret_cast<DeleteRwObjectFunction>(delete_rw_object_address);
    const auto set_model_index =
        reinterpret_cast<SetModelIndexFunction>(set_model_index_address);

    delete_rw_object(vehicle);

    EntityProbeLayout after_delete {};
    std::memcpy(&after_delete, vehicle, sizeof(after_delete));
    if (static_cast<std::int32_t>(after_delete.model_index) != expected_base_model_id
        || after_delete.rw_object != 0u)
    {
        // Nothing was swapped; do not release the custom model lease yet because
        // native ownership is uncertain. The caller should keep the binding.
        return -5;
    }

    set_model_index(vehicle, static_cast<std::uint32_t>(native_model_slot));

    EntityProbeLayout after_set_model {};
    std::memcpy(&after_set_model, vehicle, sizeof(after_set_model));
    const bool model_attached =
        static_cast<std::int32_t>(after_set_model.model_index) == native_model_slot
        && (!had_rw_object || after_set_model.rw_object != 0u);
    if (!model_attached
        || !restoreVehicleUpgradeState(
            vehicle,
            native_model_slot,
            snapshot,
            remap_index,
            had_rw_object))
    {
        return rollbackVehicleModelSwap(
            vehicle,
            expected_base_model_id,
            native_model_slot,
            delete_rw_object_address,
            set_model_index_address,
            snapshot,
            remap_index,
            had_rw_object)
            ? -4
            : -5;
    }

    return 1;
}


extern "C" std::int32_t custom_vehicle_windows_native_allocate_txd_slot(
    std::int32_t custom_model_id,
    std::int32_t* output_txd_pool_slot) noexcept
{
    if (output_txd_pool_slot == nullptr
        || !isCommittedWritableRange(output_txd_pool_slot, sizeof(*output_txd_pool_slot))
        || custom_model_id < 30001
        || custom_model_id > 32767)
    {
        return -1;
    }
    *output_txd_pool_slot = -1;

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    TxdPoolLayout pool {};
    if (!readValidatedTxdPool(pool))
    {
        return -2;
    }

    // CPool::New searches from m_LastFreeSlot (or zero), then wraps to zero.
    // Predict that exact slot before invoking AddTxdSlot, whose New() result is
    // dereferenced internally without a null check when the pool is full.
    const auto candidate_slot = findNextFreeTxdPoolSlot(pool);
    if (candidate_slot == -1)
    {
        return 0;
    }
    if (candidate_slot < 0
        || AllocatedTxdSlotsByThisBackend[static_cast<std::size_t>(candidate_slot)].owned
        || !isTxdStreamingInfoInitialized(candidate_slot))
    {
        return -2;
    }

    char txd_name[16] {};
    const int name_length = std::snprintf(txd_name, sizeof(txd_name), "CV%05d", custom_model_id);
    if (name_length <= 0 || static_cast<std::size_t>(name_length) >= sizeof(txd_name))
    {
        return -1;
    }

    using GetUppercaseKeyFunction = std::uint32_t (__cdecl*)(const char*);
    const auto get_uppercase_key =
        reinterpret_cast<GetUppercaseKeyFunction>(KeyGenGetUppercaseKeyAddress);
    const auto expected_name_hash = get_uppercase_key(txd_name);

    using AddTxdSlotFunction = std::int32_t (__cdecl*)(const char*);
    const auto add_txd_slot = reinterpret_cast<AddTxdSlotFunction>(TxdStoreAddTxdSlotAddress);
    const auto allocated_slot = add_txd_slot(txd_name);
    if (allocated_slot < 0 || allocated_slot >= TxdPoolSlotCount)
    {
        return -3;
    }

    const auto allocated_slot_index = static_cast<std::size_t>(allocated_slot);
    const auto* slot_states = static_cast<const std::uint8_t*>(pool.slot_states);
    TxdDefProbeLayout definition {};
    if ((slot_states[allocated_slot] & PoolSlotEmptyMask) != 0u
        || AllocatedTxdSlotsByThisBackend[allocated_slot_index].owned
        || !readTxdSlotDefinition(pool, allocated_slot, definition)
        || definition.rw_dictionary != 0u
        || definition.reference_count != 0
        || definition.parent_index != -1
        || definition.name_hash != expected_name_hash
        || !isTxdStreamingInfoInitialized(allocated_slot))
    {
        // Do not claim ownership of an unexpected or partially initialized entry.
        return -3;
    }

    // The native uppercase key proves that this exact AddTxdSlot call created
    // the returned TxdDef. Only now is rollback ownership recorded.
    AllocatedTxdSlotsByThisBackend[allocated_slot_index] = BackendTxdSlotOwnership{
        true,
        expected_name_hash,
        custom_model_id,
        false,
        false
    };
    if (allocated_slot != candidate_slot)
    {
        // The native allocator selected another slot after preflight. We have
        // proven its identity by the unique name hash, so roll it back safely.
        (void)custom_vehicle_windows_native_rollback_empty_txd_slot(allocated_slot);
        return -3;
    }

    *output_txd_pool_slot = allocated_slot;
    return 1;
}

extern "C" std::int32_t custom_vehicle_windows_native_load_txd_from_memory(
    std::int32_t custom_model_id,
    const std::uint8_t* txd_bytes,
    std::size_t txd_size) noexcept
{
    if (custom_model_id < 30001
        || custom_model_id > 32767
        || txd_bytes == nullptr
        || txd_size == 0u
        || txd_size > MaximumTxdMemoryBytes
        || txd_size > std::numeric_limits<std::uint32_t>::max()
        || !isCommittedReadableRange(txd_bytes, txd_size))
    {
        return -1;
    }

    if (!custom_vehicle::gta_sa::rw::hasValidTxdChunkEnvelope(txd_bytes, txd_size))
    {
        return 0;
    }

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    std::int32_t txd_pool_slot = -1;
    BackendTxdSlotOwnership* ownership = nullptr;
    if (!findBackendTxdSlot(custom_model_id, txd_pool_slot, ownership)
        || ownership == nullptr)
    {
        return -3;
    }

    if (ownership->loaded)
    {
        TxdPoolLayout pool {};
        TxdDefProbeLayout definition {};
        if (!ownership->loader_reference_held
            || !readValidatedTxdPool(pool)
            || !readTxdSlotDefinition(pool, txd_pool_slot, definition)
            || definition.name_hash != ownership->name_hash
            || definition.rw_dictionary == 0u
            || definition.reference_count < 1
            || !isTxdStreamingInfoLoadedFromMemory(txd_pool_slot))
        {
            return -3;
        }
        return 2; // Idempotent duplicate request for the same loaded TXD.
    }

    TxdPoolLayout pool {};
    if (!readValidatedTxdPool(pool))
    {
        return -2;
    }

    const auto slot_index = static_cast<std::size_t>(txd_pool_slot);
    if (slot_index >= AllocatedTxdSlotsByThisBackend.size()
        || !ownership->owned
        || ownership->custom_model_id != custom_model_id
        || ownership->loader_reference_held)
    {
        return -3;
    }

    const auto* slot_states = static_cast<const std::uint8_t*>(pool.slot_states);
    TxdDefProbeLayout before {};
    if ((slot_states[txd_pool_slot] & PoolSlotEmptyMask) != 0u
        || !readTxdSlotDefinition(pool, txd_pool_slot, before)
        || before.rw_dictionary != 0u
        || before.reference_count != 0
        || before.parent_index != -1
        || before.name_hash != ownership->name_hash
        || !isTxdStreamingInfoInitialized(txd_pool_slot))
    {
        return -3;
    }

    StreamingInfoProbeLayout* streaming_info = nullptr;
    if (!getTxdStreamingInfoAddress(txd_pool_slot, streaming_info))
    {
        return -2;
    }

    using RwStreamOpenFunction = void* (__cdecl*)(std::uint32_t, std::uint32_t, const void*);
    using RwStreamCloseFunction = int (__cdecl*)(void*, void*);
    using LoadTxdFunction = bool (__cdecl*)(std::int32_t, void*);
    using AddTxdReferenceFunction = void (__cdecl*)(std::int32_t);

    auto rw_stream_open = reinterpret_cast<RwStreamOpenFunction>(RwStreamOpenAddress);
    auto rw_stream_close = reinterpret_cast<RwStreamCloseFunction>(RwStreamCloseAddress);
    auto load_txd = reinterpret_cast<LoadTxdFunction>(TxdStoreLoadTxdAddress);
    auto add_txd_reference = reinterpret_cast<AddTxdReferenceFunction>(TxdStoreAddRefAddress);

    custom_vehicle::gta_sa::rw::StreamMemoryLayout memory_stream {
        0u,
        static_cast<std::uint32_t>(txd_size),
        const_cast<std::uint8_t*>(txd_bytes)
    };
    void* stream = rw_stream_open(
        custom_vehicle::gta_sa::rw::StreamTypeMemory,
        custom_vehicle::gta_sa::rw::StreamAccessRead,
        &memory_stream);
    if (stream == nullptr)
    {
        return 0;
    }

    const bool parsed = load_txd(txd_pool_slot, stream);
    (void)rw_stream_close(stream, nullptr); // Always close the stream before releasing the caller's buffer.

    TxdDefProbeLayout after_parse {};
    if (!readTxdSlotDefinition(pool, txd_pool_slot, after_parse)
        || after_parse.name_hash != ownership->name_hash
        || after_parse.parent_index != -1)
    {
        return -3;
    }

    if (after_parse.rw_dictionary == 0u)
    {
        // A failed read with no dictionary has no RenderWare object to retire.
        return parsed ? -3 : 0;
    }

    // CTxdStore::LoadTxd creates the dictionary and sets up any TXD parent.
    // CStreaming::RemoveModel only invokes CTxdStore::RemoveTxd when the
    // corresponding resource is marked LOADED, so publish this state before
    // acquiring the backend's explicit loader reference.
    streaming_info->load_state = StreamingLoadStateLoaded;
    add_txd_reference(txd_pool_slot);

    TxdDefProbeLayout after_reference {};
    if (!readTxdSlotDefinition(pool, txd_pool_slot, after_reference)
        || after_reference.rw_dictionary == 0u
        || after_reference.reference_count < 1
        || after_reference.parent_index != -1
        || after_reference.name_hash != ownership->name_hash
        || !isTxdStreamingInfoLoadedFromMemory(txd_pool_slot))
    {
        // The dictionary remains tracked as loaded. Do not free the slot here;
        // an explicit abort must use CTxdStore::RemoveRef/CStreaming::RemoveModel.
        ownership->loaded = true;
        ownership->loader_reference_held = true;
        return 3;
    }

    ownership->loaded = true;
    ownership->loader_reference_held = true;
    return parsed ? 1 : 3;
}

extern "C" std::int32_t custom_vehicle_windows_native_release_txd_loader_reference(
    std::int32_t custom_model_id) noexcept
{
    if (custom_model_id < 30001 || custom_model_id > 32767)
    {
        return -1;
    }
    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    std::int32_t txd_pool_slot = -1;
    BackendTxdSlotOwnership* ownership = nullptr;
    if (!findBackendTxdSlot(custom_model_id, txd_pool_slot, ownership)
        || ownership == nullptr
        || !ownership->owned
        || !ownership->loaded
        || !ownership->loader_reference_held)
    {
        return -3;
    }

    TxdPoolLayout pool {};
    TxdDefProbeLayout definition {};
    if (!readValidatedTxdPool(pool)
        || !readTxdSlotDefinition(pool, txd_pool_slot, definition)
        || definition.name_hash != ownership->name_hash
        || definition.rw_dictionary == 0u
        || !isCommittedReadableRange(
            reinterpret_cast<const void*>(static_cast<std::uintptr_t>(definition.rw_dictionary)), 1u)
        || definition.parent_index != -1
        || definition.reference_count < 2
        || !isTxdStreamingInfoLoadedFromMemory(txd_pool_slot))
    {
        return 0; // Refuse to drop the last reference or touch an unverified dictionary.
    }

    using RemoveTxdReferenceFunction = void (__cdecl*)(std::int32_t);
    const auto remove_txd_reference =
        reinterpret_cast<RemoveTxdReferenceFunction>(TxdStoreRemoveRefAddress);
    const auto expected_reference_count =
        static_cast<std::int16_t>(definition.reference_count - 1);
    remove_txd_reference(txd_pool_slot);

    TxdDefProbeLayout after_release {};
    if (!readTxdSlotDefinition(pool, txd_pool_slot, after_release)
        || after_release.name_hash != ownership->name_hash
        || after_release.rw_dictionary == 0u
        || after_release.reference_count != expected_reference_count
        || !isTxdStreamingInfoLoadedFromMemory(txd_pool_slot))
    {
        return -3;
    }

    ownership->loader_reference_held = false;
    return 1;
}

extern "C" std::int32_t custom_vehicle_windows_native_abort_txd_memory_load(
    std::int32_t custom_model_id) noexcept
{
    if (custom_model_id < 30001 || custom_model_id > 32767)
    {
        return -1;
    }
    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    std::int32_t txd_pool_slot = -1;
    BackendTxdSlotOwnership* ownership = nullptr;
    if (!findBackendTxdSlot(custom_model_id, txd_pool_slot, ownership)
        || ownership == nullptr
        || !ownership->owned
        || !ownership->loaded
        || !ownership->loader_reference_held)
    {
        return -3;
    }

    TxdPoolLayout pool {};
    TxdDefProbeLayout before {};
    if (!readValidatedTxdPool(pool)
        || !readTxdSlotDefinition(pool, txd_pool_slot, before)
        || before.name_hash != ownership->name_hash
        || before.rw_dictionary == 0u
        || before.parent_index != -1
        || before.reference_count != 1
        || !isTxdStreamingInfoLoadedFromMemory(txd_pool_slot))
    {
        return 0; // Model-info/clump references must not exist during abort.
    }

    using RemoveTxdReferenceFunction = void (__cdecl*)(std::int32_t);
    const auto remove_txd_reference =
        reinterpret_cast<RemoveTxdReferenceFunction>(TxdStoreRemoveRefAddress);
    remove_txd_reference(txd_pool_slot); // Final ref invokes the audited streaming teardown.

    TxdDefProbeLayout after_teardown {};
    if (!readTxdSlotDefinition(pool, txd_pool_slot, after_teardown)
        || after_teardown.name_hash != ownership->name_hash
        || after_teardown.rw_dictionary != 0u
        || after_teardown.reference_count != 0
        || after_teardown.parent_index != -1
        || !isTxdStreamingInfoInitialized(txd_pool_slot))
    {
        // Native teardown did not reach a state safe for pool-slot deletion.
        ownership->loader_reference_held = false;
        ownership->loaded = false;
        return 0;
    }

    using RemoveTxdSlotFunction = void (__cdecl*)(std::int32_t);
    const auto remove_txd_slot = reinterpret_cast<RemoveTxdSlotFunction>(TxdStoreRemoveTxdSlotAddress);
    remove_txd_slot(txd_pool_slot);
    if (custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot) != 1)
    {
        ownership->loader_reference_held = false;
        ownership->loaded = false;
        return 0;
    }

    *ownership = BackendTxdSlotOwnership{};
    return 1;
}

extern "C" std::int32_t custom_vehicle_windows_native_finalize_released_txd_slot(
    std::int32_t custom_model_id) noexcept
{
    if (custom_model_id < 30001 || custom_model_id > 32767)
    {
        return -1;
    }
    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    std::int32_t txd_pool_slot = -1;
    BackendTxdSlotOwnership* ownership = nullptr;
    if (!findBackendTxdSlot(custom_model_id, txd_pool_slot, ownership)
        || ownership == nullptr
        || !ownership->owned
        || ownership->custom_model_id != custom_model_id
        || !ownership->loaded
        || ownership->loader_reference_held)
    {
        return -3;
    }

    if (custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot) == 1)
    {
        *ownership = BackendTxdSlotOwnership{};
        return 1;
    }

    TxdPoolLayout pool {};
    TxdDefProbeLayout definition {};
    if (!readValidatedTxdPool(pool)
        || !readTxdSlotDefinition(pool, txd_pool_slot, definition)
        || definition.name_hash != ownership->name_hash
        || definition.rw_dictionary != 0u
        || definition.reference_count != 0
        || definition.parent_index != -1
        || !isTxdStreamingInfoInitialized(txd_pool_slot))
    {
        // A clump/base-model reference still exists, or CStreaming::RemoveModel
        // has not completed. Keep the slot and registry mapping unavailable.
        return 0;
    }

    // CTxdStore::RemoveRef's final reference calls CStreaming::RemoveModel,
    // which destroys the dictionary and resets CStreamingInfo but leaves the
    // TxdDef pool entry allocated. Only now is RemoveTxdSlot safe.
    using RemoveTxdSlotFunction = void (__cdecl*)(std::int32_t);
    reinterpret_cast<RemoveTxdSlotFunction>(TxdStoreRemoveTxdSlotAddress)(txd_pool_slot);

    if (custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot) != 1)
    {
        return 0;
    }

    *ownership = BackendTxdSlotOwnership{};
    return 1;
}

extern "C" std::int32_t custom_vehicle_windows_native_rollback_empty_txd_slot(
    std::int32_t txd_pool_slot) noexcept
{
    if (txd_pool_slot < 0 || txd_pool_slot >= TxdPoolSlotCount)
    {
        return -1;
    }

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    const auto slot_index = static_cast<std::size_t>(txd_pool_slot);
    const auto ownership = AllocatedTxdSlotsByThisBackend[slot_index];
    if (!ownership.owned || ownership.loader_reference_held)
    {
        return 0;
    }

    // A completed native TXD teardown may already have removed the pool entry
    // after CStreaming::RemoveModel reset its CStreamingInfo record.
    // Confirm both native structures before clearing our stale ownership marker.
    const auto initial_vacancy =
        custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot);
    if (initial_vacancy == 1)
    {
        AllocatedTxdSlotsByThisBackend[slot_index] = BackendTxdSlotOwnership{};
        return 1;
    }
    if (initial_vacancy < 0)
    {
        return initial_vacancy;
    }

    TxdPoolLayout pool {};
    if (!readValidatedTxdPool(pool)
        || !isAllocatedTxdSlotEmptyAndSafe(pool, txd_pool_slot, ownership.name_hash))
    {
        return 0;
    }

    using RemoveTxdSlotFunction = void (__cdecl*)(std::int32_t);
    const auto remove_txd_slot = reinterpret_cast<RemoveTxdSlotFunction>(TxdStoreRemoveTxdSlotAddress);
    remove_txd_slot(txd_pool_slot);

    if (custom_vehicle_windows_native_is_txd_slot_vacant(txd_pool_slot) != 1)
    {
        return 0;
    }

    AllocatedTxdSlotsByThisBackend[slot_index] = BackendTxdSlotOwnership{};
    return 1;
}

extern "C" std::int32_t custom_vehicle_windows_native_is_txd_slot_vacant(
    std::int32_t txd_pool_slot) noexcept
{
    if (txd_pool_slot < 0 || txd_pool_slot >= TxdPoolSlotCount)
    {
        return -1;
    }

    if (!hasExpectedGtaExecutableImageLayout())
    {
        return -2;
    }

    const auto* pool_pointer_address = reinterpret_cast<const void*>(TxdPoolPointerAddress);
    if (!isCommittedReadableRange(pool_pointer_address, sizeof(void*)))
    {
        return -2;
    }

    void* pool_address = nullptr;
    std::memcpy(&pool_address, pool_pointer_address, sizeof(pool_address));
    if (!isCommittedReadableRange(pool_address, sizeof(TxdPoolLayout)))
    {
        return -2;
    }

    TxdPoolLayout pool {};
    std::memcpy(&pool, pool_address, sizeof(pool));
    if (pool.capacity != TxdPoolExpectedCapacity)
    {
        return -2;
    }

    constexpr std::size_t TxdPoolStorageBytes =
        static_cast<std::size_t>(TxdPoolExpectedCapacity) * sizeof(TxdDefProbeLayout);
    if (!isCommittedWritableRange(pool.storage, TxdPoolStorageBytes)
        || !isCommittedWritableRange(pool.slot_states, TxdPoolExpectedCapacity))
    {
        return -2;
    }

    const auto* slot_states = static_cast<const std::uint8_t*>(pool.slot_states);
    if ((slot_states[txd_pool_slot] & PoolSlotEmptyMask) == 0u)
    {
        return 0;
    }

    const auto resource_id = FirstTxdStreamingResourceId + txd_pool_slot;
    if (resource_id < 0 || resource_id >= StreamingInfoEntryCount)
    {
        return -2;
    }

    const auto streaming_offset =
        static_cast<std::size_t>(resource_id) * sizeof(StreamingInfoProbeLayout);
    if (streaming_offset > std::numeric_limits<std::uintptr_t>::max() - StreamingInfoTableAddress)
    {
        return -2;
    }

    const auto streaming_info_address =
        reinterpret_cast<const void*>(StreamingInfoTableAddress + streaming_offset);
    if (!isCommittedWritableRange(streaming_info_address, sizeof(StreamingInfoProbeLayout)))
    {
        return -2;
    }

    StreamingInfoProbeLayout streaming_info {};
    std::memcpy(&streaming_info, streaming_info_address, sizeof(streaming_info));
    const bool streaming_entry_is_initialized =
        streaming_info.next_index == -1
        && streaming_info.previous_index == -1
        && streaming_info.next_index_on_cd == -1
        && streaming_info.flags == 0u
        && streaming_info.image_id == 0u
        && streaming_info.cd_offset == 0u
        && streaming_info.cd_size == 0u
        && streaming_info.load_state == StreamingLoadStateNotLoaded;

    return streaming_entry_is_initialized ? 1 : 0;
}
