#include "custom_vehicle_android_host_api.h"

_Static_assert(CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION == 2u, "unexpected host ABI version");
_Static_assert(sizeof(((custom_vehicle_android_client_identity*)0)->application_id) == 64u, "application_id ABI drift");
_Static_assert(sizeof(((custom_vehicle_android_client_identity*)0)->game_build_id) == 65u, "game_build_id must hold a SHA-256 and NUL");

int custom_vehicle_android_host_api_c_compatibility_check(void)
{
    custom_vehicle_android_get_host_api_fn get_host_api = 0;
    return (int)CUSTOM_VEHICLE_ANDROID_HOST_REQUIRED_CAPABILITIES
        + (get_host_api != 0);
}
