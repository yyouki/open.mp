#include "custom_vehicle_android_host_provider.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <limits>
#include <new>
#include <utility>
#include <vector>

namespace
{
using custom_vehicle::android::AndroidHostProvider;

std::atomic<AndroidHostProvider*> g_active_provider{nullptr};
thread_local const AndroidHostProvider* g_callback_provider = nullptr;

class CallbackScope final
{
public:
    explicit CallbackScope(const AndroidHostProvider* provider) noexcept
        : previous_(g_callback_provider)
    {
        g_callback_provider = provider;
    }

    ~CallbackScope()
    {
        g_callback_provider = previous_;
    }

    CallbackScope(const CallbackScope&) = delete;
    CallbackScope& operator=(const CallbackScope&) = delete;

private:
    const AndroidHostProvider* previous_;
};

bool hasTerminatedString(const char* value, std::size_t capacity) noexcept
{
    return value != nullptr && capacity != 0u
        && std::memchr(value, '\0', capacity) != nullptr;
}

bool isNonEmptyString(const char* value, std::size_t capacity) noexcept
{
    if (!hasTerminatedString(value, capacity))
    {
        return false;
    }
    return value[0] != '\0';
}

bool isLowercaseSha256(const char* value) noexcept
{
    if (value == nullptr || value[64] != '\0')
    {
        return false;
    }

    for (std::size_t i = 0u; i < 64u; ++i)
    {
        const char ch = value[i];
        if (!((ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'f')))
        {
            return false;
        }
    }
    return true;
}

bool isSupportedApplication(const char* value) noexcept
{
    return std::strcmp(value, "com.samp.mobile") == 0
        || std::strcmp(value, "com.gta.game") == 0;
}

bool isSupportedRpc(std::uint8_t rpc_id) noexcept
{
    return rpc_id == 164u || (rpc_id >= 220u && rpc_id <= 227u);
}

bool isValidUrl(const char* url, std::size_t length) noexcept
{
    if (length == 0u || length > 4096u)
    {
        return false;
    }
    return std::strncmp(url, "https://", 8u) == 0
        || std::strncmp(url, "http://", 7u) == 0;
}

constexpr std::size_t kMaximumRegistrations = 64u;
constexpr std::size_t kMaximumDownloads = 16u;
constexpr std::size_t kMaximumDownloadSize = 512u * 1024u * 1024u;
constexpr std::size_t kMaximumUrlLength = 4096u;
} // namespace

