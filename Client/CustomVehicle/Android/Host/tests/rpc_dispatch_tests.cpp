#include "custom_vehicle_android_rpc_dispatch.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <cstdint>

namespace
{
using custom_vehicle::android::RpcDispatchDisposition;
using custom_vehicle::android::dispatchIncomingRpc;
using custom_vehicle::android::kRpcWorldVehicleAdd;

struct CallbackState
{
    std::int32_t action = CUSTOM_VEHICLE_ANDROID_RPC_PASS_THROUGH;
    std::size_t replacement_size = 0u;
    std::uint8_t replacement_fill = 0u;
    std::size_t calls = 0u;
    std::uint8_t last_rpc_id = 0u;
    std::size_t last_payload_size = 0u;
};

std::int32_t testCallback(
    void* user_data,
    std::uint8_t rpc_id,
    const std::uint8_t* payload,
    std::size_t payload_size,
    std::uint8_t* replacement_payload,
    std::size_t replacement_capacity,
    std::size_t* replacement_size)
{
    auto& state = *static_cast<CallbackState*>(user_data);
    ++state.calls;
    state.last_rpc_id = rpc_id;
    state.last_payload_size = payload_size;
    assert(payload != nullptr);
    assert(replacement_payload != nullptr);
    assert(replacement_size != nullptr);

    *replacement_size = state.replacement_size;
    if (state.action == CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD
        && state.replacement_size <= replacement_capacity)
    {
        for (std::size_t index = 0u; index < state.replacement_size; ++index)
        {
            replacement_payload[index] = state.replacement_fill;
        }
    }
    return state.action;
}

void testUnrelatedRpcPassesWithoutCallback()
{
    const std::array<std::uint8_t, 1> payload{{0xA5u}};
    std::array<std::uint8_t, 63> replacement{};
    CallbackState state{};

    const auto result = dispatchIncomingRpc(
        165u, payload.data(), 8u, testCallback, &state,
        replacement.data(), replacement.size());

    assert(result.disposition == RpcDispatchDisposition::ForwardOriginal);
    assert(result.payload == payload.data());
    assert(result.payload_bits == 8u);
    assert(state.calls == 0u);
}

void testRpc164PassThrough()
{
    const std::array<std::uint8_t, 63> payload{};
    std::array<std::uint8_t, 63> replacement{};
    CallbackState state{};

    const auto result = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 504u, testCallback, &state,
        replacement.data(), replacement.size());

    assert(result.disposition == RpcDispatchDisposition::ForwardOriginal);
    assert(result.payload == payload.data());
    assert(result.payload_size == 63u);
    assert(result.payload_bits == 504u);
    assert(state.calls == 1u);
    assert(state.last_payload_size == 63u);
}

void testRpc164Replacement()
{
    std::array<std::uint8_t, 63> payload{};
    std::array<std::uint8_t, 63> replacement{};
    CallbackState state{};
    state.action = CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD;
    state.replacement_size = replacement.size();
    state.replacement_fill = 0x5Au;

    const auto result = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 504u, testCallback, &state,
        replacement.data(), replacement.size());

    assert(result.disposition == RpcDispatchDisposition::ForwardReplacement);
    assert(result.payload == replacement.data());
    assert(result.payload_size == 63u);
    assert(result.payload_bits == 504u);
    assert(replacement[0] == 0x5Au);
    assert(replacement[62] == 0x5Au);
    assert(payload[0] == 0u);
}

void testMalformedRpc164IsRejectedBeforeCallback()
{
    const std::array<std::uint8_t, 63> payload{};
    std::array<std::uint8_t, 63> replacement{};
    CallbackState state{};

    const auto wrong_length = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 62u * 8u, testCallback, &state,
        replacement.data(), replacement.size());
    assert(wrong_length.disposition == RpcDispatchDisposition::Reject);
    assert(state.calls == 0u);

    const auto non_byte_aligned = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 503u, testCallback, &state,
        replacement.data(), replacement.size());
    assert(non_byte_aligned.disposition == RpcDispatchDisposition::Reject);
    assert(state.calls == 0u);
}

