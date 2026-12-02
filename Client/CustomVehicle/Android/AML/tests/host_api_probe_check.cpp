#include "custom_vehicle_android_host_api_probe.hpp"

#include <cstdint>
#include <cstring>
#include <type_traits>

using custom_vehicle::android::HostApiValidationResult;
using custom_vehicle::android::validateHostApi;

static_assert(CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION == 3u);
static_assert(CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE == 63u);
static_assert(CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES == 1024u * 1024u);
using ExpectedRpcHandler = std::int32_t (*)(
    void*, std::uint8_t, const std::uint8_t*, std::size_t,
    std::uint8_t*, std::size_t, std::size_t*);
static_assert(std::is_same<custom_vehicle_android_rpc_handler, ExpectedRpcHandler>::value);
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

std::int32_t testRpcHandler(
    void*,
    std::uint8_t rpc_id,
    const std::uint8_t* payload,
    std::size_t payload_size,
    std::uint8_t* replacement,
    std::size_t replacement_capacity,
    std::size_t* replacement_size)
{
    if (replacement_size == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_RPC_REJECT;
    }
    *replacement_size = 0u;

    if (payload == nullptr && payload_size != 0u)
    {
        return CUSTOM_VEHICLE_ANDROID_RPC_REJECT;
    }
    if (payload_size > CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES
        || replacement_capacity > CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES)
    {
        return CUSTOM_VEHICLE_ANDROID_RPC_REJECT;
    }
    if (rpc_id != 164u)
    {
        return CUSTOM_VEHICLE_ANDROID_RPC_PASS_THROUGH;
    }

    if (payload_size != CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE
        || replacement == nullptr
        || replacement_capacity < CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE)
    {
        return CUSTOM_VEHICLE_ANDROID_RPC_REJECT;
    }

    std::memcpy(replacement, payload, payload_size);
    replacement[2] = 0x34u; // Synthetic replacement model-ID bytes for the ABI test.
    replacement[3] = 0x12u;
    *replacement_size = payload_size;
    return CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD;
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
    std::uint8_t rpc_payload[CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE] {};
    std::uint8_t replacement[CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE] {};
    std::size_t replacement_size = 0u;

    if (testRpcHandler(nullptr, 221u, rpc_payload, sizeof(rpc_payload),
            replacement, sizeof(replacement), &replacement_size)
        != CUSTOM_VEHICLE_ANDROID_RPC_PASS_THROUGH
        || replacement_size != 0u)
    {
        return 14;
    }

    if (testRpcHandler(nullptr, 164u, rpc_payload, sizeof(rpc_payload),
            replacement, sizeof(replacement), &replacement_size)
        != CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD
        || replacement_size != sizeof(rpc_payload)
        || replacement[2] != 0x34u
        || replacement[3] != 0x12u)
    {
        return 15;
    }

    if (testRpcHandler(nullptr, 164u, rpc_payload, sizeof(rpc_payload),
            nullptr, 0u, &replacement_size)
        != CUSTOM_VEHICLE_ANDROID_RPC_REJECT
        || replacement_size != 0u)
    {
        return 16;
    }

    if (testRpcHandler(nullptr, 164u, rpc_payload, sizeof(rpc_payload),
            replacement, CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE - 1u, &replacement_size)
        != CUSTOM_VEHICLE_ANDROID_RPC_REJECT
        || replacement_size != 0u)
    {
        return 17;
    }

    if (testRpcHandler(nullptr, 164u, rpc_payload, sizeof(rpc_payload) - 1u,
            replacement, sizeof(replacement), &replacement_size)
        != CUSTOM_VEHICLE_ANDROID_RPC_REJECT
        || replacement_size != 0u)
    {
        return 18;
    }

    if (testRpcHandler(nullptr, 164u, nullptr, sizeof(rpc_payload),
            replacement, sizeof(replacement), &replacement_size)
        != CUSTOM_VEHICLE_ANDROID_RPC_REJECT
        || replacement_size != 0u)
    {
        return 19;
    }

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