namespace custom_vehicle::android
{
struct AndroidHostProvider::CallbackRegistration
{
    CallbackKind kind = CallbackKind::Rpc;
    std::uint8_t rpc_id = 0u;
    custom_vehicle_android_rpc_handler rpc_callback = nullptr;
    custom_vehicle_android_game_thread_callback tick_callback = nullptr;
    void* user_data = nullptr;
    std::size_t in_flight = 0u;
    bool accepting = true;
};

struct AndroidHostProvider::DownloadRegistration
{
    custom_vehicle_android_download_callback callback = nullptr;
    void* user_data = nullptr;
};

namespace
{
struct RpcCallbackContext
{
    custom_vehicle_android_rpc_handler callback;
    void* user_data;
};

std::int32_t invokeRegisteredRpc(
    void* user_data,
    std::uint8_t rpc_id,
    const std::uint8_t* payload,
    std::size_t payload_size,
    std::uint8_t* replacement_payload,
    std::size_t replacement_capacity,
    std::size_t* replacement_size) noexcept
{
    auto* registration = static_cast<RpcCallbackContext*>(user_data);
    if (registration == nullptr || registration->callback == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_RPC_REJECT;
    }

    try
    {
        return registration->callback(
            registration->user_data,
            rpc_id,
            payload,
            payload_size,
            replacement_payload,
            replacement_capacity,
            replacement_size);
    }
    catch (...)
    {
        if (replacement_size != nullptr)
        {
            *replacement_size = 0u;
        }
        return CUSTOM_VEHICLE_ANDROID_RPC_REJECT;
    }
}
} // namespace

AndroidHostProvider::AndroidHostProvider(
    AndroidHostBackend& backend,
    const custom_vehicle_android_client_identity& identity) noexcept
    : backend_(backend), identity_(identity)
{
    identity_valid_ = identityIsValid();
}

bool AndroidHostProvider::identityIsValid() const noexcept
{
    if (identity_.struct_size < sizeof(custom_vehicle_android_client_identity)
        || identity_.pointer_size != sizeof(void*))
    {
        return false;
    }

    if (!isNonEmptyString(identity_.application_id, sizeof(identity_.application_id))
        || !isSupportedApplication(identity_.application_id)
        || !isNonEmptyString(identity_.client_version, sizeof(identity_.client_version))
        || !isNonEmptyString(identity_.game_library_name, sizeof(identity_.game_library_name))
        || std::strcmp(identity_.game_library_name, CUSTOM_VEHICLE_ANDROID_GAME_LIBRARY) != 0
        || !isLowercaseSha256(identity_.game_build_id))
    {
        return false;
    }

    return true;
}

std::int32_t AndroidHostProvider::getHostApi(
    std::uint32_t requested_abi_version,
    std::uint32_t caller_struct_size,
    custom_vehicle_android_host_api* out_api) noexcept
{
    if (out_api == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }
    if (requested_abi_version != CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_UNSUPPORTED_ABI;
    }
    if (caller_struct_size < sizeof(custom_vehicle_android_host_api))
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INSUFFICIENT_BUFFER;
    }
    if (!identity_valid_)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_UNSUPPORTED_CLIENT;
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (shutting_down_)
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_SHUTTING_DOWN;
        }
    }

    custom_vehicle_android_host_api api{};
    api.struct_size = sizeof(custom_vehicle_android_host_api);
    api.abi_version = CUSTOM_VEHICLE_ANDROID_HOST_ABI_VERSION;
    api.capabilities = CUSTOM_VEHICLE_ANDROID_HOST_REQUIRED_CAPABILITIES;
    api.host_context = this;
    api.identity = identity_;
    api.register_rpc_handler = &AndroidHostProvider::registerRpcHandler;
    api.unregister_rpc_handler = &AndroidHostProvider::unregisterRpcHandler;
    api.queue_outgoing_rpc = &AndroidHostProvider::queueOutgoingRpc;
    api.register_game_thread_callback = &AndroidHostProvider::registerGameThreadCallback;
    api.unregister_game_thread_callback = &AndroidHostProvider::unregisterGameThreadCallback;
    api.begin_asset_download = &AndroidHostProvider::beginAssetDownload;
    api.cancel_asset_download = &AndroidHostProvider::cancelAssetDownload;
    *out_api = api;
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

std::uint64_t AndroidHostProvider::nextHandleLocked() noexcept
{
    for (std::size_t attempt = 0u; attempt < kMaximumRegistrations + kMaximumDownloads + 2u; ++attempt)
    {
        std::uint64_t candidate = next_handle_++;
        if (candidate == 0u)
        {
            candidate = next_handle_++;
        }
        if (candidate != 0u
            && registrations_.find(candidate) == registrations_.end()
            && downloads_.find(candidate) == downloads_.end())
        {
            return candidate;
        }
    }
    return 0u;
}

