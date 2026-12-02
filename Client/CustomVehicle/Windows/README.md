# Windows x86 ASI client adapter

This adapter connects the shared custom-vehicle protocol core to the upstream
`samp-client-sdk` network hook host. The pinned host binary is embedded in the
distributed Windows x86 ASI and extracted/loaded automatically on first start.
It is not a standalone SA-MP client.

## Supported network profiles

The pinned upstream host recognizes these SA-MP builds under GTA: San Andreas
1.0 US. All six expose RakClient packet/RPC hooks; only four expose a verified
direct native game-state reader:

| Client build | Status in this adapter |
| --- | --- |
| SA-MP 0.3.7 R1 | Network/download adapter enabled; native game-state gate available |
| SA-MP 0.3.7 R2 | Network/download adapter enabled through packet/RPC hooks; no native game-state profile |
| SA-MP 0.3.7 R3-1 | Network/download adapter enabled; native game-state gate available |
| SA-MP 0.3.7 R4-2 | Network/download adapter enabled through packet/RPC hooks; no native game-state profile |
| SA-MP 0.3.7 R5-1 | Network/download adapter enabled; native game-state gate available |
| SA-MP 0.3.DL R1 | Network/download adapter enabled; native artwork channel remains untouched |
| Other builds | Not enabled by this adapter |

The adapter checks the detected client version before installing hooks. Unknown
and unsupported versions fail closed. The pinned native GTA service is stricter:
it accepts only the exact 32-bit GTA SA 1.0 US executable with SHA-256
`a559aa772fd136379155efa71f00c47aad34bbfeae6196b0fe1047d0645cbd26`
and image base `0x00400000`. The six network-hook profiles below do not expand
that native executable profile. When the exact GTA profile is available, the ASI
also registers a profile-gated game-thread callback through the pinned
`modkit-sdk` service. The callback processes native TXD/DFF lifecycle work,
validates queued SA-MP vehicle handles, applies one class-specific custom-model
swap when its model is active, and releases vehicle leases only after the old
entity no longer references its custom slot. If the native GTA profile/service
is unavailable, the network/download adapter remains enabled while native
loading and swapping stay disabled. Other GTA executables, 64-bit variants,
Android, and other operating systems do not have a native renderer implementation here. For R2 and R4-2, connection negotiation starts
when incoming RPC 139 (InitGame) is observed and stops on SA-MP RakNet disconnect or
connection-failure packets. Since those profiles expose networking hooks but no
verified native game-state reader, load the plugin before joining a server; if it is
loaded after joining, reconnect before expecting custom vehicle negotiation.

The upstream SDK host is pinned to commit
`c658b939a3d5b5be512b5b27ea869995bc37b44d` and is built from that exact source
revision in CI. The host payload is embedded into `custom_vehicle_windows.asi`;
at runtime it is written to
`%LOCALAPPDATA%\\open.mp\\custom-vehicle\\sdk-host\\samp_client_sdk.asi`
and loaded by Windows. An already-loaded compatible host is reused. The host
module remains loaded until process exit so other ASI plugins can safely share it.

This is a single-file installation/distribution, not a statically linked single
module: the SDK host is still a separate internal Windows module at runtime.
The upstream MIT license is included in `LICENSES/samp-client-sdk-MIT.txt`.

## What it implements

- Starts the custom vehicle capability negotiation (RPC 221).
- Hooks the isolated incoming extension RPCs 220, 222, 225, and 227. It consumes extension messages and
  forwards unrelated messages to the original client.
- Uses the portable shared session state machine for validation and sequencing.
- Sends vehicle DFF/TXD requests (RPC 223/224) and completion notifications
  (RPC 226, asset type plus CRC32 checksum) through the SDK's game-thread RPC
  queue. The server validates the pending asset and acknowledges it with RPC 227.
- Downloads DFF/TXD files on a worker thread over HTTP/HTTPS.
- Validates exact size and CRC32, then writes files to
  `%LOCALAPPDATA%\\open.mp\\custom-vehicle` using deterministic names and a
  temporary file before exposing the cache entry.
- For TXD assets, matches the verified checksum/size to the registered model
  manifest, retains the verified buffer in a bounded queue, and parses one model
  per verified game-thread tick through the native memory loader. The buffer
  remains alive until RenderWare closes its synchronous memory stream.
- Sends the TXD completion RPC (226) only after native loading succeeds for
  every model sharing that TXD checksum. Failed or partial loads are not
  acknowledged; partial dictionaries use the native abort/streaming teardown
  path, and failed cleanup keeps the registry mapping retired.
- Late model manifests that reuse an existing DFF/TXD checksum re-queue the
  shared asset immediately or after an active transfer's acknowledgement.
  The next cache-backed download scans the expanded manifest and loads TXD
  slots for model IDs that were not resident yet.
- Tags queued TXD work with a multiplayer-session generation. Disconnect or
  reinitialization invalidates stale work, aborts any partially completed load,
  and schedules already-loaded TXDs for game-thread teardown. The TXD pool
  mapping remains reserved until both native pool and streaming-record vacancy
  are verified.
- Refuses ASI shutdown while TXD loads or cleanup operations remain pending, or
  while the native TXD registry still owns mappings.
- Exposes the pending TXD load count and the last load result for diagnostics.
- Retries failed transfers with bounded attempts before asking the server for a
  fresh URL.
- Exposes copied vehicle model metadata through plugin exports for the native
  model-loader milestone.
- Registers an optional game-thread callback through the pinned `modkit-sdk`
  service when the exact GTA SA 1.0 US native profile is available. The callback
  validates the host-issued scope, processes native TXD/DFF lifecycle work, and
  performs bounded stream-in/stream-out binding work. Native memory operations
  stay inside the verified Windows x86 game-thread callback.
