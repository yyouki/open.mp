#include "custom_vehicle_android_host_api_probe.hpp"

#include <cstdint>
#include <cstring>
#include <type_traits>

using custom_vehicle::android::HostApiValidationResult;
using custom_vehicle::android::validateHostApi;

static_assert(CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION == 2u);
static_assert(sizeof(((custom_vehicle_android_client_identity*)nullptr)->game_build_id) == 65u);
static_assert(std::is_same<
    custom_vehicle_android_get_host_api_fn,
    std::int32_t (*)(std::uint32_t, std::uint32_t, custom_vehicle_android_host_api*)>::value);

namespace
{
std::int32_t registerRpc(
    void*, std::uint8_t, custom_vehicle_android_rpc_handler, void*, std::uint64_t* handle)
{
    if (handle != nullptr)
    {
        *handle = 1u;
    }
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

std::int32_t unregisterRpc(void*, std::uint64_t)
{
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

std::int32_t queueRpc(void*, std::uint8_t, const std::uint8_t*, std::size_t)
{
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

std::int32_t registerTick(
    void*, custom_vehicle_android_game_thread_callback, void*, std::uint64_t* handle)
{
    if (handle != nullptr)
    {
        *handle = 2u;
    }
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

std::int32_t unregisterTick(void*, std::uint64_t)
{
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

std::int32_t beginDownload(
    void*, const char*, std::uint32_t, std::uint64_t, std::uint32_t,
    custom_vehicle_android_download_callback, void*, std::uint64_t* handle)
{
    if (handle != nullptr)
    {
        *handle = 3u;
    }
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

std::int32_t cancelDownload(void*, std::uint64_t)
{
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

custom_vehicle_android_host_api makeValidApi()
{
    custom_vehicle_android_host_api api{};
    api.struct_size = static_cast<std::uint32_t>(sizeof(api));
    api.abi_version = CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION;
    api.capabilities = CUSTOM_VEHICLE_ANDROID_HOST_REQUIRED_CAPABILITIES;
    static int host_context_token = 0;
    api.host_context = &host_context_token;
    api.identity.struct_size =
        static_cast<std::uint32_t>(sizeof(custom_vehicle_android_client_identity));
    api.identity.pointer_size = static_cast<std::uint32_t>(sizeof(void*));
    std::strcpy(api.identity.application_id, "com.samp.mobile");
    std::strcpy(api.identity.client_version, "0.8.2.1");
    std::strcpy(api.identity.game_library_name, CUSTOM_VEHICLE_ANDROID_GAME_LIBRARY);
    std::memset(api.identity.game_build_id, 'a', 64u);
    api.identity.game_build_id[64] = '\0';

    api.register_rpc_handler = &registerRpc;
    api.unregister_rpc_handler = &unregisterRpc;
    api.queue_outgoing_rpc = &queueRpc;
    api.register_game_thread_callback = &registerTick;
    api.unregister_game_thread_callback = &unregisterTick;
    api.begin_asset_download = &beginDownload;
    api.cancel_asset_download = &cancelDownload;
    return api;
}

bool expects(
    const custom_vehicle_android_host_api& api,
    HostApiValidationResult expected)
{
    return validateHostApi(api, static_cast<std::uint32_t>(sizeof(void*))) == expected;
}
} // namespace

int main()
{
    const auto valid = makeValidApi();
    if (!expects(valid, HostApiValidationResult::Valid))
    {
        return 1;
    }

    auto invalid = valid;
    invalid.struct_size = 0u;
    if (!expects(invalid, HostApiValidationResult::StructureTooSmall))
    {
        return 2;
    }

    invalid = valid;
    invalid.abi_version += 1u;
    if (!expects(invalid, HostApiValidationResult::UnsupportedAbi))
    {
        return 3;
    }

    invalid = valid;
    invalid.capabilities = 0u;
    if (!expects(invalid, HostApiValidationResult::MissingCapabilities))
    {
        return 4;
    }

    invalid = valid;
    invalid.host_context = nullptr;
    if (!expects(invalid, HostApiValidationResult::MissingHostContext))
    {
        return 5;
    }

    invalid = valid;
    invalid.cancel_asset_download = nullptr;
    if (!expects(invalid, HostApiValidationResult::MissingFunction))
    {
        return 6;
    }

    invalid = valid;
    invalid.identity.struct_size = 0u;
    if (!expects(invalid, HostApiValidationResult::IdentityTooSmall))
    {
        return 7;
    }

    invalid = valid;
    invalid.identity.pointer_size += 1u;
    if (!expects(invalid, HostApiValidationResult::PointerSizeMismatch))
    {
        return 8;
    }

    invalid = valid;
    std::strcpy(invalid.identity.application_id, "com.gta.game");
    if (!expects(invalid, HostApiValidationResult::Valid))
    {
        return 13;
    }

    invalid = valid;
    std::strcpy(invalid.identity.application_id, "unknown.client");
    if (!expects(invalid, HostApiValidationResult::UnsupportedApplication))
    {
        return 9;
    }

    invalid = valid;
    std::strcpy(invalid.identity.game_library_name, "libOther.so");
    if (!expects(invalid, HostApiValidationResult::UnsupportedGameLibrary))
    {
        return 10;
    }

    invalid = valid;
    invalid.identity.game_build_id[0] = 'A';
    if (!expects(invalid, HostApiValidationResult::InvalidGameFingerprint))
    {
        return 11;
    }

    invalid = valid;
    std::memset(invalid.identity.client_version, 'v', sizeof(invalid.identity.client_version));
    if (!expects(invalid, HostApiValidationResult::InvalidIdentityString))
    {
        return 12;
    }

    return 0;
}