std::int32_t AndroidHostProvider::registerCallback(
    CallbackKind kind,
    std::uint8_t rpc_id,
    custom_vehicle_android_rpc_handler rpc_callback,
    custom_vehicle_android_game_thread_callback tick_callback,
    void* user_data,
    std::uint64_t* registration_handle) noexcept
{
    if (registration_handle == nullptr
        || (kind == CallbackKind::Rpc
            && (!isSupportedRpc(rpc_id) || rpc_callback == nullptr))
        || (kind == CallbackKind::GameThread && tick_callback == nullptr))
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }

    try
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (shutting_down_)
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_SHUTTING_DOWN;
        }
        if (registrations_.size() >= kMaximumRegistrations)
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT;
        }
        if (kind == CallbackKind::Rpc && rpc_registrations_.find(rpc_id) != rpc_registrations_.end())
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
        }

        const std::uint64_t handle = nextHandleLocked();
        if (handle == 0u)
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT;
        }

        auto registration = std::make_shared<CallbackRegistration>();
        registration->kind = kind;
        registration->rpc_id = rpc_id;
        registration->rpc_callback = rpc_callback;
        registration->tick_callback = tick_callback;
        registration->user_data = user_data;
        registrations_.emplace(handle, registration);
        if (kind == CallbackKind::Rpc)
        {
            rpc_registrations_.emplace(rpc_id, handle);
        }
        else
        {
            game_registrations_.emplace(handle, registration);
        }
        *registration_handle = handle;
        return CUSTOM_VEHICLE_ANDROID_HOST_OK;
    }
    catch (...)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT;
    }
}

std::int32_t AndroidHostProvider::unregisterCallback(
    CallbackKind kind,
    std::uint64_t registration_handle) noexcept
{
    if (registration_handle == 0u)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }
    if (g_callback_provider == this)
    {
        // Waiting for the current callback would deadlock its own drain barrier.
        return CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
    }

    std::unique_lock<std::mutex> lock(mutex_);
    const auto found = registrations_.find(registration_handle);
    if (found == registrations_.end() || found->second->kind != kind)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }

    const auto registration = found->second;
    registration->accepting = false;
    if (kind == CallbackKind::Rpc)
    {
        const auto rpc_found = rpc_registrations_.find(registration->rpc_id);
        if (rpc_found != rpc_registrations_.end() && rpc_found->second == registration_handle)
        {
            rpc_registrations_.erase(rpc_found);
        }
    }
    else
    {
        game_registrations_.erase(registration_handle);
    }

    condition_.wait(lock, [&registration]() {
        return registration->in_flight == 0u;
    });
    registrations_.erase(registration_handle);
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

void AndroidHostProvider::callbackFinished(
    const std::shared_ptr<CallbackRegistration>& registration) noexcept
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (registration->in_flight > 0u)
    {
        --registration->in_flight;
    }
    condition_.notify_all();
}

void AndroidHostProvider::backendCallFinished() noexcept
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (backend_calls_in_flight_ > 0u)
    {
        --backend_calls_in_flight_;
    }
    condition_.notify_all();
}

RpcDispatchResult AndroidHostProvider::dispatchIncomingRpc(
    std::uint8_t rpc_id,
    const std::uint8_t* payload,
    std::size_t payload_bits,
    std::uint8_t* replacement_payload,
    std::size_t replacement_capacity) noexcept
{
    std::shared_ptr<CallbackRegistration> registration;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = rpc_registrations_.find(rpc_id);
        if (found == rpc_registrations_.end() || shutting_down_)
        {
            return ::custom_vehicle::android::forwardOriginal(payload, payload_bits);
        }
        const auto registered = registrations_.find(found->second);
        if (registered == registrations_.end() || !registered->second->accepting)
        {
            return ::custom_vehicle::android::forwardOriginal(payload, payload_bits);
        }
        registration = registered->second;
        ++registration->in_flight;
    }

    RpcDispatchResult result{};
    RpcCallbackContext rpc_context{
        registration->rpc_callback,
        registration->user_data
    };
    {
        CallbackScope callback_scope(this);
        result = ::custom_vehicle::android::dispatchIncomingRpc(
            rpc_id,
            payload,
            payload_bits,
            &invokeRegisteredRpc,
            &rpc_context,
            replacement_payload,
            replacement_capacity);
    }
    callbackFinished(registration);
    return result;
}

