#include "custom_vehicle_android_host_api.h"

_Static_assert(CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION == 3u, "unexpected host ABI version");
_Static_assert(CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE == 63u, "RPC 164 rewrite size drift");
_Static_assert(sizeof(((custom_vehicle_android_client_identity*)0)->application_id) == 64u, "application_id ABI drift");
_Static_assert(sizeof(((custom_vehicle_android_client_identity*)0)->game_build_id) == 65u, "game_build_id must hold a SHA-256 and NUL");

static int32_t compatible_rpc_handler(
    void* user_data,
    uint8_t rpc_id,
    const uint8_t* payload,
    size_t payload_size,
    uint8_t* replacement_payload,
    size_t replacement_capacity,
    size_t* replacement_size)
{
    (void)user_data;
    (void)rpc_id;
    (void)payload;
    (void)payload_size;
    (void)replacement_payload;
    (void)replacement_capacity;
    if (replacement_size != 0) {
        *replacement_size = 0;
    }
    return CUSTOM_VEHICLE_ANDROID_RPC_PASS_THROUGH;
}

int custom_vehicle_android_host_api_c_compatibility_check(void)
{
    custom_vehicle_android_get_host_api_fn get_host_api = 0;
    custom_vehicle_android_rpc_handler rpc_handler = &compatible_rpc_handler;
    return (int)CUSTOM_VEHICLE_ANDROID_HOST_REQUIRED_CAPABILITIES
        + (get_host_api != 0)
        + (rpc_handler != 0);
}
