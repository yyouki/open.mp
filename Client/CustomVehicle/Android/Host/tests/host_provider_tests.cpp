#include "custom_vehicle_android_host_provider.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <future>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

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

using custom_vehicle::android::AndroidHostBackend;
using custom_vehicle::android::AndroidHostProvider;
using custom_vehicle::android::RpcDispatchDisposition;

struct FakeBackend final : AndroidHostBackend
{
    std::vector<std::uint8_t> queued_payload;
    std::uint8_t queued_rpc = 0u;
    std::string download_url;
    std::uint64_t last_download_handle = 0u;
    std::size_t begin_count = 0u;
    std::size_t cancel_count = 0u;
    AndroidHostProvider* owner = nullptr;

    std::int32_t queueOutgoingRpc(
        std::uint8_t rpc_id,
        const std::uint8_t* payload,
        std::size_t payload_size) noexcept override
    {
        queued_rpc = rpc_id;
        queued_payload.clear();
        if (payload_size != 0u)
        {
            queued_payload.assign(payload, payload + payload_size);
        }
        return CUSTOM_VEHICLE_ANDROID_HOST_OK;
    }

    std::int32_t beginAssetDownload(
        std::uint64_t download_handle,
        const char* url,
        std::uint32_t,
        std::uint64_t,
        std::uint32_t) noexcept override
    {
        last_download_handle = download_handle;
        download_url = url;
        ++begin_count;
        return CUSTOM_VEHICLE_ANDROID_HOST_OK;
    }

    std::int32_t cancelAssetDownload(std::uint64_t handle) noexcept override
    {
        ++cancel_count;
        if (owner == nullptr)
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
        }
        try
        {
            // Model the real backend contract: completion comes from a worker.
            std::thread worker([this, handle]() {
                (void)owner->completeAssetDownload(
                    handle, CUSTOM_VEHICLE_ANDROID_DOWNLOAD_CANCELLED, nullptr, 0u);
            });
            worker.join();
            return CUSTOM_VEHICLE_ANDROID_HOST_OK;
        }
        catch (...)
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
        }
    }
};

struct RpcState
{
    std::size_t calls = 0u;
};

std::int32_t replaceRpc(
    void* user_data,
    std::uint8_t,
    const std::uint8_t* payload,
    std::size_t payload_size,
    std::uint8_t* replacement,
    std::size_t replacement_capacity,
    std::size_t* replacement_size)
{
    auto& state = *static_cast<RpcState*>(user_data);
    ++state.calls;
    if (payload == nullptr || replacement == nullptr || replacement_size == nullptr
        || payload_size > replacement_capacity)
    {
        return CUSTOM_VEHICLE_ANDROID_RPC_REJECT;
    }
    std::memcpy(replacement, payload, payload_size);
    *replacement_size = payload_size;
    return CUSTOM_VEHICLE_ANDROID_RPC_REPLACE_PAYLOAD;
}

void countTick(void* user_data)
{
    ++*static_cast<std::size_t*>(user_data);
}

struct DownloadState
{
    std::size_t calls = 0u;
    std::int32_t status = -1;
    std::size_t data_size = 0u;
    std::uint8_t first_byte = 0u;
    std::thread::id callback_thread{};
};

void onDownload(
    void* user_data,
    std::int32_t status,
    const std::uint8_t* data,
    std::size_t data_size)
{
    auto& state = *static_cast<DownloadState*>(user_data);
    ++state.calls;
    state.status = status;
    state.data_size = data_size;
    state.first_byte = data_size == 0u ? 0u : data[0];
    state.callback_thread = std::this_thread::get_id();
}

custom_vehicle_android_client_identity validIdentity()
{
    custom_vehicle_android_client_identity identity{};
    identity.struct_size = sizeof(identity);
    identity.pointer_size = sizeof(void*);
    std::strcpy(identity.application_id, "com.samp.mobile");
    std::strcpy(identity.client_version, "0.8.2.1");
    std::memset(identity.game_build_id, 'a', 64u);
    identity.game_build_id[64] = '\0';
    std::strcpy(identity.game_library_name, "libGTASA.so");
    return identity;
}