void AndroidHostProvider::runGameThreadCallbacks() noexcept
{
    std::vector<std::shared_ptr<CallbackRegistration>> candidates;
    try
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (shutting_down_)
            {
                return;
            }
            candidates.reserve(game_registrations_.size());
            for (const auto& item : game_registrations_)
            {
                candidates.push_back(item.second);
            }
        }

        for (const auto& registration : candidates)
        {
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (shutting_down_ || !registration->accepting)
                {
                    continue;
                }
                ++registration->in_flight;
            }

            {
                CallbackScope callback_scope(this);
                try
                {
                    registration->tick_callback(registration->user_data);
                }
                catch (...)
                {
                    // A foreign callback cannot unwind through the host tick.
                }
            }
            callbackFinished(registration);
        }
    }
    catch (...)
    {
        // Allocation failure skips this tick; it never escapes the game loop.
    }
}

std::int32_t AndroidHostProvider::completeAssetDownload(
    std::uint64_t download_handle,
    std::int32_t status,
    const std::uint8_t* data,
    std::size_t data_size) noexcept
{
    if (download_handle == 0u
        || (status != CUSTOM_VEHICLE_ANDROID_DOWNLOAD_OK
            && status != CUSTOM_VEHICLE_ANDROID_DOWNLOAD_FAILED
            && status != CUSTOM_VEHICLE_ANDROID_DOWNLOAD_CANCELLED))
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }

    if (status == CUSTOM_VEHICLE_ANDROID_DOWNLOAD_OK)
    {
        if (data == nullptr || data_size == 0u || data_size > kMaximumDownloadSize)
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
        }
    }
    else if (data != nullptr || data_size != 0u)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }

    std::shared_ptr<DownloadRegistration> registration;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = downloads_.find(download_handle);
        if (found == downloads_.end())
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
        }
        registration = found->second;
        downloads_.erase(found);
        ++download_callbacks_in_flight_;
    }

    {
        CallbackScope callback_scope(this);
        try
        {
            registration->callback(registration->user_data, status, data, data_size);
        }
        catch (...)
        {
            // Do not allow a foreign completion callback to unwind into a worker.
        }
    }

    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (download_callbacks_in_flight_ > 0u)
        {
            --download_callbacks_in_flight_;
        }
        condition_.notify_all();
    }
    return CUSTOM_VEHICLE_ANDROID_HOST_OK;
}

std::int32_t AndroidHostProvider::shutdown() noexcept
{
    if (g_callback_provider == this)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
    }

    std::vector<std::uint64_t> pending_downloads;
    try
    {
        {
            std::unique_lock<std::mutex> lock(mutex_);
            shutting_down_ = true;
            rpc_registrations_.clear();
            game_registrations_.clear();
            for (auto& item : registrations_)
            {
                item.second->accepting = false;
            }
            condition_.wait(lock, [this]() {
                if (backend_calls_in_flight_ != 0u || download_callbacks_in_flight_ != 0u)
                {
                    return false;
                }
                for (const auto& item : registrations_)
                {
                    if (item.second->in_flight != 0u)
                    {
                        return false;
                    }
                }
                return true;
            });
            registrations_.clear();

            pending_downloads.reserve(downloads_.size());
            for (const auto& item : downloads_)
            {
                pending_downloads.push_back(item.first);
            }
        }

        bool cancellation_failed = false;
        for (const std::uint64_t handle : pending_downloads)
        {
            const std::int32_t result = cancelAssetDownloadImpl(handle, true);
            if (result != CUSTOM_VEHICLE_ANDROID_HOST_OK)
            {
                std::lock_guard<std::mutex> lock(mutex_);
                // A completion callback may have won the race against cancellation.
                if (downloads_.find(handle) != downloads_.end())
                {
                    cancellation_failed = true;
                }
            }
        }

        std::unique_lock<std::mutex> lock(mutex_);
        condition_.wait(lock, [this]() {
            return backend_calls_in_flight_ == 0u
                && download_callbacks_in_flight_ == 0u;
        });
        return downloads_.empty() && !cancellation_failed
            ? CUSTOM_VEHICLE_ANDROID_HOST_OK
            : CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
    }
    catch (...)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT;
    }
}