void testRpc164RequiresFullReplacementCapacityAndSize()
{
    const std::array<std::uint8_t, 63> payload{};
    std::array<std::uint8_t, 63> replacement{};
    CallbackState state{};
    state.action = CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD;
    state.replacement_size = 62u;

    const auto wrong_size = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 504u, testCallback, &state,
        replacement.data(), replacement.size());
    assert(wrong_size.disposition == RpcDispatchDisposition::Reject);
    assert(state.calls == 1u);

    state.calls = 0u;
    const auto insufficient_capacity = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 504u, testCallback, &state,
        replacement.data(), 62u);
    assert(insufficient_capacity.disposition == RpcDispatchDisposition::Reject);
    assert(state.calls == 0u);
}

void testExtensionConsumeAndReplace()
{
    const std::array<std::uint8_t, 3> payload{{1u, 2u, 3u}};
    std::array<std::uint8_t, 8> replacement{};
    CallbackState state{};
    state.action = CUSTOM_VEHICLE_ANDROID_RPC_CONSUME;

    const auto consumed = dispatchIncomingRpc(
        220u, payload.data(), 24u, testCallback, &state,
        replacement.data(), replacement.size());
    assert(consumed.disposition == RpcDispatchDisposition::Consume);
    assert(state.calls == 1u);

    state.action = CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD;
    state.replacement_size = 2u;
    state.replacement_fill = 0xC3u;
    const auto replaced = dispatchIncomingRpc(
        221u, payload.data(), 24u, testCallback, &state,
        replacement.data(), replacement.size());
    assert(replaced.disposition == RpcDispatchDisposition::ForwardReplacement);
    assert(replaced.payload == replacement.data());
    assert(replaced.payload_size == 2u);
    assert(replaced.payload_bits == 16u);
    assert(replacement[0] == 0xC3u);
}

void testExtensionRejectsNonByteAlignedPayload()
{
    const std::array<std::uint8_t, 3> payload{{1u, 2u, 3u}};
    std::array<std::uint8_t, 8> replacement{};
    CallbackState state{};

    const auto result = dispatchIncomingRpc(
        220u, payload.data(), 23u, testCallback, &state,
        replacement.data(), replacement.size());
    assert(result.disposition == RpcDispatchDisposition::Reject);
    assert(state.calls == 0u);
}

void testMalformedCallbackResultsAreRejected()
{
    const std::array<std::uint8_t, 2> payload{{4u, 5u}};
    std::array<std::uint8_t, 8> replacement{};
    CallbackState state{};

    state.action = 99;
    auto result = dispatchIncomingRpc(
        220u, payload.data(), 16u, testCallback, &state,
        replacement.data(), replacement.size());
    assert(result.disposition == RpcDispatchDisposition::Reject);

    state.action = CUSTOM_VEHICLE_ANDROID_RPC_PASS_THROUGH;
    state.replacement_size = 1u;
    result = dispatchIncomingRpc(
        220u, payload.data(), 16u, testCallback, &state,
        replacement.data(), replacement.size());
    assert(result.disposition == RpcDispatchDisposition::Reject);
}

void testInvalidBufferAndOversizedPayloadAreRejected()
{
    const std::array<std::uint8_t, 2> payload{{4u, 5u}};
    std::array<std::uint8_t, 8> replacement{};
    CallbackState state{};

    const auto overlapping = dispatchIncomingRpc(
        220u, payload.data(), 16u, testCallback, &state,
        const_cast<std::uint8_t*>(payload.data()), payload.size());
    assert(overlapping.disposition == RpcDispatchDisposition::Reject);
    assert(state.calls == 0u);

    const auto oversized_capacity = dispatchIncomingRpc(
        220u, payload.data(), 16u, testCallback, &state,
        replacement.data(),
        static_cast<std::size_t>(CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES) + 1u);
    assert(oversized_capacity.disposition == RpcDispatchDisposition::Reject);
    assert(state.calls == 0u);

    const auto oversized_payload = dispatchIncomingRpc(
        220u, payload.data(),
        (static_cast<std::size_t>(CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES) + 1u) * 8u,
        testCallback, &state, replacement.data(), replacement.size());
    assert(oversized_payload.disposition == RpcDispatchDisposition::Reject);
    assert(state.calls == 0u);
}
} // namespace

int main()
{
    testUnrelatedRpcPassesWithoutCallback();
    testRpc164PassThrough();
    testRpc164Replacement();
    testMalformedRpc164IsRejectedBeforeCallback();
    testRpc164RequiresFullReplacementCapacityAndSize();
    testExtensionConsumeAndReplace();
    testExtensionRejectsNonByteAlignedPayload();
    testMalformedCallbackResultsAreRejected();
    testInvalidBufferAndOversizedPayloadAreRejected();
    return 0;
}