void testApiNegotiationAndIdentityValidation()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    custom_vehicle_android_host_api api{};

    CHECK(provider.getHostApi(
        CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION,
        sizeof(api) - 1u,
        &api) == CUSTOM_VEHICLE_ANDROID_HOST_INSUFFICIENT_BUFFER);
    CHECK(provider.getHostApi(
        CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION + 1u,
        sizeof(api),
        &api) == CUSTOM_VEHICLE_ANDROID_HOST_UNSUPPORTED_ABI);
    CHECK(provider.getHostApi(
        CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION,
        sizeof(api),
        &api) == CUSTOM_VEHICLE_ANDROID_HOST_OK);
    CHECK(api.abi_version == CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION);
    CHECK(api.host_context == &provider);
    CHECK(api.capabilities == CUSTOM_VEHICLE_ANDROID_HOST_REQUIRED_CAPABILITIES);
    CHECK(api.identity.pointer_size == sizeof(void*));
    CHECK(api.register_rpc_handler != nullptr);
    CHECK(api.unregister_game_thread_callback != nullptr);

    auto invalid_identity = validIdentity();
    invalid_identity.game_build_id[0] = 'A';
    AndroidHostProvider unsupported(backend, invalid_identity);
    CHECK(unsupported.getHostApi(
        CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION,
        sizeof(api),
        &api) == CUSTOM_VEHICLE_ANDROID_HOST_UNSUPPORTED_CLIENT);
}

void testPublishedProviderExport()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    custom_vehicle_android_host_api api{};

    CHECK(custom_vehicle::android::publishAndroidHostProvider(&provider)
        == CUSTOM_VEHICLE_ANDROID_HOST_OK);
    CHECK(custom_vehicle_android_get_host_api(
        CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION,
        sizeof(api),
        &api) == CUSTOM_VEHICLE_ANDROID_HOST_OK);
    CHECK(api.host_context == &provider);
    CHECK(custom_vehicle::android::unpublishAndroidHostProvider(&provider)
        == CUSTOM_VEHICLE_ANDROID_HOST_OK);
    CHECK(custom_vehicle_android_get_host_api(
        CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION,
        sizeof(api),
        &api) == CUSTOM_VEHICLE_ANDROID_HOST_UNSUPPORTED_CLIENT);
    CHECK(provider.shutdown() == CUSTOM_VEHICLE_ANDROID_HOST_OK);
}

void testRpcRegistrationDispatchAndUnregister()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    custom_vehicle_android_host_api api{};
    CHECK(provider.getHostApi(3u, sizeof(api), &api) == 0);

    RpcState state{};
    std::uint64_t handle = 0u;
    CHECK(api.register_rpc_handler(
        api.host_context, 164u, &replaceRpc, &state, &handle) == 0);
    CHECK(handle != 0u);

    std::uint64_t duplicate = 0u;
    CHECK(api.register_rpc_handler(
        api.host_context, 164u, &replaceRpc, &state, &duplicate)
        == CUSTOM_VEHICLE_ANDROID_HOST_BUSY);

    std::array<std::uint8_t, 63> payload{};
    std::array<std::uint8_t, 63> replacement{};
    payload[2] = 0x2Au;
    const auto result = provider.dispatchIncomingRpc(
        164u, payload.data(), 504u, replacement.data(), replacement.size());
    CHECK(result.disposition == RpcDispatchDisposition::ForwardReplacement);
    CHECK(result.payload == replacement.data());
    CHECK(result.payload_size == payload.size());
    CHECK(result.payload_bits == 504u);
    CHECK(replacement[2] == 0x2Au);
    CHECK(state.calls == 1u);

    CHECK(api.unregister_rpc_handler(api.host_context, handle) == 0);
    const auto passthrough = provider.dispatchIncomingRpc(
        164u, payload.data(), 504u, replacement.data(), replacement.size());
    CHECK(passthrough.disposition == RpcDispatchDisposition::ForwardOriginal);
    CHECK(state.calls == 1u);
}

void testGameThreadCallbacksAndUnregister()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    custom_vehicle_android_host_api api{};
    CHECK(provider.getHostApi(3u, sizeof(api), &api) == 0);

    std::size_t ticks = 0u;
    std::uint64_t handle = 0u;
    CHECK(api.register_game_thread_callback(
        api.host_context, &countTick, &ticks, &handle) == 0);
    provider.runGameThreadCallbacks();
    provider.runGameThreadCallbacks();
    CHECK(ticks == 2u);
    CHECK(api.unregister_game_thread_callback(api.host_context, handle) == 0);
    provider.runGameThreadCallbacks();
    CHECK(ticks == 2u);
}

