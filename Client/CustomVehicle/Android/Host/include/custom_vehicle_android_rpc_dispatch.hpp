#ifndef CUSTOM_VEHICLE_ANDROID_RPC_DISPATCH_HPP
#define CUSTOM_VEHICLE_ANDROID_RPC_DISPATCH_HPP

#include <cstddef>
#include <cstdint>

#include "custom_vehicle_android_host_api.h"

namespace custom_vehicle::android
{
constexpr std::uint8_t kRpcWorldVehicleAdd = 164u;
constexpr std::uint8_t kFirstCustomVehicleRpc = 220u;
constexpr std::uint8_t kLastCustomVehicleRpc = 227u;
constexpr std::uint8_t kRpcVehicleDownloadCompleted = 227u;

enum class RpcDispatchDisposition : std::uint8_t
{
    ForwardOriginal,
    ForwardReplacement,
    Consume,
    Reject
};

/*
 * The payload pointer is valid only for the duration of the host's current
 * pre-handler dispatch. A replacement buffer must remain alive until the
 * caller has returned from the stock RPC handler.
 */
struct RpcDispatchResult
{
    RpcDispatchDisposition disposition;
    const std::uint8_t* payload;
    std::size_t payload_size;
    std::size_t payload_bits;
};

inline bool isCustomVehicleRpc(std::uint8_t rpc_id) noexcept
{
    return rpc_id == kRpcWorldVehicleAdd
        || (rpc_id >= kFirstCustomVehicleRpc && rpc_id <= kLastCustomVehicleRpc);
}

inline bool rangesOverlap(
    const std::uint8_t* first,
    std::size_t first_size,
    const std::uint8_t* second,
    std::size_t second_size) noexcept
{
    if (first_size == 0u || second_size == 0u)
    {
        return false;
    }

    const auto first_address = reinterpret_cast<std::uintptr_t>(first);
    const auto second_address = reinterpret_cast<std::uintptr_t>(second);

    // Compare address differences instead of adding lengths, avoiding overflow.
    return first_address <= second_address
        ? second_address - first_address < first_size
        : first_address - second_address < second_size;
}

inline RpcDispatchResult forwardOriginal(
    const std::uint8_t* payload,
    std::size_t payload_bits) noexcept
{
    return {
        RpcDispatchDisposition::ForwardOriginal,
        payload,
        payload_bits / 8u + (payload_bits % 8u == 0u ? 0u : 1u),
        payload_bits
    };
}

inline RpcDispatchResult consumeRpc() noexcept
{
    return {RpcDispatchDisposition::Consume, nullptr, 0u, 0u};
}

inline RpcDispatchResult rejectRpc() noexcept
{
    return {RpcDispatchDisposition::Reject, nullptr, 0u, 0u};
}

/*
 * Run an ABI v3 callback at the client's pre-handler RPC dispatch point.
 *
 * The caller must register callbacks only for RPC 164 and extension RPCs
 * 220-227. Unrelated RPC IDs are never passed through this byte-oriented ABI.
 * Malformed target packets fail closed. This function does not call the
 * original stock RPC handler: the caller must do so for either Forward*
 * result, while keeping replacement_payload alive through that call.
 */
inline RpcDispatchResult dispatchIncomingRpc(
    std::uint8_t rpc_id,
    const std::uint8_t* payload,
    std::size_t payload_bits,
    custom_vehicle_android_rpc_handler callback,
    void* callback_user_data,
    std::uint8_t* replacement_payload,
    std::size_t replacement_capacity) noexcept
{
    if (!isCustomVehicleRpc(rpc_id) || callback == nullptr)
    {
        // Do not alter unrelated traffic or traffic without a registered hook.
        return forwardOriginal(payload, payload_bits);
    }

    constexpr std::size_t kMaxPayloadBytes =
        CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES;
    constexpr std::size_t kRpc164PayloadBytes =
        CUSTOM_VEHICLE_ANDROID_RPC164_PAYLOAD_SIZE;

    // RPC 227 is defined by open.mp as a zero-payload completion signal.
    // Its RakPeer path invokes the stock callback in a separate zero-bit branch.
    const bool is_empty_completion = rpc_id == kRpcVehicleDownloadCompleted;
    if ((payload_bits == 0u && !is_empty_completion)
        || (payload_bits != 0u && (is_empty_completion || payload == nullptr))
        || payload_bits > kMaxPayloadBytes * 8u
        || payload_bits % 8u != 0u)
    {
        return rejectRpc();
    }

    const std::size_t payload_size = payload_bits / 8u;
    if (rpc_id == kRpcWorldVehicleAdd && payload_size != kRpc164PayloadBytes)
    {
        return rejectRpc();
    }

    if (replacement_payload == nullptr || replacement_capacity == 0u
        || replacement_capacity > kMaxPayloadBytes
        || (rpc_id == kRpcWorldVehicleAdd
            && replacement_capacity < kRpc164PayloadBytes)
        || rangesOverlap(
            payload, payload_size, replacement_payload, replacement_capacity))
    {
        return rejectRpc();
    }

    std::size_t replacement_size = 0u;
    const std::int32_t action = callback(
        callback_user_data,
        rpc_id,
        payload,
        payload_size,
        replacement_payload,
        replacement_capacity,
        &replacement_size);

    switch (action)
    {
        case CUSTOM_VEHICLE_ANDROID_RPC_PASS_THROUGH:
            return replacement_size == 0u
                ? forwardOriginal(payload, payload_bits)
                : rejectRpc();

        case CUSTOM_VEHICLE_ANDROID_RPC_CONSUME:
            return replacement_size == 0u ? consumeRpc() : rejectRpc();

        case CUSTOM_VEHICLE_ANDROID_RPC_REJECT:
            return rejectRpc();

        case CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD:
            if (replacement_size == 0u
                || replacement_size > replacement_capacity
                || replacement_size > kMaxPayloadBytes
                || (rpc_id == kRpcWorldVehicleAdd
                    && replacement_size != kRpc164PayloadBytes))
            {
                return rejectRpc();
            }

            return {
                RpcDispatchDisposition::ForwardReplacement,
                replacement_payload,
                replacement_size,
                replacement_size * 8u
            };

        default:
            // Unknown callback actions are never forwarded to the stock handler.
            return rejectRpc();
    }
}
} // namespace custom_vehicle::android

#endif // CUSTOM_VEHICLE_ANDROID_RPC_DISPATCH_HPP
