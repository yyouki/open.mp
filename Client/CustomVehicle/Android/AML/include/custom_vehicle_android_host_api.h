#ifndef CUSTOM_VEHICLE_ANDROID_HOST_API_H
#define CUSTOM_VEHICLE_ANDROID_HOST_API_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION 3u
#define CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE 63u
#define CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES (1024u * 1024u)
#define CUSTOM_VEHICLE_ANDROID_HOST_API_SYMBOL "custom_vehicle_android_get_host_api"
#define CUSTOM_VEHICLE_ANDROID_HOST_PROVIDER_LIBRARY "libsamp.so"
#define CUSTOM_VEHICLE_ANDROID_GAME_LIBRARY "libGTASA.so"

#define CUSTOM_VEHICLE_ANDROID_HOST_CAP_RPC_HOOKS (UINT64_C(1) << 0)
#define CUSTOM_VEHICLE_ANDROID_HOST_CAP_OUTGOING_RPC (UINT64_C(1) << 1)
#define CUSTOM_VEHICLE_ANDROID_HOST_CAP_GAME_THREAD_TICK (UINT64_C(1) << 2)
#define CUSTOM_VEHICLE_ANDROID_HOST_CAP_ASSET_DOWNLOAD (UINT64_C(1) << 3)
#define CUSTOM_VEHICLE_ANDROID_HOST_CAP_PROFILE_IDENTITY (UINT64_C(1) << 4)

#define CUSTOM_VEHICLE_ANDROID_HOST_REQUIRED_CAPABILITIES \
    (CUSTOM_VEHICLE_ANDROID_HOST_CAP_RPC_HOOKS | \
     CUSTOM_VEHICLE_ANDROID_HOST_CAP_OUTGOING_RPC | \
     CUSTOM_VEHICLE_ANDROID_HOST_CAP_GAME_THREAD_TICK | \
     CUSTOM_VEHICLE_ANDROID_HOST_CAP_ASSET_DOWNLOAD | \
     CUSTOM_VEHICLE_ANDROID_HOST_CAP_PROFILE_IDENTITY)

typedef enum custom_vehicle_android_host_status {
    CUSTOM_VEHICLE_ANDROID_HOST_OK = 0,
    CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT = -1,
    CUSTOM_VEHICLE_ANDROID_HOST_UNSUPPORTED_ABI = -2,
    CUSTOM_VEHICLE_ANDROID_HOST_INSUFFICIENT_BUFFER = -3,
    CUSTOM_VEHICLE_ANDROID_HOST_UNSUPPORTED_CLIENT = -4,
    CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT = -5,
    CUSTOM_VEHICLE_ANDROID_HOST_SHUTTING_DOWN = -6,
    CUSTOM_VEHICLE_ANDROID_HOST_BUSY = -7
} custom_vehicle_android_host_status;

typedef enum custom_vehicle_android_rpc_action {
    CUSTOM_VEHICLE_ANDROID_RPC_PASS_THROUGH = 0,
    CUSTOM_VEHICLE_ANDROID_RPC_CONSUME = 1,
    CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD = 2,
    CUSTOM_VEHICLE_ANDROID_RPC_REJECT = 3
} custom_vehicle_android_rpc_action;

typedef enum custom_vehicle_android_download_status {
    CUSTOM_VEHICLE_ANDROID_DOWNLOAD_OK = 0,
    CUSTOM_VEHICLE_ANDROID_DOWNLOAD_FAILED = 1,
    CUSTOM_VEHICLE_ANDROID_DOWNLOAD_CANCELLED = 2
} custom_vehicle_android_download_status;

typedef struct custom_vehicle_android_client_identity {
    uint32_t struct_size;
    uint32_t pointer_size;
    char application_id[64];
    char client_version[32];
    /* Exactly 64 lowercase hexadecimal SHA-256 characters plus NUL. */
    char game_build_id[65];
    char game_library_name[32];
} custom_vehicle_android_client_identity;