void testGameThreadRegistryIsBounded()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    custom_vehicle_android_host_api api{};
    CHECK(provider.getHostApi(3u, sizeof(api), &api) == 0);

    std::array<std::uint64_t, 64u> handles{};
    std::array<std::size_t, 64u> ticks{};
    for (std::size_t index = 0u; index < handles.size(); ++index)
    {
        CHECK(api.register_game_thread_callback(
            api.host_context, &countTick, &ticks[index], &handles[index]) == 0);
    }

    std::uint64_t extra_handle = 0u;
    std::size_t extra_ticks = 0u;
    CHECK(api.register_game_thread_callback(
        api.host_context, &countTick, &extra_ticks, &extra_handle)
        == CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT);

    provider.runGameThreadCallbacks();
    for (const auto tick_count : ticks)
    {
        CHECK(tick_count == 1u);
    }
    CHECK(extra_ticks == 0u);

    for (const auto handle : handles)
    {
        CHECK(api.unregister_game_thread_callback(api.host_context, handle) == 0);
    }
}

void testOutgoingRpcCopiesPayload()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    custom_vehicle_android_host_api api{};
    CHECK(provider.getHostApi(3u, sizeof(api), &api) == 0);

    std::array<std::uint8_t, 3> payload{{1u, 2u, 3u}};
    CHECK(api.queue_outgoing_rpc(api.host_context, 223u, payload.data(), payload.size()) == 0);
    payload[0] = 0xFFu;
    CHECK(backend.queued_rpc == 223u);
    CHECK(backend.queued_payload.size() == 3u);
    CHECK(backend.queued_payload[0] == 1u);
    CHECK(api.queue_outgoing_rpc(api.host_context, 165u, payload.data(), payload.size())
        == CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT);
}

void testDownloadCompletionAndCancellation()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    backend.owner = &provider;
    custom_vehicle_android_host_api api{};
    CHECK(provider.getHostApi(3u, sizeof(api), &api) == 0);

    DownloadState completed{};
    std::uint64_t first_handle = 0u;
    CHECK(api.begin_asset_download(
        api.host_context, "https://example.test/car.dff",
        1u, 3u, 0x12345678u, &onDownload, &completed, &first_handle) == 0);
    CHECK(first_handle == backend.last_download_handle);
    CHECK(backend.download_url == "https://example.test/car.dff");
    const std::array<std::uint8_t, 3> data{{0x7Bu, 0x11u, 0x22u}};
    std::thread completion_worker([&]() {
        CHECK(provider.completeAssetDownload(
            first_handle, CUSTOM_VEHICLE_ANDROID_DOWNLOAD_OK,
            data.data(), data.size()) == 0);
    });
    completion_worker.join();
    CHECK(completed.callback_thread != std::this_thread::get_id());
    CHECK(completed.calls == 1u);
    CHECK(completed.status == CUSTOM_VEHICLE_ANDROID_DOWNLOAD_OK);
    CHECK(completed.data_size == 3u);
    CHECK(completed.first_byte == 0x7Bu);
    CHECK(provider.completeAssetDownload(
        first_handle, CUSTOM_VEHICLE_ANDROID_DOWNLOAD_FAILED, nullptr, 0u)
        == CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT);

    DownloadState cancelled{};
    std::uint64_t second_handle = 0u;
    CHECK(api.begin_asset_download(
        api.host_context, "https://example.test/car.txd",
        2u, 5u, 0x87654321u, &onDownload, &cancelled, &second_handle) == 0);
    CHECK(api.cancel_asset_download(api.host_context, second_handle) == 0);
    CHECK(backend.cancel_count == 1u);
    CHECK(cancelled.calls == 1u);
    CHECK(cancelled.status == CUSTOM_VEHICLE_ANDROID_DOWNLOAD_CANCELLED);
    CHECK(cancelled.data_size == 0u);
}

struct BlockingRpcState
{
    std::mutex mutex;
    std::condition_variable condition;
    bool entered = false;
    bool release = false;
};