std::int32_t AndroidHostProvider::cancelAssetDownloadImpl(
    std::uint64_t download_handle,
    bool during_shutdown) noexcept
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (!during_shutdown && shutting_down_)
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_SHUTTING_DOWN;
        }
        if (downloads_.find(download_handle) == downloads_.end())
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
        }
        ++backend_calls_in_flight_;
    }

    std::int32_t backend_status = CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
    try
    {
        backend_status = backend_.cancelAssetDownload(download_handle);
    }
    catch (...)
    {
        backend_status = CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
    }
    if (backend_status != CUSTOM_VEHICLE_ANDROID_HOST_OK)
    {
        backendCallFinished();
        return backend_status;
    }

    const std::int32_t completion_status = completeAssetDownload(
        download_handle,
        CUSTOM_VEHICLE_ANDROID_DOWNLOAD_CANCELLED,
        nullptr,
        0u);
    backendCallFinished();

    if (completion_status == CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        // A worker may have completed concurrently with the successful cancel.
        if (downloads_.find(download_handle) == downloads_.end())
        {
            return CUSTOM_VEHICLE_ANDROID_HOST_OK;
        }
    }
    return completion_status;
}

std::int32_t AndroidHostProvider::registerRpcHandler(
    void* host_context, std::uint8_t rpc_id,
    custom_vehicle_android_rpc_handler callback, void* user_data,
    std::uint64_t* registration_handle) noexcept
{
    if (host_context == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }
    return static_cast<AndroidHostProvider*>(host_context)->registerCallback(
        CallbackKind::Rpc, rpc_id, callback, nullptr, user_data, registration_handle);
}

std::int32_t AndroidHostProvider::unregisterRpcHandler(
    void* host_context, std::uint64_t registration_handle) noexcept
{
    if (host_context == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }
    return static_cast<AndroidHostProvider*>(host_context)->unregisterCallback(
        CallbackKind::Rpc, registration_handle);
}

std::int32_t AndroidHostProvider::queueOutgoingRpc(
    void* host_context, std::uint8_t rpc_id,
    const std::uint8_t* payload, std::size_t payload_size) noexcept
{
    if (host_context == nullptr
        || rpc_id < 220u || rpc_id > 227u
        || payload_size > CUSTOM_VEHICLE_ANDROID_MAX_RPC_PAYLOAD_BYTES
        || (payload == nullptr && payload_size != 0u))
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }

    auto& provider = *static_cast<AndroidHostProvider*>(host_context);
    try
    {
        std::vector<std::uint8_t> owned_payload;
        if (payload_size != 0u)
        {
            owned_payload.assign(payload, payload + payload_size);
        }

        {
            std::lock_guard<std::mutex> lock(provider.mutex_);
            if (provider.shutting_down_)
            {
                return CUSTOM_VEHICLE_ANDROID_HOST_SHUTTING_DOWN;
            }
            ++provider.backend_calls_in_flight_;
        }

        std::int32_t result = CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
        try
        {
            result = provider.backend_.queueOutgoingRpc(
                rpc_id,
                owned_payload.empty() ? nullptr : owned_payload.data(),
                owned_payload.size());
        }
        catch (...)
        {
            result = CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
        }
        provider.backendCallFinished();
        return result;
    }
    catch (...)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT;
    }
}

std::int32_t AndroidHostProvider::registerGameThreadCallback(
    void* host_context,
    custom_vehicle_android_game_thread_callback callback,
    void* user_data, std::uint64_t* registration_handle) noexcept
{
    if (host_context == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }
    return static_cast<AndroidHostProvider*>(host_context)->registerCallback(
        CallbackKind::GameThread, 0u, nullptr, callback, user_data, registration_handle);
}

std::int32_t AndroidHostProvider::unregisterGameThreadCallback(
    void* host_context, std::uint64_t registration_handle) noexcept
{
    if (host_context == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }
    return static_cast<AndroidHostProvider*>(host_context)->unregisterCallback(
        CallbackKind::GameThread, registration_handle);
}

