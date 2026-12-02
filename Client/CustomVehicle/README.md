# Custom vehicle client

This directory contains the client-side implementation track for the experimental
custom vehicle extension in open.mp. The server component remains in
`Server/Components/CustomModels`; the client code is intentionally isolated.

## Architecture

The client is split into two layers:

- **Shared core**: platform-neutral C++17 protocol parsing, session state,
  model-ID validation, and asset integrity checks. It must not include GTA,
  SA-MP, Windows, or Android headers.
- **Platform adapters**: client-specific networking, file storage, model loading,
  and vehicle-model registration. Each adapter is built and tested for its own
  client binary, operating system, and CPU ABI.

The shared core is not a game plugin by itself. A client adapter must still
negotiate the extension, receive model manifests, download and verify assets,
register DFF/TXD resources with the game, and make the custom model ID resolve
to the correct vehicle model at runtime.

## Compatibility policy

"All versions" is a target, not a claim about the current implementation.
Unknown client binaries must fail closed: no native hooks or guessed offsets are
installed for an unrecognized executable.

| Client target | Current status | Remaining work |
| --- | --- | --- |
| SA-MP 0.3.7 R1 / R3-1 / R5-1 | Windows x86 network profiles and native pipeline are implemented for GTA SA 1.0 US | In-game spawn, rendering, collision, stream-out and cleanup validation |
| SA-MP 0.3.7 R2 / R4-2 | Network/download path only | Verified native game-state reader and version-specific vehicle dispatch |
| SA-MP 0.3.DL R1 | Network/download adapter and native game-state gate; stock DL artwork RPCs remain untouched | In-game validation of custom vehicle swap/collision; keep native artwork traffic isolated |
| Other SA-MP revisions | Not yet supported | Separate executable/network profile and regression tests |
| open.mp server with a legacy SA-MP client | Server-side extension path exists | A client that negotiates custom RPC 220-227 is still required |
| Distinct open.mp client binary | Not independently verified | Identify its binary/version and add a dedicated adapter profile |
| Android GTA SA multiplayer client | Source audits cover SAMP-Mobile GTA-2.10 (ARM32/ARM64) and GTA-2.11 (ARM64); AML ABI v2 probes an already-loaded host export but remains diagnostics-only | A specific client must export ABI v2, provide RPC/game-thread integration, and pass exact APK/game-library fingerprint allowlisting before an Android native model backend is considered |
| Windows x64 / Linux / macOS | Shared core builds; no native game adapter | Separate runtime backend and verified GTA client for each platform |

The upstream `samp-client-sdk` project describes its ASI host as Windows x86
only. Its published direct client bridge covers SA-MP 0.3.7 R1, 0.3.7 R3-1,
0.3.7 R5-1, and 0.3.DL R1 on GTA: San Andreas 1.0 US. Other recognized builds
are limited to raw network observation unless their direct bridge is separately
verified. This makes it a possible first Windows adapter dependency, not an
all-version or Android solution.

The upstream SDK itself does not provide the custom vehicle model
streaming and native vehicle creation implemented here. This project now has
its own guarded Windows native pipeline in [Windows](Windows/) for the exact
GTA SA 1.0 US executable profile. It validates concrete vehicle vtables,
generation-tagged handles, model-slot leases and live dispatch before mutation.
That source implementation still requires in-game validation; it does not
establish compatibility with other GTA executables, Windows x64, or Android.

The extension deliberately does not reuse native SA-MP/0.3.DL artwork
RPC IDs. Native model/artwork messages stay on 179 and 181-189, while custom
vehicle manifests and downloads use open.mp extension RPCs 220-227. That keeps
actor operations and stock DL artwork traffic out of the custom transfer state
machine, including when both download channels are active at once.

## Shared core

The first implementation is in [Shared](Shared/). It currently provides:

- Decoder and validation for the 39-byte RPC 220 vehicle manifest.
- Decoder and validation for server RPC 164 vehicle stream-in payloads (63 bytes),
  including the 40-byte vehicle record, 14 mod slots, paintjob and body colours.
  The decoder accepts standard IDs 400-611 and extension IDs 30001-32767,
  rejects non-finite transform/health fields, and does not install a game hook.
