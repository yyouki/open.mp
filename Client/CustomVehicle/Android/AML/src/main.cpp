#include <android/log.h>
#include <dlfcn.h>

#include <mod/amlmod.h>
#include <aml-psdk/game_sa/plugin.h>

#include "custom_vehicle_android_host_api_probe.hpp"

static_assert(
    CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION == 2u,
    "unexpected Android host ABI");
static_assert(
    sizeof(custom_vehicle_android_host_api) >= sizeof(void*) * 8u,
    "host ABI structure is unexpectedly small");

MYMOD(net.pylance.customvehicle.aml, Pylance Custom Vehicle AML, 0.1.0, yyouki)

namespace
{
constexpr const char* kLogTag = "CustomVehicleAML";

// AML reports the loaded game library base; this check does not dereference it.
uintptr_t get_game_library_base() noexcept
{
    return aml == nullptr ? 0U : aml->GetLib(BASE_GAME_LIBRARY);
}

const char* host_api_validation_message(
    custom_vehicle::android::HostApiValidationResult result) noexcept
{
    using Result = custom_vehicle::android::HostApiValidationResult;
    switch (result)
    {
        case Result::Valid: return "valid ABI structure";
        case Result::StructureTooSmall: return "host API structure is too small";
        case Result::UnsupportedAbi: return "unsupported host ABI version";
        case Result::MissingCapabilities: return "required host capabilities are missing";
        case Result::MissingHostContext: return "host context is null";
        case Result::MissingFunction: return "required host function pointer is null";
        case Result::IdentityTooSmall: return "client identity structure is too small";
        case Result::PointerSizeMismatch: return "host pointer size does not match this AML ABI";
        case Result::InvalidIdentityString: return "host identity contains an invalid string";
        case Result::UnsupportedApplication: return "application ID is not an audited candidate";
        case Result::UnsupportedGameLibrary: return "game library name is not supported";
        case Result::InvalidGameFingerprint: return "game build ID is not a 64-character lowercase SHA-256";
    }

    return "unknown host API validation result";
}

void probe_multiplayer_host_api(const char* callback_name) noexcept
{
    // Open only an already-loaded client library. Never load an unknown host.
    void* host_library = dlopen(
        CUSTOM_VEHICLE_ANDROID_HOST_PROVIDER_LIBRARY,
        RTLD_NOW | RTLD_NOLOAD);

    // Do not search RTLD_DEFAULT: accept the host contract only from libsamp.so.
    void* symbol = host_library == nullptr
        ? nullptr
        : dlsym(host_library, CUSTOM_VEHICLE_ANDROID_HOST_API_SYMBOL);

    if (symbol == nullptr)
    {
        __android_log_print(
            ANDROID_LOG_INFO,
            kLogTag,
            "%s: no exported %s in the loaded multiplayer host; AML remains diagnostics-only.",
            callback_name,
            CUSTOM_VEHICLE_ANDROID_HOST_API_SYMBOL);

        if (host_library != nullptr)
        {
            (void)dlclose(host_library);
        }
        return;
    }

    const auto get_host_api =
        reinterpret_cast<custom_vehicle_android_get_host_api_fn>(symbol);
    custom_vehicle_android_host_api host_api{};

    const auto host_status = get_host_api(
        CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION,
        static_cast<std::uint32_t>(sizeof(host_api)),
        &host_api);

    if (host_status != CUSTOM_VEHICLE_ANDROID_HOST_OK)
    {
        __android_log_print(
            ANDROID_LOG_WARN,
            kLogTag,
            "%s: host ABI negotiation rejected the request with status %d.",
            callback_name,
            host_status);

        if (host_library != nullptr)
        {
            (void)dlclose(host_library);
        }
        return;
    }

    const auto validation = custom_vehicle::android::validateHostApi(
        host_api,
        static_cast<std::uint32_t>(sizeof(void*)));

    if (validation != custom_vehicle::android::HostApiValidationResult::Valid)
    {
        __android_log_print(
            ANDROID_LOG_WARN,
            kLogTag,
            "%s: host ABI was rejected: %s.",
            callback_name,
            host_api_validation_message(validation));

        if (host_library != nullptr)
        {
            (void)dlclose(host_library);
        }
        return;
    }

    __android_log_print(
        ANDROID_LOG_INFO,
        kLogTag,
        "%s: host ABI v%u is structurally valid for %s (%s), game build %s.",
        callback_name,
        host_api.abi_version,
        host_api.identity.application_id,
        host_api.identity.client_version,
        host_api.identity.game_build_id);

    // A correctly shaped host API is not yet an approved game profile. Do not
    // register RPC/tick callbacks until this exact libGTASA.so hash is reviewed
    // and added to the native compatibility allowlist.
    __android_log_print(
        ANDROID_LOG_WARN,
        kLogTag,
        "%s: no allowlisted Android game fingerprint is configured; no callbacks or model operations were enabled.",
        callback_name);

    if (host_library != nullptr)
    {
        (void)dlclose(host_library);
    }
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
        "%s: AML bootstrap active for %s; %s is present.",
        callback_name,
        kProfile,
        BASE_GAME_LIBRARY);

    probe_multiplayer_host_api(callback_name);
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
        "OnModUnload: diagnostics-only bootstrap unloading; no hooks or callbacks to remove.");
}