- Peeks the oldest pending RPC 164 record on the verified game thread, maps its
  SA-MP vehicle ID to a generation-tagged GTA vehicle handle, and confirms that
  the entity still exists and uses the expected stock base model.
  Before mutation, the read-only preflight checks the exact concrete vtable,
  live slot-5 `SetModelIndex`, slot-8 `DeleteRwObject`, model-info ownership,
  attached clump/vehicle structure, and compatible vehicle type.
  Once the model lifecycle is active, the native helper performs the matching
  class-specific swap. It accepts ten audited concrete vehicle vtables only;
  the generic `CVehicle` base and unknown/third-party vtables are rejected.
  The helper preserves installed upgrades, remap index, and vehicle flags,
  attempts rollback to the stock model on failure, and retains the generation
  binding until stream-out cleanup confirms the old entity no longer references
  the custom model slot. It never returns or stores a GTA pointer.
- Exposes `CustomVehicleWindows_PendingVehicleBaseExistsOnGameThread`,
  `CustomVehicleWindows_PendingVehicleIdOnGameThread`,
  `CustomVehicleWindows_PendingVehicleGtaHandleOnGameThread`,
  `CustomVehicleWindows_PendingVehicleModelIdOnGameThread`, and the read-only
  dispatch preflight status/vtable/setter/deleter/type/family getters. The
  preflight itself never mutates an entity; the integrated game-thread consumer
  invokes the separate native setter only after model activation and all live
  handle, vtable, ownership, and vehicle-type checks succeed.
- Unregisters the game-thread callback with `unregister_and_wait` before releasing
  its callback context, queue, or workers. A failed drain keeps those dependencies
  alive for a later shutdown retry.
- Exposes `CustomVehicleWindows_GameThreadCallbackRegistered`,
  `CustomVehicleWindows_GameThreadTickCount`, and
  `CustomVehicleWindows_PendingVehicleCountOnGameThread` for runtime diagnostics.
- Exposes `CustomVehicleWindows_DecodeStreamInVehicle` for native RPC-164
  dispatchers. It returns `-1` for malformed/unknown vehicles, `0` for a
  stock vehicle, `1` for a registered custom model with ready assets, or `2`
  while DFF/TXD assets are pending. The output uses the 76-byte
  `custom_vehicle_stream_in_vehicle_v1` C ABI layout declared in
  `Shared/include/custom_vehicle/bridge.h`.
- Intercepts incoming vehicle stream-in RPC 164 before the stock handler.
  Stock model IDs 400-611 are forwarded unchanged. A valid custom ID is checked
  against the manifest, rewritten to its compatible base vehicle ID, and copied
  into a bounded queue for game-thread processing. Unknown custom IDs and
  custom stream-in records that cannot be queued are blocked instead of being
  passed to the native handler with an out-of-range model index.
- Cancels a queued-but-not-yet-popped stream-in record when matching vehicle
  removal RPC 165 arrives. For already-swapped vehicles, the removal event is
  deferred until the entity no longer uses its leased native model slot; only
  then is the exact generation binding released. Pending records are cleared
  when the multiplayer session ends or the adapter shuts down.
- Exposes `CustomVehicleWindows_PendingVehicleCount`,
  `CustomVehicleWindows_PopPendingVehicle`, and
  `CustomVehicleWindows_CancelPendingVehicle` for external native hosts when
  the integrated game-thread callback is unavailable. The pop/cancel exports
  return `0` while the integrated callback is registered so an external host
  cannot race the internal consumer. The pop export copies one 76-byte
  `custom_vehicle_stream_in_vehicle_v1` record and must be called only from the
  verified GTA game thread. It includes the SA-MP vehicle ID, custom model ID,
  compatible base model ID, transform, health, damage, tuning, paintjob, and
  colours.
- Exposes `CustomVehicleWindows_RewriteStreamInVehicle` for native hosts that
  need the same exact 63-byte RPC 164 validation/rewrite operation directly.
  It changes only the four-byte model ID and leaves output/metadata untouched
  for stock or invalid packets.
- Exposes `CustomVehicleWindows_IsModelReady` to recheck that the registered
  model's DFF and TXD are locally verified and server-acknowledged before native
  loading. The game-thread lifecycle allocates the native model-info clone,
  loads its TXD, parses and attaches its DFF clump, then applies the class-specific
  custom-model swap only after the model is active and the live vehicle preflight
  succeeds. Actual rendering, collision, and rollback behaviour still require
  controlled in-game validation.
- Starts RPC 221 after the server's InitGame RPC (139). R1/R3-1/R5-1/DL R1
  additionally wait for verified game state 14 and can detect an already-active
  connection when loaded late. R2/R4-2 rely on packet/RPC lifecycle events because
  the pinned SDK has no verified native game-state reader for those builds.

## Build

Requirements: Visual Studio 2022 C++ tools, CMake, Git, stable Rust with target
`i686-pc-windows-msvc`, and network access to the pinned GitHub repositories and crates.

From the repository root in PowerShell:

```powershell
# Fetch the exact SDK host source revision used by CI.
git clone https://github.com/Akionka/rak-samp.git build/custom-vehicle-sdk-host
git -C build/custom-vehicle-sdk-host checkout c658b939a3d5b5be512b5b27ea869995bc37b44d

# Build the x86 host payload before building the main ASI.
cargo build --manifest-path build/custom-vehicle-sdk-host/Cargo.toml --target i686-pc-windows-msvc --release --locked

cmake -S Client/CustomVehicle/Shared -B build/custom-vehicle-windows-x86 -A Win32 -DBUILD_TESTING=OFF
cmake --build build/custom-vehicle-windows-x86 --config Release

$env:CUSTOM_VEHICLE_CORE_LIB_DIR = "$PWD/build/custom-vehicle-windows-x86/Release"
$env:CUSTOM_VEHICLE_HOST_DLL_PATH = (Resolve-Path "build/custom-vehicle-sdk-host/target/i686-pc-windows-msvc/release/samp_client_sdk.dll").Path
cargo build --manifest-path Client/CustomVehicle/Windows/Cargo.toml --target i686-pc-windows-msvc --release

Copy-Item Client/CustomVehicle/Windows/target/i686-pc-windows-msvc/release/custom_vehicle_windows.dll custom_vehicle_windows.asi
```

