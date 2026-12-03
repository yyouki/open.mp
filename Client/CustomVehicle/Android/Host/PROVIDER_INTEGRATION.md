# Android ABI v3 host integration components

This directory contains reusable, platform-neutral C++17 components for a
concrete Android multiplayer client to implement the ABI v3 contract.

- `include/custom_vehicle_android_rpc_dispatch.hpp`: validates incoming RPC
  actions and preserves unrelated stock traffic.
- `include/custom_vehicle_android_host_provider.hpp` and
  `src/android_host_provider.cpp`: implements the versioned host function
  table, registration handles, callback drain barriers, outgoing RPC copying,
  download completion/cancellation, identity validation, and the exported
  `custom_vehicle_android_get_host_api` entry point.
- `tests/`: focused tests for packet policy, provider lifecycle, and callback
  quiescence.

## Concrete client backend

A SAMP-Mobile integration implements `AndroidHostBackend` using its existing
network and download facilities:

1. `queueOutgoingRpc` must copy the bytes and enqueue the extension RPC on the
   client's network send queue.
2. `beginAssetDownload` must copy the URL and schedule worker I/O. It receives
   a provider handle and later calls `completeAssetDownload` exactly once.
   It must not complete synchronously before `beginAssetDownload` returns.
3. `cancelAssetDownload` must stop the worker, then deliver one
   `DOWNLOAD_CANCELLED` completion from a worker thread. It must guarantee
   that no other completion for that handle occurs after a successful return.

The client calls `dispatchIncomingRpc` from the audited RakNet pre-handler
seam immediately before the original stock RPC callback. The hook must cover
both `HandleRPCPacket()` callback branches: the zero-bit path and the ordinary
payload path. RPC 227 (`VehicleDownloadCompleted`) is intentionally empty, so
the backend passes `nullptr` and a zero bit count to the provider for that ID;
the dispatcher accepts this only for RPC 227. For forward results, the client
invokes the original stock handler with the returned payload and bit count.
The replacement buffer must remain alive until that stock handler returns.
The provider does not replace the stock RPC 164 handler.

The client calls `runGameThreadCallbacks` only from a positively verified
game thread. Source comments that describe a RakNet "user thread" are not
sufficient proof of Android game-thread identity.

When embedding this directory with `add_subdirectory()`, tests are disabled
by default. Enable `CUSTOM_VEHICLE_ANDROID_HOST_BUILD_TESTS=ON` only for
host-side test builds; Android client builds should leave it off.

Publish the provider after the backend and client context are initialized:

```cpp
custom_vehicle::android::publishAndroidHostProvider(&provider);
```

Before client teardown, unpublish it and drain it:

```cpp
custom_vehicle::android::unpublishAndroidHostProvider(&provider);
provider.shutdown(); // Must return HOST_OK before destroying the provider/backend.
```

The actual client must also stop new dispatch/tick calls, unpublish the
provider, and discard every copied host API table before provider destruction.
Unpublishing prevents new table lookups but does not invalidate a table that a
client already copied. ABI unregister operations are drain barriers; calling
an unregister or shutdown operation from inside one of that provider's
callbacks returns `HOST_BUSY` rather than deadlocking.

## Identity gate

The provider reports identity supplied by the concrete client. It validates
the supported SAMP-Mobile application IDs, a non-empty client version,
`libGTASA.so`, the current process pointer size, and a lowercase SHA-256
game-build fingerprint. This is structural validation only: the AML consumer
must still compare the exact identity/fingerprint against its reviewed
allowlist before enabling native model operations.

## Important boundary

This provider is a reusable reference implementation, not a completed patch to
`kuzia15/SAMP-Mobile`. Its backend still needs to bind real RakNet RPC,
network-send, verified game-thread, and download operations in the client's
own source tree. It adds no guessed addresses, hooks, native layouts, or
RenderWare operations. The audited upstream SAMP-Mobile repository currently
grants this integration read-only access.
