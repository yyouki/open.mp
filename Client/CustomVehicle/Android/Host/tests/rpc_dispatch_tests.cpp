#include "custom_vehicle_android_rpc_dispatch.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstddef>
#include <cstdint>

namespace
{
#define CHECK(condition) \
    do \
    { \
        if (!(condition)) \
        { \
            std::fprintf(stderr, "CHECK failed: %s (%s:%d)\\n", #condition, __FILE__, __LINE__); \
            std::abort(); \
        } \
    } while (false)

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
    CHECK(payload != nullptr || payload_size == 0u);
    CHECK(replacement_payload != nullptr);
    CHECK(replacement_size != nullptr);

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

    CHECK(result.disposition == RpcDispatchDisposition::ForwardOriginal);
    CHECK(result.payload == payload.data());
    CHECK(result.payload_bits == 8u);
    CHECK(state.calls == 0u);
}

void testNonByteAlignedUnrelatedRpcPassesUnchanged()
{
    const std::array<std::uint8_t, 1> payload{{0xD2u}};
    std::array<std::uint8_t, 63> replacement{};
    CallbackState state{};

    const auto result = dispatchIncomingRpc(
        165u, payload.data(), 5u, testCallback, &state,
        replacement.data(), replacement.size());

    CHECK(result.disposition == RpcDispatchDisposition::ForwardOriginal);
    CHECK(result.payload == payload.data());
    CHECK(result.payload_size == 1u);
    CHECK(result.payload_bits == 5u);
    CHECK(state.calls == 0u);
}

void testRpc164PassThrough()
{
    const std::array<std::uint8_t, 63> payload{};
    std::array<std::uint8_t, 63> replacement{};
    CallbackState state{};

    const auto result = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 504u, testCallback, &state,
        replacement.data(), replacement.size());

    CHECK(result.disposition == RpcDispatchDisposition::ForwardOriginal);
    CHECK(result.payload == payload.data());
    CHECK(result.payload_size == 63u);
    CHECK(result.payload_bits == 504u);
    CHECK(state.calls == 1u);
    CHECK(state.last_payload_size == 63u);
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

    CHECK(result.disposition == RpcDispatchDisposition::ForwardReplacement);
    CHECK(result.payload == replacement.data());
    CHECK(result.payload_size == 63u);
    CHECK(result.payload_bits == 504u);
    CHECK(replacement[0] == 0x5Au);
    CHECK(replacement[62] == 0x5Au);
    CHECK(payload[0] == 0u);
}

void testMalformedRpc164IsRejectedBeforeCallback()
{
    const std::array<std::uint8_t, 63> payload{};
    std::array<std::uint8_t, 63> replacement{};
    CallbackState state{};

    const auto wrong_length = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 62u * 8u, testCallback, &state,
        replacement.data(), replacement.size());
    CHECK(wrong_length.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 0u);

    const auto non_byte_aligned = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 503u, testCallback, &state,
        replacement.data(), replacement.size());
    CHECK(non_byte_aligned.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 0u);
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
    CHECK(wrong_size.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 1u);

    state.calls = 0u;
    const auto insufficient_capacity = dispatchIncomingRpc(
        kRpcWorldVehicleAdd, payload.data(), 504u, testCallback, &state,
        replacement.data(), 62u);
    CHECK(insufficient_capacity.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 0u);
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
    CHECK(consumed.disposition == RpcDispatchDisposition::Consume);
    CHECK(state.calls == 1u);

    state.action = CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD;
    state.replacement_size = 2u;
    state.replacement_fill = 0xC3u;
    const auto replaced = dispatchIncomingRpc(
        221u, payload.data(), 24u, testCallback, &state,
        replacement.data(), replacement.size());
    CHECK(replaced.disposition == RpcDispatchDisposition::ForwardReplacement);
    CHECK(replaced.payload == replacement.data());
    CHECK(replaced.payload_size == 2u);
    CHECK(replaced.payload_bits == 16u);
    CHECK(replacement[0] == 0xC3u);
}