The build script rejects an embedded host that is not a 32-bit x86 PE DLL.

The dedicated GitHub Actions workflow builds the same x86 artifact and uploads
`custom-vehicle-windows-x86-asi.zip`. Download the artifact from the successful
workflow run, extract `custom_vehicle_windows.asi`, and follow the install steps
above. The artifact includes the network/download adapter, guarded native TXD/DFF
lifecycle, vehicle-model registration, and class-specific stream-in model swap
path. These native operations remain limited to the exact GTA SA 1.0 US x86
profile and still require controlled in-game validation.

## Install

1. Install a compatible ASI loader for GTA: San Andreas 1.0 US.
2. Copy only `custom_vehicle_windows.asi` into the GTA directory. The embedded
   SDK host is extracted and loaded automatically; no separate SDK-host ASI is
   required in the GTA directory.
3. Start one of the supported SA-MP builds (0.3.7 R1, R2, R3-1, R4-2, R5-1,
   or 0.3.DL R1) and connect to an open.mp server with experimental custom vehicle
   models enabled. For R2 and R4-2, the plugin must be loaded before connecting.

The plugin exports `CustomVehicleWindows_Shutdown`. A plugin manager must call
it from a worker thread and wait for success before unloading the ASI. It must
not be called from `DllMain`, a network callback, or the game thread.

## Native vehicle backend status

For the pinned GTA SA 1.0 US native entry points, RenderWare/TXD loading sequence, collision ownership rules, class-specific vehicle model dispatch, and remaining runtime-validation gaps, see [NATIVE_BACKEND_AUDIT.md](NATIVE_BACKEND_AUDIT.md).

The Windows adapter now exposes a native-facing C header at
`Windows/include/custom_vehicle_windows.h`. Its RPC-164 decoder returns the
validated vehicle state and distinguishes stock vehicles, custom vehicles with
ready assets, and custom vehicles whose assets are pending. It also exposes the
bounded native TXD load queue size and last TXD load result. The matching
`custom_vehicle_stream_in_vehicle_v1` payload layout is asserted in C99,
C++17, and Rust. A separate 44-byte model-manifest ABI is also asserted.

`Windows/include/gta_sa_vehicle_model_info_layout.hpp` is a compile-only
layout reference for GTA: San Andreas 1.0 US. The Win32 CMake build checks:

- `CVehicleModelInfoLayout`: 0x308 bytes.
- `VehicleStructureLayout`: 0x314 bytes.
- The vehicle type, vehicle-structure pointer, dirt-material, colour, upgrade,
  remap-TXD, and animation-block offsets.

The layout is based on the pinned
[gta-reversed VehicleModelInfo.h](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Models/VehicleModelInfo.h),
[ClumpModelInfo.h](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Models/ClumpModelInfo.h),
and
[VehicleModelInfo.cpp](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Models/VehicleModelInfo.cpp).
It is evidence only: it provides no function addresses and is not used to
dereference live game memory. The native backend must still verify the loaded
GTA executable profile before using any game structure or function.

`prepareVehicleModelInfoClone()` is a pure preparation helper for a copied
`0x308` vehicle interface. It accepts only the pinned GTA SA 1.0 US vehicle
vtable and a TXD pool slot in `0-4999`. It resets the reference count, 2D-effect
count/index, object-info sentinel, RW-object pointer, and visual-structure
pointer. It clears both `bDoWeOwnTheColModel` and the clump-owned-collision
flag while retaining the base collision-model pointer: native code pins the
source model for the full lifetime of the clone and releases that reference
only after clone teardown. This prevents the clone from freeing collision data
that belongs to the base model. The helper preserves compatible vehicle
properties and performs no allocation, native method call, model-table
registration, or game-memory write.

The shared core now also contains `VehicleModelSlotRegistry` and a stable C ABI
for it in `Shared/include/custom_vehicle/bridge.h`. The registry maps a server
model ID to a vacant internal GTA model-info slot, tracks live-vehicle leases,
and delays slot reuse until the model is retired, all vehicles release it, and
the native slot is empty. It does not itself allocate or populate model-info objects, load RenderWare
assets, or hook the game. The Windows x86 game-thread backend supplies the
vacancy callback and performs those native operations under the pinned
executable-profile gate. The
callback executes while the registry lock is held and must not re-enter the
registry. It must inspect the game model table only from a verified safe thread.

### Native vehicle lifecycle C ABI

The shared core exposes an opaque `custom_vehicle_native_vehicle_model_backend`
through `Shared/include/custom_vehicle/bridge.h`. It coordinates model-info
creation, native asset streaming, vehicle clump attachment, vehicle-use leases,
retirement, and retryable teardown without exposing C++ classes or GTA pointers
across the C ABI.

The `request_or_poll_vehicle_assets` callback returns one of three named values:

- `CUSTOM_VEHICLE_NATIVE_ASSET_LOAD_PENDING` (1): a GTA streaming request is
  pending. Return to the game loop; call
  `custom_vehicle_native_vehicle_model_backend_activate` again on a later
  game tick to poll.
- `CUSTOM_VEHICLE_NATIVE_ASSET_LOAD_READY` (2): streaming is complete; the
  controller proceeds to the vehicle-specific clump-attachment callback.
- `CUSTOM_VEHICLE_NATIVE_ASSET_LOAD_FAILED` (0): roll back all completed
  stages. The callback itself must not leave partial resources behind.

The `attach_vehicle_clump` callback is tri-state:
- `CUSTOM_VEHICLE_NATIVE_ATTACH_CALLBACK_READY` (1): the vehicle clump was attached.
- `CUSTOM_VEHICLE_NATIVE_ATTACH_CALLBACK_PENDING` (2): a bounded native resource,
  such as the GTA `CVehicleStructure` pool, is temporarily full. The controller
  retains the model-info and loaded assets at `AssetsLoaded` and retries on a
  later game tick; it does not call `SetClump()` or roll back while full.
