#pragma once

#include <cstddef>
#include <cstdint>

#if !defined(_WIN32) || !defined(_M_IX86)
#error "The native vehicle accessor is restricted to Windows x86."
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Reads the current model ID from a vehicle resolved by GTA's CPools accessor.
 *
 * This function must be called only after the SDK's scoped game-thread callback
 * has validated the same vehicle handle with GtaSaService::entity_exists.
 * It never returns or stores a GTA pointer.
 *
 * Returns 1 on success; 0 for an invalid/non-vehicle pool entry; negative on
 * invalid arguments or an unrecognized GTA executable profile.
 */
std::int32_t custom_vehicle_windows_native_read_vehicle_model_id(
    std::int32_t gta_vehicle_handle,
    std::int32_t* output_model_id) noexcept;

/*
 * Read-only native model-info table vacancy check for the separate GTA model
 * slot namespace (612-19999). The server's custom ID (30001-32767) must never
 * be passed as a GTA table index, and this index is unrelated to a CTxdPool
 * slot or TXD streaming resource ID.
 *
 * Returns 1 only when the pointer at CModelInfo::ms_modelInfoPtrs[slot] is
 * null AND the same-index CStreamingInfo record matches CStreamingInfo::Init()
 * (unlinked, zero flags/archive metadata, NOT_LOADED). Returns 0 when either
 * condition is occupied/stale, -1 for an invalid slot, and -2 for an unsafe
 * executable or unreadable table range. Must run on the verified Windows x86
 * game thread.
 */
std::int32_t custom_vehicle_windows_native_is_model_info_slot_vacant(
    std::int32_t native_model_slot) noexcept;

/*
 * Creates a heap-owned CVehicleModelInfo clone in one already-reserved native
 * model-info slot. The clone source must be a valid stock vehicle model in
 * 400-611, and the custom model's backend-owned TXD must already be loaded with
 * its temporary loader reference held.
 *
 * The clone keeps the source vehicle's collision-model pointer, clears the
 * collision-ownership bit, resets mutable RenderWare/vehicle-structure fields,
 * and holds a CBaseModelInfo::AddRef on the source until destruction. It is
 * published to CModelInfo::ms_modelInfoPtrs only after every preflight passes.
 *
 * This stage does not parse a DFF or attach a clump. Returns 1 when newly
 * created, 2 when the same owned clone already exists, 0 when the slot/source/
 * TXD is not ready or the slot is occupied, -1 for invalid IDs, -2 for an
 * unsafe executable/memory profile, and -3 for an ownership/layout mismatch.
 * Must run on the verified Windows x86 GTA game thread.
 */
std::int32_t custom_vehicle_windows_native_create_vehicle_model_info(
    std::int32_t custom_model_id,
    std::int32_t native_model_slot,
    std::int32_t base_model_id) noexcept;

/*
 * Destroys a model-info clone created by this backend only while it has no
 * RenderWare clump and no CVehicleStructure attached. It removes the published
 * model-info pointer, releases the pinned source-model reference, and frees the
 * clone. It never destroys a clump or a shared collision model.
 *
 * Returns 1 after complete/idempotent teardown, 0 while a later stage still
 * owns resources or cleanup cannot be proven safe, -1 for invalid IDs,
 * -2 for an unsafe executable/memory profile, and -3 for ownership mismatch.
 * Must run on the verified Windows x86 GTA game thread.
 */
std::int32_t custom_vehicle_windows_native_destroy_vehicle_model_info(
    std::int32_t custom_model_id,
    std::int32_t native_model_slot) noexcept;

/*
 * Read-only preflight for GTA's CVehicleStructure pool initialized by
 * CVehicleModelInfo::SetupCommonData (expected capacity 50).
 *
 * Returns 1 and writes capacity/free slot count when the pool header, storage,
 * and slot-state array are valid; 0 when the native pool is not initialized or
 * has an unexpected layout; -1 for null output pointers; -2 for an unsafe
 * executable profile. Call immediately before a same-tick SetClump attempt:
 * the result is a snapshot, not a reservation and does not prevent other game
 * code from consuming a free structure slot.
 */