- Decoder for RPC 225 vehicle download URLs, including transport marker 6,
  `ModelDownloadType` values `DFF=1` and `TXD=2`, checksum, and
  length-prefixed URL.
- Encoder for vehicle checksum requests RPC 223 (DFF) and RPC 224 (TXD).
- Portable CRC32 and exact size/checksum verification for downloaded assets.
- A local DFF/TXD cache keyed by asset type and checksum. Writes use a `.part`
  file, verify the persisted bytes, and then rename to the final cache path.
  Existing entries are revalidated; paths resolving outside the cache root are rejected.
- A session state machine for RPC 221/222 capability negotiation, vehicle
  manifest collection, sequential asset requests, URL matching, file
  verification, RPC 226 finish notifications, and RPC 227 acknowledgements.
- A platform-neutral RPC adapter that sends the capability handshake, consumes
  experimental vehicle manifests, forwards native skin/object manifests, issues
  DFF/TXD checksum requests, and drives the download completion handshake.
- Serialized access to the session state so the RPC callback and the asynchronous
  download worker cannot mutate the asset queue concurrently.
- The server keeps one pending vehicle asset request per opted-in player.
  A retry may request a new URL for the same type/checksum; a different asset
  advances only after RPC 227 acknowledges the matching completion. RPC 226
  carries five bytes: asset type (`u8`) plus CRC32 checksum (`u32`,
  little-endian), allowing the server to reject mismatched or unsolicited
  completions.
- RPC isolation: only extension IDs 220-227 are consumed; native RPC 179 and
  181-189 are forwarded to the original SA-MP/0.3.DL client unchanged.
- Explicit connection teardown and retry handling for queued or interrupted
  asset transfers.
- A C ABI decoder for server RPC 164 that resolves a custom model ID to its
  registered base vehicle and reports whether its DFF/TXD assets are ready.
  This remains the portable platform hand-off contract; the Windows x86 ASI
  connects it to the guarded GTA SA 1.0 US native backend, while Android and
  other platforms still need their own game-specific implementation.
- A versioned C ABI in `include/custom_vehicle/bridge.h` for hosts written in
  C, Rust, or JNI-backed Android code. The C boundary exposes opaque adapter
  handles, RPC/download callbacks, and copied model snapshots without exposing
  C++ STL types. CI also compiles this header as C.
- A portable TXD pool-slot registry that maps each custom server model ID to
  the actual GTA `CTxdPool` slot and separate TXD streaming resource ID
  `20000 + slot`. It includes reserve/retire/release checks, rollback handling,
  and a C ABI for C, Rust, and JNI-backed hosts. An occupied slot is never
  rolled back. The release callback must also confirm the matching TXD streaming
  record has been reset to `CStreamingInfo::Init()` (empty links, flags, archive
  metadata, and `NOT_LOADED`); pool vacancy by itself is insufficient.
- A compile-time GTA SA 1.0 US `CStreamingInfo` archive-entry helper. It uses
  image IDs from `CStreaming::ms_files`, sector offsets/sizes in 2048-byte
  units, and an optional next-in-IMG model ID. It does not register archives or
  connect downloaded cache files to the GTA streaming system.
- A bounded native model-slot registry that maps server IDs `30001-32767` to
  confirmed-vacant entries in GTA SA's original `0-19999` model-info table.
  Its default allocation range is `612-19999`; each slot is checked through
  a caller-supplied vacancy callback. It tracks live-vehicle leases and blocks
  slot reuse until a model is retired, all vehicles release their leases, and
  the native table entry is confirmed empty. C ABI wrappers keep C++ mutex,
  vector, and class internals outside the Rust/ASI ABI.
- A transactional native model lifecycle controller in
  `native_vehicle_model_backend.hpp`. It sequences model-info creation,
  native streaming request/poll, clump attachment, vehicle-use leases, and
  reverse cleanup. Native asset callbacks return `Pending`, `Ready`, or
  `Failed`; a pending request retains its slot and resumes on a later game tick
  without blocking. Failed activation rolls back completed stages; failed
  teardown leaves the slot retired and reserved for an explicit cleanup retry.
  The controller contains no GTA addresses or game pointers. A Windows backend
  must call it only from the verified game thread and supply the actual GTA
  operations through the stable C ABI.