- `CUSTOM_VEHICLE_NATIVE_ATTACH_CALLBACK_FAILED` (0): a real attach failure; the
  controller starts rollback.

The backend reports
`CUSTOM_VEHICLE_NATIVE_MODEL_VEHICLE_STRUCTURE_PENDING` (6) for this retryable
native-pool condition.

The controller distinguishes two pending states:
`CUSTOM_VEHICLE_NATIVE_MODEL_ASSETS_PENDING` (3) means the server manifest's
DFF/TXD files have not yet passed local integrity checks and server
acknowledgement. `CUSTOM_VEHICLE_NATIVE_MODEL_NATIVE_ASSETS_PENDING` (5)
means those files are ready but GTA's own streaming is still in progress.
Only `CUSTOM_VEHICLE_NATIVE_MODEL_ACTIVATED` (1) or
`CUSTOM_VEHICLE_NATIVE_MODEL_ALREADY_ACTIVE` (2) indicates that the custom
model may be assigned to a vehicle. A pending model remains registered but is
not active and must not be used for spawn/replacement.

Callbacks execute synchronously while lifecycle state is locked. They must not
re-enter the backend. Asset polling must not block the game thread.

For actual SA-MP vehicles, prefer the generation-tagged binding API over the
anonymous `retain_for_vehicle` / `release_vehicle_use` pair. Call
`custom_vehicle_native_vehicle_model_backend_bind_vehicle` once the spawned
vehicle is confirmed to use the custom model. The binding records the SA-MP
vehicle-pool ID, custom model ID, native model-info slot, and a monotonically
increasing generation token. Repeating the same bind is idempotent; trying to
bind a different custom model to an already-bound pool ID is rejected.
`find_vehicle_binding` can recover the current binding, and
`release_vehicle_binding` accepts the exact copied token only. A delayed
removal carrying an older generation therefore cannot release a newer
vehicle's lease after SA-MP reuses the same pool ID.

The game-thread consumer must first ensure the old native vehicle entity and
its RenderWare resources are actually removed, then release its binding. An RPC
165 event only cancels a record that is still pending in the network queue; it
does not by itself prove that an already-popped or active vehicle has finished
native teardown. Retirement stops new model binds; if vehicles remain, the API
returns `CUSTOM_VEHICLE_NATIVE_MODEL_IN_USE` (-9) until their exact bindings
(and any separately held anonymous leases) have been released.

The controller now also exposes generation-safe, per-vehicle bindings. A
binding records the SA-MP vehicle-pool ID, custom model ID, native slot, and
generation token; duplicate binds for the same vehicle/model are idempotent,
and a different model cannot take over a still-bound vehicle ID. Releasing a
binding requires the exact copied token. This prevents stale removal work from
releasing a lease belonging to a later vehicle that reused the same SA-MP pool
ID. The Windows Rust consumer now coordinates these APIs with verified vehicle
existence and deferred native entity teardown. RPC 165 only schedules cleanup;
the binding is released after the old entity no longer references its native
model slot.

The C ABI destroy functions refuse to discard live ownership state:
`custom_vehicle_native_vehicle_model_backend_destroy` returns 0 while any
model lifecycle entry remains, including entries awaiting cleanup. It returns
1 and destroys the controller only after every entry has been fully released.
The slot-registry destroy function follows the same rule for reserved slots.
Callers must stop concurrent API use before attempting destruction; a refused
destroy leaves the handle valid for cleanup retries.

The destroy callback receives the last fully completed resource stage:
`RESERVED=0`, `MODEL_INFO_CREATED=1`, `ASSETS_REQUESTED=2`,
`ASSETS_LOADED=3`, or `CLUMP_ATTACHED=4`. It must be idempotent and clear
all resources through that stage, including pending streaming requests,
model-info table entries, RenderWare clumps, `CVehicleStructure` allocations,
TXD/animation references, and related native pointers. It may report success
only after the native model-info slot is empty. Failed cleanup keeps the slot
retired and reserved for an explicit retry; the slot must never be reused early.

These lifecycle contracts are now used by the Windows stream-in consumer. The
RPC 164 hook rewrites custom IDs to compatible stock base IDs and queues copied
records. The verified game-thread callback waits until the model-info clone and
DFF clump are active, resolves the SA-MP vehicle ID to a live GTA handle, and
uses the native helper to verify the expected base model and custom ownership.
It then creates a generation-safe binding and dispatches the correct
class-specific `SetModelIndex` implementation. The helper snapshots upgrades
and remap state before deleting the old RW object, restores them after the
custom model is created, and attempts a full base-model rollback if restoration
fails. Unknown vehicle vtables and mismatched entities fail closed.

RPC 165 cancels a pending stream-in and queues removal for an already-bound
vehicle. The game-thread consumer releases the exact binding token only after
the old entity is absent or no longer references the leased custom slot.
Disconnect schedules all tracked bindings for the same deferred cleanup instead
of dropping their ownership records. This is the first integrated
stream-in/model-swap path for the pinned GTA SA 1.0 US x86 profile; it has not
yet been validated in a running GTA process.

### Native DFF memory-loader primitives

The Windows x86 native accessor exposes
`custom_vehicle_windows_native_load_vehicle_dff_from_memory` and
`custom_vehicle_windows_native_unload_vehicle_dff`. The load function accepts
an immutable caller-owned buffer with an outer RenderWare clump chunk
(`0x10`), a published native model-info clone, and a custom TXD whose temporary
loader reference is still held. It checks the 50-entry `CVehicleStructure`
pool before entering GTA's parser.

The loader selects the custom TXD as the current RenderWare dictionary, scopes
the collision plugin's current-model pointer and common vehicle texture-find
callback, calls `RpClumpStreamRead`, then restores parser globals. It keeps the
custom TXD current through `CVehicleModelInfo::SetClump`; after the new clump
and visual structure are confirmed, it releases the temporary loader reference
because `SetClump` has acquired its own model TXD reference.

