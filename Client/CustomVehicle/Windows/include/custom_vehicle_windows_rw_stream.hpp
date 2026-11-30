#pragma once

#include <cstddef>
#include <cstdint>

#if !defined(_WIN32) || !(defined(_M_IX86) || defined(__i386__))
#error "GTA SA RenderWare memory-stream layouts are valid only for Windows x86."
#endif

namespace custom_vehicle::gta_sa::rw
{
// Values are pinned to the RenderWare 3.x headers used by GTA SA 1.0 US.
inline constexpr std::uint32_t StreamTypeMemory = 3;
inline constexpr std::uint32_t StreamAccessRead = 1;
inline constexpr std::uint32_t ClumpChunkId = 0x10;
inline constexpr std::uint32_t TextureDictionaryChunkId = 0x16;
inline constexpr std::size_t StreamMemoryHeaderSize = 12;
inline constexpr std::uint64_t MaxStreamMemorySize = 0xFFFFFFFFull;

// RwStreamOpen(rwSTREAMMEMORY, rwSTREAMREAD, &memory) consumes this layout.
// The caller owns memory_block and must keep it alive until RwStreamClose.
struct StreamMemoryLayout
{
    std::uint32_t position;
    std::uint32_t size;
    std::uint8_t* memory_block;
};

static_assert(sizeof(void*) == 4, "GTA SA RenderWare stream layout requires x86 pointers.");
static_assert(sizeof(StreamMemoryLayout) == StreamMemoryHeaderSize);
static_assert(offsetof(StreamMemoryLayout, position) == 0);
static_assert(offsetof(StreamMemoryLayout, size) == 4);
static_assert(offsetof(StreamMemoryLayout, memory_block) == 8);

constexpr std::uint32_t readU32Le(const std::uint8_t* bytes) noexcept
{
    return static_cast<std::uint32_t>(bytes[0])
        | (static_cast<std::uint32_t>(bytes[1]) << 8)
        | (static_cast<std::uint32_t>(bytes[2]) << 16)
        | (static_cast<std::uint32_t>(bytes[3]) << 24);
}

// Checks only the outer RenderWare chunk envelope; GTA still parses and validates
// the nested TXD dictionary data from the memory stream.
constexpr bool hasValidTxdChunkEnvelope(
    const std::uint8_t* bytes,
    std::size_t size) noexcept
{
    return bytes != nullptr
        && size >= StreamMemoryHeaderSize
        && size <= MaxStreamMemorySize
        && readU32Le(bytes) == TextureDictionaryChunkId
        && readU32Le(bytes + 4) == size - StreamMemoryHeaderSize;
}

// Checks the single outer RenderWare clump envelope. Nested structs, atomics,
// geometry, materials, plugins, and collision chunks remain GTA's responsibility.
constexpr bool hasValidClumpChunkEnvelope(
    const std::uint8_t* bytes,
    std::size_t size) noexcept
{
    return bytes != nullptr
        && size >= StreamMemoryHeaderSize
        && size <= MaxStreamMemorySize
        && readU32Le(bytes) == ClumpChunkId
        && readU32Le(bytes + 4) == size - StreamMemoryHeaderSize;
}
} // namespace custom_vehicle::gta_sa::rw
