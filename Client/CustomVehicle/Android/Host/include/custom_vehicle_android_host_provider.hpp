#ifndef CUSTOM_VEHICLE_ANDROID_HOST_PROVIDER_HPP
#define CUSTOM_VEHICLE_ANDROID_HOST_PROVIDER_HPP

#include <cstddef>
#include <cstdint>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

#include "custom_vehicle_android_host_api.h"
#include "custom_vehicle_android_rpc_dispatch.hpp"

namespace custom_vehicle::android
{
/*
 * Client-specific glue implements this backend using the audited RakNet
 * pre-handler, network send queue, verified game-thread tick and downloader.
 * It must copy outgoing RPC bytes and download URLs before returning.
 *
 * beginAssetDownload must not call completeAssetDownload before it returns
 * HOST_OK. A successful cancelAssetDownload must arrange exactly one
 * DOWNLOAD_CANCELLED completion on a worker thread and suppress later
 * completions for that handle.
 */
class AndroidHostBackend
{
public:
    virtual ~AndroidHostBackend() = default;

    virtual std::int32_t queueOutgoingRpc(
        std::uint8_t rpc_id,
        const std::uint8_t* payload,
        std::size_t payload_size) noexcept = 0;

    virtual std::int32_t beginAssetDownload(
        std::uint64_t download_handle,
        const char* url,
        std::uint32_t asset_type,
        std::uint64_t expected_size,
        std::uint32_t expected_crc32) noexcept = 0;

    virtual std::int32_t cancelAssetDownload(
        std::uint64_t download_handle) noexcept = 0;
};

class AndroidHostProvider final
{
public:
    explicit AndroidHostProvider(
        AndroidHostBackend& backend,
        const custom_vehicle_android_client_identity& identity) noexcept;

    AndroidHostProvider(const AndroidHostProvider&) = delete;
    AndroidHostProvider& operator=(const AndroidHostProvider&) = delete;

    /* Fill the ABI v3 function table after validating the supplied identity. */
    std::int32_t getHostApi(
        std::uint32_t requested_abi_version,
        std::uint32_t caller_struct_size,
        custom_vehicle_android_host_api* out_api) noexcept;

    /*
     * Called by the concrete client's RakPeer pre-handler. The returned
     * replacement buffer remains owned by the caller and must stay alive until
     * the stock RPC handler returns.
     */
    RpcDispatchResult dispatchIncomingRpc(
        std::uint8_t rpc_id,
        const std::uint8_t* payload,
        std::size_t payload_bits,
        std::uint8_t* replacement_payload,
        std::size_t replacement_capacity) noexcept;

    /* Call only from the positively verified game thread. */
    void runGameThreadCallbacks() noexcept;

    /* Called by the backend worker when an accepted download completes. */
    std::int32_t completeAssetDownload(
        std::uint64_t download_handle,
        std::int32_t status,
        const std::uint8_t* data,
        std::size_t data_size) noexcept;

    /*
     * Stop new work, drain callbacks and cancel outstanding downloads.
     * The provider may be destroyed only after this returns HOST_OK.
     */
    std::int32_t shutdown() noexcept;

private:
    struct CallbackRegistration;
    struct DownloadRegistration;

    enum class CallbackKind : std::uint8_t
    {
        Rpc,
        GameThread
    };

    static std::int32_t registerRpcHandler(
        void* host_context, std::uint8_t rpc_id,
        custom_vehicle_android_rpc_handler callback, void* user_data,
        std::uint64_t* registration_handle) noexcept;
    static std::int32_t unregisterRpcHandler(
        void* host_context, std::uint64_t registration_handle) noexcept;
    static std::int32_t queueOutgoingRpc(
        void* host_context, std::uint8_t rpc_id,
        const std::uint8_t* payload, std::size_t payload_size) noexcept;
    static std::int32_t registerGameThreadCallback(
        void* host_context,
        custom_vehicle_android_game_thread_callback callback,
        void* user_data, std::uint64_t* registration_handle) noexcept;
    static std::int32_t unregisterGameThreadCallback(
        void* host_context, std::uint64_t registration_handle) noexcept;
    static std::int32_t beginAssetDownload(
        void* host_context, const char* url, std::uint32_t asset_type,
        std::uint64_t expected_size, std::uint32_t expected_crc32,
        custom_vehicle_android_download_callback callback, void* user_data,
        std::uint64_t* download_handle) noexcept;
    static std::int32_t cancelAssetDownload(
        void* host_context, std::uint64_t download_handle) noexcept;

    std::int32_t registerCallback(
        CallbackKind kind,
        std::uint8_t rpc_id,
        custom_vehicle_android_rpc_handler rpc_callback,
        custom_vehicle_android_game_thread_callback tick_callback,
        void* user_data,
        std::uint64_t* registration_handle) noexcept;
    std::int32_t unregisterCallback(
        CallbackKind kind,
        std::uint64_t registration_handle) noexcept;
    std::int32_t cancelAssetDownloadImpl(
        std::uint64_t download_handle,
        bool during_shutdown) noexcept;

    std::uint64_t nextHandleLocked() noexcept;
    bool identityIsValid() const noexcept;
    void callbackFinished(
        const std::shared_ptr<CallbackRegistration>& registration) noexcept;
    void backendCallFinished() noexcept;

    AndroidHostBackend& backend_;
    custom_vehicle_android_client_identity identity_{};
    bool identity_valid_ = false;

    mutable std::mutex mutex_;
    std::condition_variable condition_;
    bool shutting_down_ = false;
    std::uint64_t next_handle_ = 1u;
    std::size_t backend_calls_in_flight_ = 0u;
    std::size_t download_callbacks_in_flight_ = 0u;

    std::unordered_map<std::uint64_t, std::shared_ptr<CallbackRegistration>> registrations_;
    std::unordered_map<std::uint8_t, std::uint64_t> rpc_registrations_;
    std::unordered_map<std::uint64_t, std::shared_ptr<CallbackRegistration>> game_registrations_;
    std::unordered_map<std::uint64_t, std::shared_ptr<DownloadRegistration>> downloads_;
};

/* Publish once from client initialization; unpublish before provider destruction. */
std::int32_t publishAndroidHostProvider(AndroidHostProvider* provider) noexcept;
std::int32_t unpublishAndroidHostProvider(AndroidHostProvider* provider) noexcept;

} // namespace custom_vehicle::android

#endif // CUSTOM_VEHICLE_ANDROID_HOST_PROVIDER_HPP