The clone initially shares the base vehicle collision pointer. During DFF
parsing that pointer is temporarily detached, so an embedded collision chunk
can install a private `CColModel` without touching the base vehicle. The
private collision receives explicit clone ownership for
`CVehicleModelInfo::DeleteRwObject`; DFFs without collision restore the pinned
base pointer. Parse/attach rollback deletes only a verified private collision.
The unload function uses `DeleteRwObject`, verifies the clump and
`CVehicleStructure` are gone, and restores the shared base collision pointer.

The Rust adapter now wires the DFF loader into
`VehicleModelLifecycleController`: the download worker retains a verified,
immutable DFF buffer in a bounded queue tagged with the originating connection
generation; the game-thread callback waits for native TXD readiness, parses and
attaches the clump, and only then marks the model lifecycle stage attached.
Disconnect invalidates stale generations and retires models on the game thread.
The stream-in path now swaps the spawned vehicle through the recognised
class-specific setter and preserves installed upgrades/remap state. Actual
in-game validation with collision-bearing and collision-free DFFs, repeated
stream-in/out, and vehicle-pool reuse remains required.

### Reference lifecycle from MTA (design evidence only)

The pinned MTA source for GTA SA 1.0 US provides a useful comparison:

- `CModelInfoSA::MakeVehicleAutomobile` allocates a vehicle model-info record
  with `new CVehicleModelInfoSAInterface`, copies the `0x308` vehicle interface
  from a compatible base vehicle, resets the reference count and RW/visual
  pointers, sets native sentinel fields, and copies the base model's streaming
  archive metadata to the new ID. It writes the pointer into the model-info table
  directly rather than calling `CModelInfo::AddVehicleModel`. This is important:
  the stock `CStore<CVehicleModelInfo>` has a fixed 212-record capacity, while
  MTA's dynamic interface uses separately owned heap storage. The strategy avoids
  appending dynamic records to that unchecked fixed store, but it still requires
  exact interface size/layout, a free model-info table slot, initialized
  streaming-info metadata, and explicit ownership/deallocation. It is evidence
  for a possible allocator design, not permission to copy raw bytes or addresses
  into an unverified executable.

For the pinned GTA SA 1.0 US reverse-engineered layout, the related table facts
are also explicit: `CModelInfo::ms_modelInfoPtrs` begins at `0xA9B0C8` and has
20,000 pointer entries; `CStreaming::ms_aInfoForModel` begins at `0x8E4CC0`
and contains 26,316 records; `CStreamingInfo` is `0x14` bytes; and
`CVehicleModelInfo` is `0x308` bytes with its vehicle visual-structure pointer
at offset `0x5C`. In the 0x20-byte base interface, the reference count is
at `+0x08`, the 2D-effect/unknown word is at `+0x0E`, the dynamic/object-info
index is at `+0x10`, flags are at `+0x12`, the collision-model pointer is at
`+0x14`, draw distance is at `+0x18`, and the RenderWare object pointer is at
`+0x1C`. These facts are for the exact supported GTA SA 1.0 US executable
profile only; they are not universal SA-MP, 0.3.DL, open.mp-client, Android, or
other-architecture offsets.

The dynamic model's `CStreamingInfo` record must not be copied wholesale from
its base model. Reset the target record to its empty state first (all three
linked-list indices to -1, zero request flags, and `LOADSTATE_NOT_LOADED`), then
copy only the archive image ID, archive offset and archive size. The new
`makeIndependentStreamingInfo()` constexpr helper encodes exactly that policy
and the Win32 compile-check has static assertions for both copied and reset
fields. The archive metadata points the DFF/TXD reader at the same IMG file data;
linked-list links, request flags and load state belong to the target model ID and
must remain independent. This follows the pinned MTA
`CopyStreamingInfoFromModel` implementation and GTA
`CStreamingInfo::Init` semantics.

A streaming record alone does not register a downloaded file. The
`image_id` field indexes `CStreaming::ms_files`, not the TXD pool. MTA's
`CStreamingSA::AddArchive()` registers an IMG file and returns the archive ID;
its `CClientIMG` path parses the IMG directory entry and passes the archive's
sector offset and sector size into `CStreamingSA::SetStreamingInfo()`. Both
offset and size are measured in 2048-byte sectors, not bytes.
`next_index_on_cd` is the next model ID in that archive chain, or `-1` for a
standalone entry. The referenced MTA wrapper accepts `size` as
`unsigned short`, so a backend using that wrapper must reject entries larger
than 65,535 sectors rather than truncate them; the GTA x86
`CStreamingInfo::cd_size` field itself is 32-bit.

The new `makeStreamingInfoForArchive()` constexpr helper creates a clean
`CStreamingInfo` for a registered archive entry. It resets request flags,
linked-list indices, and load state while accepting an archive ID, offset/size
in blocks, and an optional next-in-archive model ID. The Win32 compile-check
tests both standalone and chained entries. This helper does not open/register
an archive, add a file to its directory, call `SetStreamingInfo()`, or request
streaming. For the MTA wrapper, prepare the replacement while affected vehicle
entities are streamed out, update the record, then use the verified streaming
reinitialization/restream path; changing an active DFF's archive can otherwise
leave its RW object outside the streamer's tracking. A downloaded DFF/TXD in
the app cache is not automatically a GTA streaming resource; the native backend
must register a valid archive/file source or use a separately verified direct
RenderWare loading path.

### TXD pool and resource IDs are separate from DFF model IDs

GTA SA has 20,000 DFF resource IDs (`0-19999`) and a separate 5,000-entry TXD
pool. A TXD pool slot is an index (`0-4999`); its TXD streaming resource ID is
`20000 + slot` (`20000-24999`). `CVehicleModelInfo::m_nTxdIndex` stores the
pool slot, not the TXD resource ID or the server custom model ID.

The portable `TxdResourceSlotRegistry` maps each custom server model ID to the
actual TXD pool slot returned by the native allocator and the derived TXD
streaming resource ID. It requires a rollback callback for a newly allocated
slot it rejects, and will not free a mapping until the native pool confirms
that the slot is vacant. It is also exposed through a C ABI for C, Rust, and
JNI-backed hosts. A slot already owned by another mapping is never rolled back
by the registry.