std::int32_t custom_vehicle_windows_native_get_vehicle_structure_pool_status(
    std::int32_t* output_capacity,
    std::int32_t* output_free_slots) noexcept;

/*
 * Read-only preflight for one CTxdPool slot and its CStreamingInfo resource.
 * Must be called only from the verified Windows x86 GTA game-thread callback.
 *
 * Returns 1 when both the TXD pool slot and its streaming resource are fully
 * vacant/initialized; 0 when occupied or the streaming record is stale;
 * -1 for an invalid slot; -2 for an unrecognized or unsafe native layout.
 */
std::int32_t custom_vehicle_windows_native_is_txd_slot_vacant(
    std::int32_t txd_pool_slot) noexcept;

/*
 * Allocates one empty CTxdPool slot for a custom model on the verified game thread.
 * The paired CStreamingInfo entry must already be in its initialized NOT_LOADED state.
 * Returns 1 on success, 0 when no candidate is available, -1 for invalid input,
 * -2 for an unsafe native profile/layout, and -3 when post-allocation verification fails.
 */
std::int32_t custom_vehicle_windows_native_allocate_txd_slot(
    std::int32_t custom_model_id,
    std::int32_t* output_txd_pool_slot) noexcept;

/*
 * Confirms release of a TXD slot previously allocated by this backend. If the pool
 * entry is still present, rollback is permitted only with a null dictionary, zero
 * references, no parent, and a reset streaming record. If a completed loaded-TXD
 * teardown has already removed the pool entry and reset its streaming record, this
 * clears the backend's stale ownership marker. Active/partially loaded or foreign
 * TXD slots are refused. Must run on the verified game thread. Returns 1 after
 * vacancy is verified, 0 when refused, and negative values for invalid/unsafe state.
 */
std::int32_t custom_vehicle_windows_native_rollback_empty_txd_slot(
    std::int32_t txd_pool_slot) noexcept;


/*
 * Parses one verified TXD byte buffer into a slot allocated by this backend.
 * Must run synchronously inside the verified GTA SA 1.0 US x86 game-thread
 * callback. The caller owns the buffer and must keep it stable until return.
 *
 * Returns 1 when loaded with a backend-owned loader reference, 2 when the
 * same TXD is already loaded, 3 when parsing left a dictionary that is tracked
 * for explicit abort, 0 for an invalid/occupied slot or malformed TXD,
 * -1 for invalid arguments, -2 for an unsafe native profile/layout, and
 * -3 for a backend ownership/reference-state mismatch.
 */
std::int32_t custom_vehicle_windows_native_load_txd_from_memory(
    std::int32_t custom_model_id,
    const std::uint8_t* txd_bytes,
    std::size_t txd_size) noexcept;

/*
 * Drops the loader's temporary reference after model-info/clump references
 * have been established. Requires at least one remaining native owner after
 * the decrement; it refuses to trigger final streaming teardown.
 * Returns 1 on success, 0 when references are not yet safe to transfer,
 * and negative values for invalid/unsafe state.
 */
std::int32_t custom_vehicle_windows_native_release_txd_loader_reference(
    std::int32_t custom_model_id) noexcept;

/*
 * Aborts a partially/fully loaded TXD while the backend still owns its sole
 * loader reference. It calls CTxdStore::RemoveRef so GTA's streaming removal
 * path destroys the dictionary and balances any parent reference, then frees
 * the now-empty pool entry. Never use this while model/clump references exist.
 * Returns 1 after full teardown, 0 when ownership/refcounts are not exclusive,
 * and negative values for invalid/unsafe state.
 */
std::int32_t custom_vehicle_windows_native_abort_txd_memory_load(
    std::int32_t custom_model_id) noexcept;

#ifdef __cplusplus
}
#endif