void testRpc227ZeroLengthCompletionCanBeConsumed()
{
    // RPC 227 is intentionally empty; a null borrowed input is valid here.
    std::array<std::uint8_t, 1> replacement{};
    CallbackState state{};

    const auto pass_through = dispatchIncomingRpc(
        227u, nullptr, 0u, testCallback, &state,
        replacement.data(), replacement.size());
    CHECK(pass_through.disposition == RpcDispatchDisposition::ForwardOriginal);
    CHECK(pass_through.payload == nullptr);
    CHECK(pass_through.payload_size == 0u);
    CHECK(pass_through.payload_bits == 0u);
    CHECK(state.calls == 1u);

    state.calls = 0u;
    state.action = CUSTOM_VEHICLE_ANDROID_RPC_CONSUME;
    const auto consumed = dispatchIncomingRpc(
        227u, nullptr, 0u, testCallback, &state,
        replacement.data(), replacement.size());

    CHECK(consumed.disposition == RpcDispatchDisposition::Consume);
    CHECK(state.calls == 1u);
    CHECK(state.last_rpc_id == 227u);
    CHECK(state.last_payload_size == 0u);
}

void testOtherExtensionRpcRejectsEmptyPayload()
{
    std::array<std::uint8_t, 1> replacement{};
    CallbackState state{};

    const auto result = dispatchIncomingRpc(
        226u, nullptr, 0u, testCallback, &state,
        replacement.data(), replacement.size());

    CHECK(result.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 0u);
}

void testExtensionRejectsNonByteAlignedPayload()
{
    const std::array<std::uint8_t, 3> payload{{1u, 2u, 3u}};
    std::array<std::uint8_t, 8> replacement{};
    CallbackState state{};

    const auto result = dispatchIncomingRpc(
        220u, payload.data(), 23u, testCallback, &state,
        replacement.data(), replacement.size());
    CHECK(result.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 0u);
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
    CHECK(result.disposition == RpcDispatchDisposition::Reject);

    state.action = CUSTOM_VEHICLE_ANDROID_RPC_PASS_THROUGH;
    state.replacement_size = 1u;
    result = dispatchIncomingRpc(
        220u, payload.data(), 16u, testCallback, &state,
        replacement.data(), replacement.size());
    CHECK(result.disposition == RpcDispatchDisposition::Reject);
}

void testConsumeRejectsUnexpectedReplacementSize()
{
    const std::array<std::uint8_t, 2> payload{{8u, 9u}};
    std::array<std::uint8_t, 8> replacement{};
    CallbackState state{};
    state.action = CUSTOM_VEHICLE_ANDROID_RPC_CONSUME;
    state.replacement_size = 1u;

    const auto result = dispatchIncomingRpc(
        220u, payload.data(), 16u, testCallback, &state,
        replacement.data(), replacement.size());
    CHECK(result.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 1u);
}

void testInvalidBufferAndOversizedPayloadAreRejected()
{
    const std::array<std::uint8_t, 2> payload{{4u, 5u}};
    std::array<std::uint8_t, 8> replacement{};
    CallbackState state{};

    const auto overlapping = dispatchIncomingRpc(
        220u, payload.data(), 16u, testCallback, &state,
        const_cast<std::uint8_t*>(payload.data()), payload.size());
    CHECK(overlapping.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 0u);

    const auto oversized_capacity = dispatchIncomingRpc(
        220u, payload.data(), 16u, testCallback, &state,
        replacement.data(),
        static_cast<std::size_t>(CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES) + 1u);
    CHECK(oversized_capacity.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 0u);

    const auto oversized_payload = dispatchIncomingRpc(
        220u, payload.data(),
        (static_cast<std::size_t>(CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES) + 1u) * 8u,
        testCallback, &state, replacement.data(), replacement.size());
    CHECK(oversized_payload.disposition == RpcDispatchDisposition::Reject);
    CHECK(state.calls == 0u);
}
} // namespace

int main()
{
    testUnrelatedRpcPassesWithoutCallback();
    testNonByteAlignedUnrelatedRpcPassesUnchanged();
    testRpc164PassThrough();
    testRpc164Replacement();
    testMalformedRpc164IsRejectedBeforeCallback();
    testRpc164RequiresFullReplacementCapacityAndSize();
    testExtensionConsumeAndReplace();
    testRpc227ZeroLengthCompletionCanBeConsumed();
    testOtherExtensionRpcRejectsEmptyPayload();
    testExtensionRejectsNonByteAlignedPayload();
    testMalformedCallbackResultsAreRejected();
    testConsumeRejectsUnexpectedReplacementSize();
    testInvalidBufferAndOversizedPayloadAreRejected();
    return 0;
}