- A fixed-capacity per-vehicle binding table connects each SA-MP vehicle-pool
  ID to its active custom model and native slot. Bind operations are idempotent
  for the same vehicle/model, reject a different model while an old binding is
  active, and return a generation token. Release requires the exact copied
  24-byte binding record, so stale cleanup after vehicle-pool ID reuse cannot
  release a newer vehicle's model lease. The C ABI is tested from C99 and C++.
- The lifecycle C ABI passes a copied 44-byte model manifest to native callbacks
  and publishes named cleanup stages: Reserved, ModelInfoCreated,
  AssetsRequested, AssetsLoaded, and ClumpAttached. Callbacks execute
  synchronously while lifecycle state is locked and must not re-enter the
  controller; the destroy callback must be idempotent and report success only
  after all native pointers, streaming requests, clump resources and references
  have been cleared.
- Android JNI exposes the same RPC 164 decoder to Java hosts; the returned
  status distinguishes native vehicles, ready custom vehicles, and custom models
  whose assets are still pending. Float fields are passed as IEEE-754 bit patterns.
- An Android JNI wrapper in [Android](Android/) that links the shared adapter,
  verifies downloaded bytes, and stores DFF/TXD files in an app-private cache.
  It builds a `.so` for Android ARM64, ARMv7, x86, and x86_64. This is an
  integration bridge for a compatible multiplayer client, not client support
  by itself.

The shared adapter depends on two platform interfaces:
`RpcTransport` sends raw RakNet RPC payloads, and `AssetDownloadSink` copies a
callback-scoped URL and schedules download work off the network callback thread.
The sink must not re-enter the adapter from `beginDownload`, because it is
called while the session lock is held. The Windows x86 ASI supplies the network
hook, download/cache path, and guarded GTA SA 1.0 US native model pipeline.
The Android JNI bridge remains a portable host integration layer; the separate
AML plugin is diagnostics-only until an Android multiplayer client implements
the versioned host ABI and provides a verified native game/model backend.

RPC 220 currently encodes: `poolId:u32`, `modelCount:i32`,
`type:u8`, `virtualWorld:i32`, `baseId:i32`, `newId:i32`,
`dffChecksum:u32`, `txdChecksum:u32`, `dffSize:u32`,
`txdSize:u32`, `timeOn:u8`, and `timeOff:u8`.
The wire payload is 39 bytes. Fixed-width integers are decoded as little-endian
values; negative counts, invalid pool indices, unsupported base IDs, and
out-of-range custom IDs are rejected.

The RPC IDs 220-227 belong to this experimental open.mp extension. They are not a
claim that unmodified stock SA-MP clients understand custom vehicles or these
extension messages. The Windows x86 ASI is the first concrete client adapter;
the Android AML artifact is a diagnostic bootstrap, not an Android renderer.
Neither build result alone proves that a custom vehicle has rendered correctly
inside GTA SA.

Build and run its tests:

```sh
cmake -S Client/CustomVehicle/Shared -B build/custom-vehicle-client -DCMAKE_BUILD_TYPE=Release
cmake --build build/custom-vehicle-client --config Release
ctest --test-dir build/custom-vehicle-client --build-config Release --output-on-failure
```

The dedicated CI workflow compiles/tests the host core on Windows, Linux, and
macOS, and cross-compiles the Android JNI shared library for `arm64-v8a`,
`armeabi-v7a`, `x86`, and `x86_64`. These jobs validate the portable
protocol, adapter, cache, C ABI and JNI build; they do not certify an Android
multiplayer game client or its native model backend.

## Native backend checkpoint

The Windows x86 ASI now contains an integrated source-level native vehicle
pipeline for the exact **GTA SA 1.0 US executable** profile. This replaces the
earlier read-only handoff milestone. The implementation includes:

- A game-thread consumer for pending RPC 164 stream-in and RPC 165 removal work.
  Ordinary vehicles retain their stock path; custom model IDs are checked and
  rewritten through a verified compatible base-model path before stock vehicle
  creation.
- A bounded native model-info registry using dynamic slots 612-19999, with
  generation-aware registration, retirement, lease tracking and vacancy checks.
- Native model-info cloning/registration, in-memory TXD loading, in-memory DFF
  loading, clump attachment, collision/clump lifecycle handling and reverse-order
  cleanup.