/*
 * Incoming RPCs may run on a network thread; the input payload is borrowed.
 * The host supplies a writable replacement buffer and size output for the
 * duration of this call. The callback must not retain any supplied pointer.
 *
 * PASS_THROUGH leaves the original payload unchanged. CONSUME suppresses the
 * packet. REPLACE_PAYLOAD forwards replacement_payload[0..replacement_size)
 * to the stock handler. REJECT drops the malformed/unsupported packet.
 *
 * For vehicle stream-in RPC 164, the host must provide at least
 * CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE writable bytes: the shared
 * adapter rewrites the custom model ID to its compatible base vehicle ID.
 * The replacement buffer must be writable and must not overlap the borrowed
 * input payload. RPC 227 (VehicleDownloadCompleted) is defined with an empty
 * payload; for that RPC, payload may be NULL and payload_size must be zero.
 * Other registered extension RPCs require a non-empty payload. The host must
 * reject input payloads or replacement capacities larger than
 * CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES, require a zero replacement
 * size for PASS_THROUGH/CONSUME/REJECT, and validate that a REPLACE_PAYLOAD
 * size is non-zero and no larger than both its buffer capacity and the 1 MiB
 * limit. Unknown action values must be treated as REJECT.
 */
typedef int32_t (*custom_vehicle_android_rpc_handler)(
    void* user_data,
    uint8_t rpc_id,
    const uint8_t* payload,
    size_t payload_size,
    uint8_t* replacement_payload,
    size_t replacement_capacity,
    size_t* replacement_size);

/* Called once per frame/tick by the verified game thread. */
typedef void (*custom_vehicle_android_game_thread_callback)(void* user_data);

/* Download completion runs on a worker thread; data is borrowed until return. */
typedef void (*custom_vehicle_android_download_callback)(
    void* user_data, int32_t status, const uint8_t* data, size_t data_size);

typedef struct custom_vehicle_android_host_api {
    uint32_t struct_size;
    uint32_t abi_version;
    uint64_t capabilities;
    void* host_context;
    custom_vehicle_android_client_identity identity;

    /* All host functions return HOST_OK (0) or a negative host status. */
    int32_t (*register_rpc_handler)(
        void* host_context, uint8_t rpc_id,
        custom_vehicle_android_rpc_handler callback, void* user_data,
        uint64_t* registration_handle);

    /*
     * Successful unregister is a drain barrier: no new callback starts and
     * all in-flight callbacks for the handle have returned before it returns.
     */
    int32_t (*unregister_rpc_handler)(void* host_context, uint64_t registration_handle);

    /*
     * The host copies payload bytes before returning; callers may release the
     * buffer immediately after queue_outgoing_rpc returns.
     */
    int32_t (*queue_outgoing_rpc)(
        void* host_context, uint8_t rpc_id,
        const uint8_t* payload, size_t payload_size);

    int32_t (*register_game_thread_callback)(
        void* host_context, custom_vehicle_android_game_thread_callback callback,
        void* user_data, uint64_t* registration_handle);

    /* Successful unregister also drains any game-thread callback in flight. */
    int32_t (*unregister_game_thread_callback)(void* host_context, uint64_t registration_handle);

    /*
     * The host copies URL bytes before returning. An accepted request completes
     * exactly once; callback data is borrowed until the callback returns.
     */
    int32_t (*begin_asset_download)(
        void* host_context, const char* url, uint32_t asset_type,
        uint64_t expected_size, uint32_t expected_crc32,
        custom_vehicle_android_download_callback callback, void* user_data,
        uint64_t* download_handle);

    /* Accepted cancellation completes once with DOWNLOAD_CANCELLED. */
    int32_t (*cancel_asset_download)(void* host_context, uint64_t download_handle);
} custom_vehicle_android_host_api;

/* Resolve this function from an already loaded multiplayer host library. */
typedef int32_t (*custom_vehicle_android_get_host_api_fn)(
    uint32_t requested_abi_version,
    uint32_t caller_struct_size,
    custom_vehicle_android_host_api* out_api);

/*
 * The multiplayer host must export this C symbol with default visibility,
 * support caller_struct_size, and set out_api.struct_size to the number of
 * initialized bytes. ABI v3 requires the complete structure above.
 */
#if defined(__GNUC__) || defined(__clang__)
#define CUSTOM_VEHICLE_ANDROID_HOST_EXPORT __attribute__((visibility("default")))
#else
#define CUSTOM_VEHICLE_ANDROID_HOST_EXPORT
#endif

CUSTOM_VEHICLE_ANDROID_HOST_EXPORT int32_t
custom_vehicle_android_get_host_api(
    uint32_t requested_abi_version,
    uint32_t caller_struct_size,
    custom_vehicle_android_host_api* out_api);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* CUSTOM_VEHICLE_ANDROID_HOST_API_H */
