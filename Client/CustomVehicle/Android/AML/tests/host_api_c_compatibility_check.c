#include "custom_vehicle_android_host_api.h"

_Static_assert(CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION == 1u, "unexpected host ABI version");
_Static_assert(sizeof(((custom_vehicle_android_client_identity*)0)->application_id) == 64u, "application_id ABI drift");
_Static_assert(sizeof(((custom_vehicle_android_client_identity*)0)->game_build_id) == 64u, "game_build_id ABI drift");

/* Compile-only check that the contract remains valid C for both AML ABIs. */
int custom_vehicle_android_host_api_c_compatibility_check(void)
{
    return (int)CUSTOM_VEHICLE_ANDROID_HOST_REQUIRED_CAPABILITIES;
}