On GTA SA 1.0 US, `CTxdStore::AddTxdSlot()` obtains a `TxdDef` via
`CPool::New()` and immediately writes to the result without checking for null.
The native allocator must preflight `CTxdPool::GetNoOfFreeSpaces()` before
calling it. If the pool is full, it must return an allocation-pending/failure
result without calling `AddTxdSlot()`.

For a freshly cloned vehicle model-info, set `m_nTxdIndex` to the allocated
CTxdPool slot before the clump is attached. `CClumpModelInfo::SetClump()`
itself acquires a TXD reference through `CBaseModelInfo::AddTexDictionaryRef()`;
its paired `DeleteRwObject()` destroys the clump and releases that reference.
Do not manually add a duplicate reference for the same clump. If changing TXD on
a model that already has model references or an active RW object, do not simply
overwrite the field: MTA's `SetTextureDictionaryID()` transfers existing TXD
references from the old slot to the new one, including the active RW-object ref.

The teardown order is strict: stop new bindings, stream vehicles out, remove
their RW objects/vehicle structures, and release model/entity references first.
When the final TXD reference is removed, `CTxdStore::RemoveRef()` asks GTA
streaming to remove resource ID `20000 + slot`; the streaming path destroys
the RW dictionary and releases any parent-dictionary reference. Wait until the
matching `CStreamingInfo` has been reset to the empty `CStreamingInfo::Init()`
state (all links `-1`, flags/image/offset/size zero, and `NOT_LOADED`) and the
`CTxdPool` entry is absent. Only then may the backend release the TXD mapping.
Its vacancy callback must check both the pool entry and the reset streaming
record; an empty pool slot alone is not enough to prevent a pending request or
stale archive metadata from observing a recycled TXD slot.

The compile-only header now asserts the exact 0x14-byte streaming record, the
0x20-byte `CBaseModelInfo` prefix, and the model-info/streaming table constants.
These values remain evidence for the exact GTA SA 1.0 US profile only and are
not used for runtime memory access until executable identity and native
operations are separately validated.

### Read-only TXD slot preflight

The Windows x86 adapter now exposes a deferred diagnostic probe for a candidate
TXD pool slot. Call `CustomVehicleWindows_RequestTxdPoolSlotProbe(slot)` from
a non-game thread with a slot in `0-4999`. The export only queues one request;
it rejects the request if the exact-profile game-thread callback is unavailable
or another probe is already pending. The native read-only helper runs from the
next verified game-thread callback and never calls `AddTxdSlot`, `AllocateAt`,
`LoadTxd`, or writes to GTA memory.

Read the result using `CustomVehicleWindows_TxdPoolSlotProbeResult()`:

- `1`: the CPool slot's `bEmpty` bit is set and the corresponding
  `CStreamingInfo` entry at resource ID `20000 + slot` is fully initialized
  (`next/prev/next-in-IMG=-1`, flags/image/offset/size zero, state
  `NOT_LOADED`).
- `0`: the slot is occupied or the streaming entry is not fully reset.
- `-1`: no result is available yet or the adapter is inactive.
- `-2`: native profile, pool header, backing arrays, or streaming table range
  failed validation.

Only one probe request can be pending at a time. This API remains a diagnostic
for the exact GTA SA 1.0 US x86 profile, not an allocator or loader. A result of
1 is only an observation; it does not reserve the slot. The native allocator
performs its own preflight and rechecks the pool/streaming state immediately
before mutation.
- `CClientDFF::GetLoadedClump` requests the model and then passes the vehicle
  model-info ID into `CRenderWareSA::ReadDFF`, enabling embedded vehicle
  collision loading. Before `RpClumpStreamRead`, `ReadDFF` clears any prior
  collision model, sets RenderWare's embedded-collision context to the active
  model-info pointer, and enables GTA's common vehicle texture-dictionary
  handling; it resets that context immediately after the stream read. This
  makes DFF parsing dependent on a correctly initialized model-info entry.
- `CClientTXD::Import` does not simply overwrite the base model's TXD pointer.
  MTA reads a temporary TXD, extracts its textures, detaches those textures
  from the temporary dictionary, and applies them to the model's texture
  dictionary while tracking original textures and references shared by other
  replacements. Teardown restores the original named textures and removes
  copied texture resources. MTA also has a separate TXD-pool-slot allocation
  path for client-created models. Our backend must choose and own an equivalent
  strategy; changing a base vehicle's shared TXD without reference tracking
  could affect unrelated vehicles.
- `CClientDFF::ReplaceVehicleModel` first requests the target model, applies
  the clump through the vehicle model-info wrapper, resets default wheel sizes,
  notifies the vehicle manager, and restreams vehicles using that model.
  Restreaming streams matching entities out and later recreates them, rather
  than assuming an arbitrary live entity can safely change its model pointer.
- `CRenderWareSA::ReplaceModel` releases the previous vehicle visual structure
  before calling the vehicle `SetClump` routine again. It also balances TXD
  and animation-block references after replacing the clump.
- `CModelInfoSA::DeallocateModel` first calls its model removal path, then
  resets detached car-part references that retain the source model ID, deletes
  the typed vehicle interface, clears the model-info pointer-table entry, and
  resets the streaming-info record. The removal path balances the model-info
  reference and only asks GTA streaming to remove the model when no references
  remain. The backend must also clear its own model metadata, model bindings,
  pending requests, TXD/animation references and `CVehicleStructure` resources
  before an internal slot can be reused.

