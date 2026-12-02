#pragma once

#include <custom_vehicle/bridge.h>

#if defined(_WIN32) && defined(_MSC_VER)
#define CUSTOM_VEHICLE_WINDOWS_CALL __stdcall
#elif defined(_WIN32) && (defined(__GNUC__) || defined(__clang__))
#define CUSTOM_VEHICLE_WINDOWS_CALL __attribute__((stdcall))
#else
#define CUSTOM_VEHICLE_WINDOWS_CALL
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Exports provided by custom_vehicle_windows.asi.
 *
 * This header intentionally declares only the stable native-facing adapter
 * surface. It does not expose pointers to GTA, RenderWare, or the SDK host.
 */

#define CUSTOM_VEHICLE_WINDOWS_STATUS_INVALID_OR_UNKNOWN (-1)
#define CUSTOM_VEHICLE_WINDOWS_STATUS_STANDARD_VEHICLE 0
#define CUSTOM_VEHICLE_WINDOWS_STATUS_CUSTOM_READY 1
#define CUSTOM_VEHICLE_WINDOWS_STATUS_CUSTOM_PENDING 2

/* Stop callbacks/workers before unloading the ASI. Must not run in DllMain,
 * a network callback, or the game thread. Returns 0 while a TXD operation is
 * queued/processing or the TXD registry still owns slots; release them and retry.
 */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_Shutdown(void);

/* Game-thread SDK callback status and bounded diagnostic counters. */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_GameThreadCallbackRegistered(void);
uint32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_GameThreadTickCount(void);
/* Queue length sampled by the most recent game-thread callback; does not pop records. */
size_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_PendingVehicleCountOnGameThread(void);
/* Read-only native probe: 1 only if the live entity still uses the queued base model. */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_PendingVehicleBaseExistsOnGameThread(void);
uint32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_PendingVehicleIdOnGameThread(void);
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_PendingVehicleGtaHandleOnGameThread(void);

/* Current native GTA model ID for the probed vehicle, or -1 when unavailable. */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_PendingVehicleModelIdOnGameThread(void);

/*
 * Queue a read-only TXD pool/streaming-record vacancy probe for a later
 * verified game-thread callback. Call from a non-game thread. Returns 1 when
 * queued, 0 when unavailable,
 * already pending, or the slot is outside [0, 4999].
 */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_RequestTxdPoolSlotProbe(int32_t txd_pool_slot);

/*
 * Last TXD slot probe result:
 *   1 = pool slot and corresponding streaming record are initialized/vacant.
 *   0 = pool slot occupied or streaming record not fully reset.
 *  -1 = no result yet / no active adapter.
 *  -2 = native profile or pool memory layout failed validation.
 */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_TxdPoolSlotProbeResult(void);

/* Native TXD registry operation kinds returned by the result getter. */
enum
{
    CUSTOM_VEHICLE_WINDOWS_TXD_OPERATION_ALLOCATE = 1,
    CUSTOM_VEHICLE_WINDOWS_TXD_OPERATION_RELEASE = 2
};

/* Queue allocation/release; native work is deferred to the verified game thread.
 * Returns 1 when queued, 0 when busy/unavailable, and -1 for an invalid model ID.
 */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_RequestTxdSlotAllocation(
    int32_t custom_model_id);
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_RequestTxdSlotRelease(
    int32_t custom_model_id);

/* Read the last completed operation; returns 1 when outputs are written,
 * 0 while no completed result is available, and -1 for null output pointers.
 * operation_kind is ALLOCATE or RELEASE. For allocation, status 1 = reserved,
 * 2 = already reserved; negative values are registry/native errors. For release,
 * status 1 = released, 0 = not found, -1 = slot mismatch, -2 = not retiring,
 * -3 = still occupied/not yet unloaded, -4 = missing vacancy query, and
 * -100 = native profile/layout could not be safely verified.
 */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_TxdSlotOperationResult(
    int32_t* operation_kind,
    int32_t* custom_model_id,
    int32_t* status,
    int32_t* txd_pool_slot,
    int32_t* txd_resource_id);

/* Current number of TXD pool slots held by the registry. */
size_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_TxdSlotRegistrySize(void);

/*
 * Diagnostics for verified TXD files waiting for native parsing. The queue
 * includes the active item and is bounded by both item count and byte size.
 */
size_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_TxdLoadQueueSize(void);

/*
 * Last TXD native-load result. Returns 1 when outputs are written, 0 when no
 * result exists, and -1 for null output pointers.
 *
 * Status 1 = loaded; 2 = already loaded; negative values indicate registry,
 * native profile, parser, or cleanup errors. A failed cleanup leaves its slot
 * reserved/retired rather than allowing unsafe reuse.
 */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_TxdLoadOperationResult(
    uint32_t* checksum,
    int32_t* custom_model_id,
    int32_t* status,
    int32_t* txd_pool_slot,
    int32_t* txd_resource_id);

/* Returns the number of custom model records currently held by the adapter. */
size_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_ModelCount(void);

/* Copies one model manifest entry; returns non-zero on success. */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_CopyModel(
    size_t index,
    custom_vehicle_model_request_v1* output);

/* Decodes the exact payload bytes of server RPC 164.
 *
 * Return values:
 *  -1: malformed payload, unknown custom model, or inactive adapter.
 *   0: stock vehicle; pass the original payload to the stock handler.
 *   1: registered custom vehicle with verified and acknowledged DFF/TXD.
 *   2: registered custom vehicle whose assets are still pending.
 *
 * The output is written only for return values 0, 1, and 2.
 */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_DecodeStreamInVehicle(
    const uint8_t* payload,
    size_t payload_size,
    custom_vehicle_stream_in_vehicle_v1* output);

/* Rewrites only the model ID in an exact 63-byte RPC 164 payload.
 *
 * Return values:
 *  -1: malformed payload, unknown custom model, or inactive adapter.
 *   0: stock vehicle; output and metadata remain untouched.
 *   1: registered custom model with verified/acknowledged assets.
 *   2: registered custom model with assets still pending.
 *
 * For returns 1 and 2, the output is a copy of the original payload with only
 * the model ID field (bytes 2-5) changed to the compatible base vehicle ID.
 * Native callers must not forward it until they have queued the corresponding
 * custom-model activation for the verified game thread.
 */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_RewriteStreamInVehicle(
    const uint8_t* payload,
    size_t payload_size,
    uint8_t* output,
    size_t output_capacity,
    size_t* output_size,
    int32_t* custom_model_id,
    int32_t* base_model_id);

/* Rechecks local verification plus server acknowledgement for both assets. */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_IsModelReady(
    int32_t custom_model_id);

/* Number of custom stream-in records waiting for game-thread processing. */
size_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_PendingVehicleCount(void);

/* Pop one copied RPC 164 record. Call only from the verified GTA game thread.
 * Returns 1 when a record is copied, 0 when the queue is empty, or -1 on error.
 */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_PopPendingVehicle(
    custom_vehicle_stream_in_vehicle_v1* output);

/* Cancel a not-yet-popped stream-in record after the corresponding RPC 165. */
int32_t CUSTOM_VEHICLE_WINDOWS_CALL CustomVehicleWindows_CancelPendingVehicle(
    uint16_t vehicle_id);

#ifdef __cplusplus
}
#endif

#undef CUSTOM_VEHICLE_WINDOWS_CALL