- Vehicle bindings that tie SA-MP pool IDs to native GTA handles and model-slot
  leases. Stale generations and unknown handles are rejected.
- Strict dispatch validation for ten concrete GTA SA vehicle vtables. The code
  checks live virtual slots 5 (`SetModelIndex`) and 8 (`DeleteRwObject`), and
  the mutating setter repeats the read-only native preflight immediately before
  changing a vehicle.
- Deferred removal and retry handling. A model slot remains leased until the
  native entity no longer references the custom slot and resource cleanup is
  confirmed.

This is a source/CI implementation status, **not a claim of completed in-game
validation**. The native renderer is limited to GTA SA 1.0 US on Windows x86.
SA-MP 0.3.7 R2 and R4-2 remain network/download-only because their profiles do
not expose the verified native game-state reader used by the backend. SA-MP
0.3.DL artwork RPCs remain untouched; no broad 0.3.DL native artwork support is
claimed. Unknown executable builds and vtables fail closed.

### Required runtime validation and remaining platform work

1. Run the ASI in the exact GTA SA 1.0 US executable with each supported
   Windows client profile. Confirm the live vtable and handle checks against
   actual game objects before treating the profile as runtime-verified.
2. Test multiple vehicle classes, DFFs with and without embedded collision,
   TXD references, model replacement, stream-in/stream-out, destruction,
   server restart, reconnect, interrupted downloads and repeated cleanup.
   Check for stale pool handles, resource leaks, stuck leases and invalid
   RenderWare references.
3. Verify failure/rollback behavior in game, including invalid assets, missing
   collision, partial TXD/DFF load, entity deletion during download and
   disconnect while native resources are live.
4. Add R2/R4-2 and further SA-MP/open.mp client profiles only after their
   executable-specific game-state readers and vtable signatures are verified.
   Keep the 0.3.DL artwork channel isolated from this extension.
5. For Android, integrate the versioned C ABI in
   [Android/AML](Android/AML/) into a concrete multiplayer client. The reviewed
   SAMP-Mobile candidate has hidden C++ symbols and does not yet export this
   host API; it needs a host-side export, RPC dispatch hook and game-thread tick.
   The AML module still has no Android RenderWare/model-info backend.
6. Windows x64, Linux and macOS need their own verified game/runtime backends.
   Cross-compiling the portable shared core for an architecture does not create
   a compatible game plugin.

The native backend must continue to fail closed for unknown game builds,
unknown vehicle vtables, stale handles, unsupported model slots and incomplete
cleanup. Do not reuse the Windows x86 address/layout assumptions on Android or
another GTA executable.

### Feature backlog after basic spawn

The supplied LunarVehiclesMP/LunarVisualsMP release notes are useful as a
reference for later compatibility work. The backlog is intentionally staged:
custom tuning parts and paintjobs; correct damage/repair and original-part
restoration; fast model replacement and old-resource cleanup; robust downloads,
retry, cache pruning and integrity-checked updates; then client-specific Android
texture handling, mod coexistence, crash diagnostics, custom engine sounds,
sirens and motorcycle rider animations. These are not implemented features or
current compatibility claims.

## Milestones

1. **Shared protocol core** — implemented with portable RPC/session, cache,
   integrity and C ABI tests.
2. **Windows x86 network adapter** — implemented for the documented client
   profiles with capability negotiation, RPC isolation and download handling.
3. **GTA native backend source** — implemented for GTA SA 1.0 US Windows x86;
   requires in-game verification of rendering, collision and resource cleanup.
4. **Additional SA-MP revisions and distinct open.mp clients** — incomplete;
   each needs its own verified network and native executable profile.
5. **Android AML bootstrap and host ABI** — ARM32/ARM64 diagnostic plugin and
   C ABI contract compile successfully; the Android multiplayer host export,
   RPC/game-thread bridge and native model backend are not implemented yet.
6. **Windows x64 / Linux / macOS game adapters** — incomplete; shared-core builds
   are not evidence of native game-client compatibility.

A milestone is not complete merely because the shared library compiles. End-to-end
support requires an actual client build, in-game loading tests, spawn/streaming
tests, and lifecycle/cleanup tests.