Pinned references:
[model-info allocation and deallocation](https://github.com/multitheftauto/mtasa-blue/blob/002d0274c63740c512ae06daab67e0b6e770745a/Client/game_sa/CModelInfoSA.cpp),
[base-model TXD reference counting](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Models/BaseModelInfo.cpp),
[clump TXD and animation references](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Models/ClumpModelInfo.cpp),
[vehicle clump and structure lifetime](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Models/VehicleModelInfo.cpp),
[TXD streaming unload](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/TxdStore.cpp),
[streaming record initialization](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/StreamingInfo.cpp),
[streaming record state](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Streaming.cpp),
[model-info and streaming tables](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Models/ModelInfo.h),
[vehicle model-info layout](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Models/VehicleModelInfo.h),
[streaming-info record layout](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/StreamingInfo.h),
[vehicle interface layouts](https://github.com/multitheftauto/mtasa-blue/blob/002d0274c63740c512ae06daab67e0b6e770745a/Client/game_sa/CModelInfoSA.h),
[DFF loading and vehicle restream](https://github.com/multitheftauto/mtasa-blue/blob/002d0274c63740c512ae06daab67e0b6e770745a/Client/mods/deathmatch/logic/CClientDFF.cpp),
[TXD texture ownership](https://github.com/multitheftauto/mtasa-blue/blob/002d0274c63740c512ae06daab67e0b6e770745a/Client/mods/deathmatch/logic/CClientTXD.cpp),
[TXD replacement reference tracking](https://github.com/multitheftauto/mtasa-blue/blob/002d0274c63740c512ae06daab67e0b6e770745a/Client/game_sa/CRenderWareSA.TextureReplacing.cpp),
and
[vehicle clump replacement/pool cleanup](https://github.com/multitheftauto/mtasa-blue/blob/002d0274c63740c512ae06daab67e0b6e770745a/Client/game_sa/CRenderWareSA.cpp),
[IMG archive registration and linking](https://github.com/multitheftauto/mtasa-blue/blob/002d0274c63740c512ae06daab67e0b6e770745a/Client/mods/deathmatch/logic/CClientIMG.cpp),
[streaming archive registration](https://github.com/multitheftauto/mtasa-blue/blob/002d0274c63740c512ae06daab67e0b6e770745a/Client/game_sa/CStreamingSA.cpp),
[TXD pool allocation and release](https://github.com/multitheftauto/mtasa-blue/blob/002d0274c63740c512ae06daab67e0b6e770745a/Client/game_sa/CTxdPoolSA.cpp).
These are implementation patterns for the pinned GTA SA 1.0 US source revision,
not verified addresses for every SA-MP client revision. They are not copied
into the adapter as native calls.

### Vehicle entity model changes (GTA reversed evidence)

The pinned GTA-reversed source clarifies why changing only an entity model index
is insufficient:

- `CEntity::SetModelIndex` calls `SetModelIndexNoCreate` and then
  `CreateRwObject`. The entity's current RenderWare object, model references,
  streaming link, and effects therefore participate in the transition.
- `CVehicle::SetModelIndex` performs vehicle-specific setup after the base
  entity setter: custom plate texture, extras, passenger capacity, RC flags,
  and some vehicle weapon state.
- Derived classes add their own frame-node setup:
  `CAutomobile::SetModelIndex` fills car nodes,
  `CBike::SetModelIndex` fills bike nodes, and
  `CBoat::SetModelIndex` fills boat nodes. These are not interchangeable.
- `CVehicle::DeleteRwObject` clears the remap TXD and removes upgrades before
  delegating to `CEntity::DeleteRwObject`. That base teardown destroys the
  current RpAtomic/RpClump, releases the model-info reference, removes the
  streaming-entity link, and destroys entity effects.

Accordingly, the integrated helper identifies the actual GTA vehicle subclass
and uses its verified class-specific `SetModelIndex` entry. It never writes
`m_nModelIndex` directly or calls generic `CEntity::SetModelIndex` on a vehicle.
The read-only preflight pins the following concrete GTA SA 1.0 US profiles;
generic `CVehicle` and unknown/third-party vtables are rejected:

| Vehicle class/profile | Vtable | `SetModelIndex` |
| --- | ---: | ---: |
| `CAutomobile` | `0x871120` | `0x6A6590` |
| `CMonsterTruck` | `0x8717D8` | `0x6A6590` |
| `CQuadBike` | `0x871AE8` | `0x6A6590` |
| `CHeli` | `0x871680` | `0x6A6590` |
| `CPlane` | `0x871948` | `0x6A6590` |
| `CTrailer` | `0x871C28` | `0x6A6590` |
| `CBike` / `CBmx` | `0x871360` / `0x871528` | `0x6B8970` |
| `CBoat` | `0x8721A0` | `0x6F1140` |
| `CTrain` | `0x872370` | `0x6F5530` |

Immediately before mutation, live vtable slots 5 and 8 must still point to
the expected class-specific setter and `CVehicle::DeleteRwObject` entries.
Removing the old RW object also removes upgrades and remap state; the helper
snapshots and restores the installed upgrade model IDs, remap index, and
vehicle flag word. If the custom clump cannot accept an installed upgrade,
it attempts to rebuild the original base vehicle and restore those states.
Runtime testing is still required for damage, paintjob, colours, and
vehicle-specific fields.

Pinned reference sources:
[GTA reversed CVehicle](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Entity/Vehicle/Vehicle.cpp),
[CAutomobile](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Entity/Vehicle/Automobile.cpp),
[CBike](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Entity/Vehicle/Bike.cpp),
[CBoat](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Entity/Vehicle/Boat.cpp),
and
[CEntity](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/Entity/Entity.cpp).
This is GTA SA 1.0 US design evidence. It does not prove equivalent entry
points or layouts for every SA-MP revision, 0.3.DL, a distinct open.mp client,
or Android.

### Confirmed blockers for real vehicle spawning

The reverse-engineered SA-MP client source
[netrpc.cpp](https://github.com/1therealcloud/samp/blob/5dc7813555e0dd69e526511c56f20eee3f58eca6/source/net/netrpc.cpp)
shows that stock RPC 164 rejects model IDs outside 400-611. The same client
source's
[game.cpp](https://github.com/1therealcloud/samp/blob/5dc7813555e0dd69e526511c56f20eee3f58eca6/source/game/game.cpp)
indexes its keep-loaded vehicle table using `model - 400` without a range
check. A custom model ID cannot safely be passed through the stock vehicle
creation wrapper.

GTA's `CVehicleModelInfo::SetClump` performs vehicle-specific initialization:
it allocates a `CVehicleStructure`, calls the base clump loader, applies
vehicle atomic callbacks and frame IDs, selects render pipelines, preprocesses
the hierarchy, and performs vehicle material/plate setup. It is not equivalent
to assigning a generic RenderWare clump pointer. The paired
`DeleteRwObject` path must release that structure and the base clump resources.

The initial `CVehicleStructure` pool is allocated with a capacity of 50 in
`CVehicleModelInfo::SetupCommonData`. Every loaded vehicle clump uses a pool
entry until its RW object is deleted. The backend therefore coordinates stream-in/stream-out and resource release
through generation-safe vehicle leases and deferred RPC 165 cleanup; it does
not permit model retirement while an entity still references the custom slot.
The capacity is recorded in the layout header as an initial GTA pool setting,
not a universal limit for every possible future backend.

The pinned SA-MP 0.3.DL custom-model extension sample
[custommodels.cpp](https://github.com/1therealcloud/samp/blob/5dc7813555e0dd69e526511c56f20eee3f58eca6/source/game/custommodels.cpp)
contains Ped and Object model-info registration paths, but no equivalent
vehicle registration function. This project implements a separate guarded
vehicle-model registration path for the exact GTA SA 1.0 US x86 executable;
the sample does not establish support for other clients or architectures.

The remaining implementation work is controlled runtime validation of the
native loader, model swap, collision-bearing and collision-free DFFs, upgrade
and remap restoration, vehicle removal/reuse, and repeated manifest replacement.
Animation-block ownership, detached car-part references, and server-side
vehicle state parity also need dedicated audits. The current native path remains
strictly limited to the exact GTA SA 1.0 US Windows x86 executable; Android/AML,
other architectures, other GTA executable revisions, and other SA-MP clients
still need separate verified backends.

The custom vehicle extension uses a separate RPC block (220-227). Native
SA-MP/0.3.DL artwork messages (179 and 181-189) are forwarded unchanged to the
original client, so native DL skin/object downloads can run alongside custom
vehicle asset transfers without sharing request/URL/ACK state.


### Queued native TXD slot registry

The Windows x86 adapter exposes a bounded TXD slot registry backed by the portable
`TxdResourceSlotRegistry`. It maps custom model IDs to CTxdPool indices and TXD
streaming resource IDs (`20000 + slot`). The registry owns the mapping; native
allocation and release are performed only inside the next verified game-thread
callback.

Queue a request from a non-game thread:

- `CustomVehicleWindows_RequestTxdSlotAllocation(custom_model_id)` queues
  allocation for a custom model ID in `30001-32767`.
- `CustomVehicleWindows_RequestTxdSlotRelease(custom_model_id)` queues
  retirement/release for a model previously reserved by this registry.
- Only one TXD operation may be queued or processing at a time. The exports
  return `1` when queued, `0` when unavailable/busy, or `-1` for an invalid
  custom model ID.

Read the completed operation with
`CustomVehicleWindows_TxdSlotOperationResult(...)`. It returns `1` when it
writes the operation kind, custom model ID, status, TXD pool slot, and streaming
resource ID; `0` means there is no completed result; `-1` means an output
pointer is null. Operation kinds are `ALLOCATE=1` and `RELEASE=2`.
For allocation, status `1` means newly reserved and `2` means already
reserved. For release, status `1` means released, `0` means not found,
`-1` means slot mismatch, `-2` means not retiring, `-3` means native
resources/streaming state are still occupied, and `-100` means the native
profile or memory layout could not be safely verified. Other negative
allocation statuses are the portable registry's validation/allocation errors.

`CustomVehicleWindows_TxdSlotRegistrySize()` reports the number of reserved
mappings. Shutdown returns failure while an operation is queued/processing or
any TXD mapping remains reserved. Release the mappings and retry shutdown; this
prevents unloading the ASI while it still owns native TXD slots.

This standalone manual allocation export creates only an empty native TXD
pool entry. It does not itself parse a TXD, create a DFF/clump, register model
info, or swap a vehicle; those operations are handled by the separate automatic
asset/lifecycle queue described above. Releasing a never-loaded empty entry
uses the narrow rollback path. A loaded entry can be retired only after the
audited `CStreaming::RemoveModel`/dictionary/parent-reference teardown removes
the pool entry and resets its matching streaming record. This API remains limited to the exact GTA SA
1.0 US x86 executable profile; it does not enable native allocation on Android,
AML, other architectures, or other GTA executable revisions.


### Internal TXD memory-loader primitive

The Windows x86 native backend now has an internal loader primitive that parses
a caller-owned TXD buffer through the pinned GTA SA 1.0 US RenderWare memory
stream and `CTxdStore::LoadTxd`. It validates the TXD pool ownership record,
name hash, buffer range, and outer chunk envelope before calling native code.

After a dictionary is created, it marks the paired TXD streaming record as
loaded and holds one explicit loader reference. This is required because the
native `CTxdStore::LoadTxd` routine does not set the streaming state itself;
the final `CTxdStore::RemoveRef` must reach `CStreaming::RemoveModel` so
GTA can destroy the dictionary and balance parent references.

The Windows Rust adapter now connects this TXD loader to a bounded verified
download queue. The worker retains immutable TXD bytes; the registered game-
thread callback allocates the native slot, calls this loader, and records the
model as TXD-ready only after native loading succeeds. The model lifecycle
callback releases the temporary loader reference only after a clump has taken
its own TXD reference. On teardown, the last clump reference triggers GTA's
streaming removal path; a separate finalizer then removes the empty `TxdDef`
pool entry after verifying null dictionary, zero references, no parent, and
initialized streaming metadata.

The loader reference may be released only after model/clump references exist.
An abort is allowed only while the loader owns the sole reference and uses
GTA's streaming teardown path rather than directly destroying the dictionary.
