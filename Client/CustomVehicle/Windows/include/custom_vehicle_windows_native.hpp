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
 * Read-only preflight for a custom model swap on one live vehicle.
 *
 * The function requires the vehicle still to use expected_base_model_id,
 * validates the exact GTA SA 1.0 US Windows x86 profile, the generation-tagged
 * vehicle-pool handle, the concrete vehicle vtable, and its slot-5
 * SetModelIndex and slot-8 DeleteRwObject function pointers. It also verifies
 * that the backend-owned custom model-info clone has an attached
 * clump/VehicleStructure and that its vehicle type matches the base model and
 * concrete dispatch family. The generic CVehicle base is not accepted.
 *
 * This is read-only: it does not call either method, delete the current
 * RenderWare object, or create a vehicle binding. It returns only copied
 * profile/type data, never a native pointer. Call only on the verified game
 * thread.
 *
 * Returns 1 when all preflight checks pass; 0 for a stale/reused handle,
 * changed base model, inactive custom model, unsupported vehicle class, or
 * incompatible vehicle type; -1 for invalid arguments/IDs/output storage; -2
 * for an unsafe executable or unreadable native range; -3 for a backend
 * ownership/layout mismatch. output_dispatch_family uses
 * VehicleEntityDispatchFamily values.
 */
std::int32_t custom_vehicle_windows_native_preflight_vehicle_model_swap(
    std::int32_t gta_vehicle_handle,
    std::int32_t expected_base_model_id,
    std::int32_t custom_model_id,
    std::int32_t native_model_slot,
    std::uint32_t* output_entity_vtable,
    std::uint32_t* output_set_model_index_address,
    std::uint32_t* output_delete_rw_object_address,
    std::int32_t* output_vehicle_type,
    std::uint8_t* output_dispatch_family) noexcept;

/*
 * Applies one already-loaded custom vehicle model to a live GTA vehicle-pool
 * entry. The custom model-info clone and DFF clump must be owned by this backend.
 * The helper accepts only the exact stock base model supplied by the stream-in
 * record and one of the ten audited concrete GTA SA 1.0 US vehicle vftables.
 * It verifies the live slot-5 SetModelIndex and slot-8 DeleteRwObject pointers,
 * deletes the old vehicle RW instance, and dispatches the matching
 * class-specific SetModelIndex routine. Generic CVehicle and third-party
 * vtables are rejected.
 *
 * Returns 1 after the entity model index changes, 2 if already applied, 0 when
 * the entity is not ready or no change was made, -1 for invalid arguments,
 * -2 for an unsafe executable/pool layout, -3 for model ownership mismatch,
 * -4 when the full live-entity preflight no longer accepts the current
 * vehicle/dispatch state or the vtable changes between preflight and mutation,
 * -5 if rollback to the stock base model could not be verified (retain the
 * binding lease), and -6
 * if the base model was restored but one appearance component was not.
 * Must run on the verified game thread.
 */
std::int32_t custom_vehicle_windows_native_set_vehicle_model_index(
    std::int32_t gta_vehicle_handle,
    std::int32_t expected_base_model_id,
    std::int32_t custom_model_id,
    std::int32_t native_model_slot) noexcept;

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
 * Parses one verified RenderWare DFF memory buffer and attaches its clump to
 * the backend-owned CVehicleModelInfo clone. The custom TXD must be loaded and
 * its temporary loader reference must still be held. The buffer remains
 * caller-owned and must remain immutable until this function returns.
 *
 * The implementation scopes CTxdStore's current dictionary, the collision
 * plugin model-info context, and the common-vehicle texture callback around
 * RpClumpStreamRead. It restores a shared base collision when the DFF has no
 * collision chunk, and tracks a private collision for DeleteRwObject teardown.
 * It checks CVehicleStructure pool capacity before parsing/SetClump.
 *
 * Returns 1 after clump attachment and successful transfer of the temporary
 * TXD loader reference; 0 for invalid/incomplete DFF, missing TXD, or no visual
 * structure capacity; -1 for invalid IDs/buffer, -2 for unsafe profile,
 * -3 for native ownership mismatch, and other negative values for stream,
 * collision cleanup, attach, or TXD-reference transfer errors. A negative
 * result can still leave a reserved clone or cleanup-pending native state;
 * callers must query/unload/destroy it rather than freeing memory directly.
 * Must run on the verified Windows x86 GTA game thread.
 */
std::int32_t custom_vehicle_windows_native_load_vehicle_dff_from_memory(
    std::int32_t custom_model_id,
    std::int32_t native_model_slot,
    const std::uint8_t* dff_bytes,
    std::size_t dff_size) noexcept;

/*
 * Unloads a successfully attached vehicle clump via CVehicleModelInfo's native
 * DeleteRwObject path, releases the CVehicleStructure and clump TXD reference,
 * deletes any private DFF collision model, and restores the pinned shared base
 * collision pointer. It does not destroy the model-info clone or remove the
 * custom TXD pool slot; those are separate lifecycle stages.
 *
 * Returns 1 after complete/idempotent clump teardown, 0 while native resources
 * remain or cleanup cannot be proven safe, -1 for invalid IDs, -2 for unsafe
 * profile, and -3 for ownership mismatch. Must run on the verified Windows x86
 * GTA game thread.
 */
std::int32_t custom_vehicle_windows_native_unload_vehicle_dff(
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

/*
 * Finalizes a loaded custom TXD after its last model/clump reference has been
 * released by CTxdStore::RemoveRef and CStreaming::RemoveModel has completed.
 * It requires a null dictionary, an exact zero reference count, no parent,
 * and a reset TXD streaming record before removing the remaining TxdDef slot.
 *
 * Returns 1 when the TXD pool entry was removed, 0 while references/streaming
 * teardown remain, -1 for invalid custom ID, -2 for an unsafe native profile,
 * and -3 for a native ownership mismatch. Must run on the verified Windows x86
 * GTA game thread.
 */
std::int32_t custom_vehicle_windows_native_finalize_released_txd_slot(
    std::int32_t custom_model_id) noexcept;

#ifdef __cplusplus
}
#endif
