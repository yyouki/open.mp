#ifndef CUSTOM_VEHICLE_ANDROID_HOST_API_PROBE_HPP
#define CUSTOM_VEHICLE_ANDROID_HOST_API_PROBE_HPP

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "custom_vehicle_android_host_api.h"

namespace custom_vehicle::android
{
enum class HostApiValidationResult : std::uint32_t
{
    Valid = 0,
    StructureTooSmall,
    UnsupportedAbi,
    MissingCapabilities,
    MissingHostContext,
    MissingFunction,
    IdentityTooSmall,
    PointerSizeMismatch,
    InvalidIdentityString,
    UnsupportedApplication,
    UnsupportedGameLibrary,
    InvalidGameFingerprint
};

inline bool hasNonEmptyTerminatedString(const char* value, std::size_t capacity) noexcept
{
    if (value == nullptr || capacity == 0u)
    {
        return false;
    }

    const auto* terminator = static_cast<const char*>(std::memchr(value, '\0', capacity));
    return terminator != nullptr && terminator != value;
}

inline bool isLowercaseSha256(const char* value, std::size_t capacity) noexcept
{
    if (value == nullptr || capacity < 65u || value[64] != '\0')
    {
        return false;
    }

    for (std::size_t index = 0; index < 64u; ++index)
    {
        const char ch = value[index];
        const bool is_digit = ch >= '0' && ch <= '9';
        const bool is_lower_hex = ch >= 'a' && ch <= 'f';
        if (!is_digit && !is_lower_hex)
        {
            return false;
        }
    }

    return true;
}

/*
 * This validates only the versioned host contract. It does not prove that the
 * reported game binary is allowlisted, and it never invokes a host callback.
 */
inline HostApiValidationResult validateHostApi(
    const custom_vehicle_android_host_api& api,
    std::uint32_t expected_pointer_size) noexcept
{
    if (api.struct_size < sizeof(custom_vehicle_android_host_api))
    {
        return HostApiValidationResult::StructureTooSmall;
    }

    if (api.abi_version != CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION)
    {
        return HostApiValidationResult::UnsupportedAbi;
    }

    if ((api.capabilities & CUSTOM_VEHICLE_ANDROID_HOST_REQUIRED_CAPABILITIES)
        != CUSTOM_VEHICLE_ANDROID_HOST_REQUIRED_CAPABILITIES)
    {
        return HostApiValidationResult::MissingCapabilities;
    }

    if (api.host_context == nullptr)
    {
        return HostApiValidationResult::MissingHostContext;
    }

    if (api.register_rpc_handler == nullptr
        || api.unregister_rpc_handler == nullptr
        || api.queue_outgoing_rpc == nullptr
        || api.register_game_thread_callback == nullptr
        || api.unregister_game_thread_callback == nullptr
        || api.begin_asset_download == nullptr
        || api.cancel_asset_download == nullptr)
    {
        return HostApiValidationResult::MissingFunction;
    }

    const auto& identity = api.identity;
    if (identity.struct_size < sizeof(custom_vehicle_android_client_identity))
    {
        return HostApiValidationResult::IdentityTooSmall;
    }

    if (identity.pointer_size != expected_pointer_size)
    {
        return HostApiValidationResult::PointerSizeMismatch;
    }

    if (!hasNonEmptyTerminatedString(
            identity.application_id, sizeof(identity.application_id))
        || !hasNonEmptyTerminatedString(
            identity.client_version, sizeof(identity.client_version))
        || !hasNonEmptyTerminatedString(
            identity.game_library_name, sizeof(identity.game_library_name)))
    {
        return HostApiValidationResult::InvalidIdentityString;
    }

    const bool known_application =
        std::strcmp(identity.application_id, "com.samp.mobile") == 0
        || std::strcmp(identity.application_id, "com.gta.game") == 0;
    if (!known_application)
    {
        return HostApiValidationResult::UnsupportedApplication;
    }

    if (std::strcmp(
            identity.game_library_name,
            CUSTOM_VEHICLE_ANDROID_GAME_LIBRARY) != 0)
    {
        return HostApiValidationResult::UnsupportedGameLibrary;
    }

    if (!isLowercaseSha256(
            identity.game_build_id, sizeof(identity.game_build_id)))
    {
        return HostApiValidationResult::InvalidGameFingerprint;
    }

    return HostApiValidationResult::Valid;
}
} // namespace custom_vehicle::android

#endif /* CUSTOM_VEHICLE_ANDROID_HOST_API_PROBE_HPP */