std::int32_t blockingRpc(
    void* user_data,
    std::uint8_t,
    const std::uint8_t*,
    std::size_t,
    std::uint8_t*,
    std::size_t,
    std::size_t* replacement_size)
{
    auto& state = *static_cast<BlockingRpcState*>(user_data);
    *replacement_size = 0u;
    std::unique_lock<std::mutex> lock(state.mutex);
    state.entered = true;
    state.condition.notify_all();
    state.condition.wait(lock, [&state]() { return state.release; });
    return CUSTOM_VEHICLE_ANDROID_RPC_PASS_THROUGH;
}

void testUnregisterDrainsInFlightRpcCallback()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    custom_vehicle_android_host_api api{};
    CHECK(provider.getHostApi(3u, sizeof(api), &api) == 0);

    BlockingRpcState state{};
    std::uint64_t handle = 0u;
    CHECK(api.register_rpc_handler(
        api.host_context, 220u, &blockingRpc, &state, &handle) == 0);

    const std::array<std::uint8_t, 1> payload{{0x42u}};
    std::array<std::uint8_t, 8> replacement{};
    std::thread dispatch_thread([&]() {
        (void)provider.dispatchIncomingRpc(
            220u, payload.data(), 8u, replacement.data(), replacement.size());
    });

    {
        std::unique_lock<std::mutex> lock(state.mutex);
        state.condition.wait(lock, [&state]() { return state.entered; });
    }

    std::atomic<bool> unregister_started{false};
    std::atomic<bool> unregister_finished{false};
    std::int32_t unregister_result = CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
    std::thread unregister_thread([&]() {
        unregister_started.store(true);
        unregister_result = api.unregister_rpc_handler(api.host_context, handle);
        unregister_finished.store(true);
    });

    while (!unregister_started.load())
    {
        std::this_thread::yield();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(30));
    CHECK(!unregister_finished.load());

    {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.release = true;
    }
    state.condition.notify_all();

    dispatch_thread.join();
    unregister_thread.join();
    CHECK(unregister_result == CUSTOM_VEHICLE_ANDROID_HOST_OK);
    CHECK(unregister_finished.load());
}

void testShutdownDrainsAcceptedDownloadCancellation()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    backend.owner = &provider;
    custom_vehicle_android_host_api api{};
    CHECK(provider.getHostApi(3u, sizeof(api), &api) == 0);

    DownloadState cancelled{};
    std::uint64_t handle = 0u;
    CHECK(api.begin_asset_download(
        api.host_context, "https://example.test/pending.dff",
        1u, 8u, 0xABCD1234u, &onDownload, &cancelled, &handle) == 0);
    CHECK(provider.shutdown() == CUSTOM_VEHICLE_ANDROID_HOST_OK);
    CHECK(cancelled.calls == 1u);
    CHECK(cancelled.status == CUSTOM_VEHICLE_ANDROID_DOWNLOAD_CANCELLED);
}

void testShutdownDrainsAndRejectsNewRegistrations()
{
    FakeBackend backend;
    AndroidHostProvider provider(backend, validIdentity());
    custom_vehicle_android_host_api api{};
    CHECK(provider.getHostApi(3u, sizeof(api), &api) == 0);
    CHECK(provider.shutdown() == CUSTOM_VEHICLE_ANDROID_HOST_OK);

    std::uint64_t handle = 0u;
    RpcState state{};
    CHECK(api.register_rpc_handler(
        api.host_context, 220u, &replaceRpc, &state, &handle)
        == CUSTOM_VEHICLE_ANDROID_HOST_SHUTTING_DOWN);
    CHECK(provider.getHostApi(3u, sizeof(api), &api)
        == CUSTOM_VEHICLE_ANDROID_HOST_SHUTTING_DOWN);
}

} // namespace

int main()
{
    testApiNegotiationAndIdentityValidation();
    testPublishedProviderExport();
    testRpcRegistrationDispatchAndUnregister();
    testGameThreadCallbacksAndUnregister();
    testGameThreadRegistryIsBounded();
    testOutgoingRpcCopiesPayload();
    testDownloadCompletionAndCancellation();
    testUnregisterDrainsInFlightRpcCallback();
    testShutdownDrainsAcceptedDownloadCancellation();
    testShutdownDrainsAndRejectsNewRegistrations();
    return 0;
}
