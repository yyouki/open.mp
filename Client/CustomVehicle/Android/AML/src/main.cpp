#include <android/log.h>

#include <mod/amlmod.h>
#include <aml-psdk/game_sa/plugin.h>
#include "custom_vehicle_android_host_api.h"

static_assert(CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION == 1u, "unexpected Android host ABI");
static_assert(sizeof(custom_vehicle_android_host_api) >= sizeof(void*) * 8u, "host ABI structure is unexpectedly small");

MYMOD(net.pylance.customvehicle.aml, Pylance Custom Vehicle AML, 0.1.0, yyouki)

namespace
{
constexpr const char* kLogTag = "CustomVehicleAML";

// AML reports the loaded game library base; this check does not dereference it.
uintptr_t get_game_library_base() noexcept
{
    return aml == nullptr ? 0U : aml->GetLib(BASE_GAME_LIBRARY);
}

void log_profile(const char* callback_name) noexcept
{
#if defined(AML32)
    constexpr const char* kProfile = "AML32 / armeabi-v7a";
#elif defined(AML64)
    constexpr const char* kProfile = "AML64 / arm64-v8a";
#else
#error "Custom Vehicle AML supports only the documented ARM AML profiles."
#endif

    const uintptr_t game_library_base = get_game_library_base();
    if (game_library_base == 0U)
    {
        __android_log_print(
            ANDROID_LOG_ERROR,
            kLogTag,
            "%s: %s not present; no game functions or memory were accessed.",
            callback_name,
            BASE_GAME_LIBRARY);
        return;
    }

    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "%s: AML bootstrap active for %s; %s is present. No hooks or patches installed.",
        callback_name,
        kProfile,
        BASE_GAME_LIBRARY);
}
} // namespace

ON_MOD_PRELOAD()
{
    log_profile("OnModPreLoad");
}

ON_MOD_LOAD()
{
    log_profile("OnModLoad");
}

ON_MOD_UNLOAD()
{
    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "OnModUnload: diagnostics-only bootstrap unloading; no hooks to remove.");
}