std::int32_t AndroidHostProvider::beginAssetDownload(
    void* host_context, const char* url, std::uint32_t asset_type,
    std::uint64_t expected_size, std::uint32_t expected_crc32,
    custom_vehicle_android_download_callback callback, void* user_data,
    std::uint64_t* download_handle) noexcept
{
    if (host_context == nullptr || url == nullptr || callback == nullptr
        || download_handle == nullptr
        || (asset_type != 1u && asset_type != 2u)
        || expected_size == 0u || expected_size > kMaximumDownloadSize)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }

    std::size_t url_length = 0u;
    while (url_length < kMaximumUrlLength && url[url_length] != '\0')
    {
        ++url_length;
    }
    if (url_length == kMaximumUrlLength || !isValidUrl(url, url_length))
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }

    auto& provider = *static_cast<AndroidHostProvider*>(host_context);
    try
    {
        const std::string owned_url(url, url_length);
        std::uint64_t handle = 0u;
        {
            std::lock_guard<std::mutex> lock(provider.mutex_);
            if (provider.shutting_down_)
            {
                return CUSTOM_VEHICLE_ANDROID_HOST_SHUTTING_DOWN;
            }
            if (provider.downloads_.size() >= kMaximumDownloads)
            {
                return CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT;
            }
            handle = provider.nextHandleLocked();
            if (handle == 0u)
            {
                return CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT;
            }
            auto registration = std::make_shared<DownloadRegistration>();
            registration->callback = callback;
            registration->user_data = user_data;
            provider.downloads_.emplace(handle, std::move(registration));
            ++provider.backend_calls_in_flight_;
        }

        std::int32_t result = CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
        try
        {
            result = provider.backend_.beginAssetDownload(
                handle, owned_url.c_str(), asset_type, expected_size, expected_crc32);
        }
        catch (...)
        {
            result = CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
        }
        provider.backendCallFinished();

        if (result != CUSTOM_VEHICLE_ANDROID_HOST_OK)
        {
            std::lock_guard<std::mutex> lock(provider.mutex_);
            provider.downloads_.erase(handle);
            provider.condition_.notify_all();
            return result;
        }

        *download_handle = handle;
        return CUSTOM_VEHICLE_ANDROID_HOST_OK;
    }
    catch (...)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_RESOURCE_LIMIT;
    }
}

std::int32_t AndroidHostProvider::cancelAssetDownload(
    void* host_context, std::uint64_t download_handle) noexcept
{
    if (host_context == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }
    return static_cast<AndroidHostProvider*>(host_context)->cancelAssetDownloadImpl(
        download_handle, false);
}

std::int32_t publishAndroidHostProvider(AndroidHostProvider* provider) noexcept
{
    if (provider == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }
    AndroidHostProvider* expected = nullptr;
    return g_active_provider.compare_exchange_strong(expected, provider)
        ? CUSTOM_VEHICLE_ANDROID_HOST_OK
        : CUSTOM_VEHICLE_ANDROID_HOST_BUSY;
}

std::int32_t unpublishAndroidHostProvider(AndroidHostProvider* provider) noexcept
{
    if (provider == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
    }
    AndroidHostProvider* expected = provider;
    return g_active_provider.compare_exchange_strong(expected, nullptr)
        ? CUSTOM_VEHICLE_ANDROID_HOST_OK
        : CUSTOM_VEHICLE_ANDROID_HOST_INVALID_ARGUMENT;
}
} // namespace custom_vehicle::android

extern "C" CUSTOM_VEHICLE_ANDROID_HOST_EXPORT std::int32_t
custom_vehicle_android_get_host_api(
    std::uint32_t requested_abi_version,
    std::uint32_t caller_struct_size,
    custom_vehicle_android_host_api* out_api)
{
    auto* provider = g_active_provider.load();
    if (provider == nullptr)
    {
        return CUSTOM_VEHICLE_ANDROID_HOST_UNSUPPORTED_CLIENT;
    }
    return provider->getHostApi(
        requested_abi_version, caller_struct_size, out_api);
}
