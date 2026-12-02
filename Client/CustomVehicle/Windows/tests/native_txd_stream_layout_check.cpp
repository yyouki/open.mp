#include "custom_vehicle_windows_rw_stream.hpp"

#include <cstddef>
#include <cstdint>

namespace
{
using custom_vehicle::gta_sa::rw::StreamAccessRead;
using custom_vehicle::gta_sa::rw::StreamMemoryHeaderSize;
using custom_vehicle::gta_sa::rw::StreamMemoryLayout;
using custom_vehicle::gta_sa::rw::StreamTypeMemory;
using custom_vehicle::gta_sa::rw::ClumpChunkId;
using custom_vehicle::gta_sa::rw::TextureDictionaryChunkId;
using custom_vehicle::gta_sa::rw::hasValidClumpChunkEnvelope;
using custom_vehicle::gta_sa::rw::hasValidTxdChunkEnvelope;

static_assert(StreamTypeMemory == 3);
static_assert(StreamAccessRead == 1);
static_assert(TextureDictionaryChunkId == 0x16);
static_assert(sizeof(StreamMemoryLayout) == 12);
static_assert(offsetof(StreamMemoryLayout, position) == 0);
static_assert(offsetof(StreamMemoryLayout, size) == 4);
static_assert(offsetof(StreamMemoryLayout, memory_block) == 8);

constexpr std::uint8_t ValidTxdChunk[] = {
    0x16, 0x00, 0x00, 0x00, // TXD chunk ID
    0x04, 0x00, 0x00, 0x00, // Four-byte payload
    0x00, 0x00, 0x00, 0x00, // RenderWare library/version word
    0xAA, 0xBB, 0xCC, 0xDD, // Minimal opaque payload for envelope validation
};
constexpr std::uint8_t WrongChunk[] = {
    0x10, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0xAA, 0xBB, 0xCC, 0xDD,
};
constexpr std::uint8_t WrongLength[] = {
    0x16, 0x00, 0x00, 0x00,
    0x05, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0xAA, 0xBB, 0xCC, 0xDD,
};
constexpr std::uint8_t TruncatedChunk[] = {
    0x16, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00,
};
constexpr std::uint8_t ValidClumpChunk[] = {
    0x10, 0x00, 0x00, 0x00, // Clump chunk ID
    0x04, 0x00, 0x00, 0x00, // Four-byte payload
    0x00, 0x00, 0x00, 0x00, // RenderWare library/version word
    0xAA, 0xBB, 0xCC, 0xDD, // Minimal opaque payload for envelope validation
};
constexpr std::uint8_t WrongClumpChunk[] = {
    0x16, 0x00, 0x00, 0x00,
    0x04, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0xAA, 0xBB, 0xCC, 0xDD,
};
constexpr std::uint8_t WrongClumpLength[] = {
    0x10, 0x00, 0x00, 0x00,
    0x05, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00,
    0xAA, 0xBB, 0xCC, 0xDD,
};

static_assert(ClumpChunkId == 0x10);
static_assert(hasValidTxdChunkEnvelope(ValidTxdChunk, sizeof(ValidTxdChunk)));
static_assert(!hasValidTxdChunkEnvelope(WrongChunk, sizeof(WrongChunk)));
static_assert(!hasValidTxdChunkEnvelope(WrongLength, sizeof(WrongLength)));
static_assert(!hasValidTxdChunkEnvelope(TruncatedChunk, sizeof(TruncatedChunk)));
static_assert(!hasValidTxdChunkEnvelope(nullptr, 0));
static_assert(hasValidClumpChunkEnvelope(ValidClumpChunk, sizeof(ValidClumpChunk)));
static_assert(!hasValidClumpChunkEnvelope(WrongClumpChunk, sizeof(WrongClumpChunk)));
static_assert(!hasValidClumpChunkEnvelope(WrongClumpLength, sizeof(WrongClumpLength)));
static_assert(!hasValidClumpChunkEnvelope(TruncatedChunk, sizeof(TruncatedChunk)));
static_assert(!hasValidClumpChunkEnvelope(nullptr, 0));
} // namespace

void custom_vehicle_native_txd_stream_layout_compile_check() {}
