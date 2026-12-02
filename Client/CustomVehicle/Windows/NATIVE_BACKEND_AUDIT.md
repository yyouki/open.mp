# GTA SA 1.0 US native backend audit

**Status:** research checkpoint; no native game memory is read or written by this document.  
**Target profile:** 32-bit GTA: San Andreas 1.0 US, image base `0x00400000`, SHA-256
`a559aa772fd136379155efa71f00c47aad34bbfeae6196b0fe1047d0645cbd26`.  
**Evidence revisions:** `gta-reversed/gta-reversed` commit
`85bce0be4bd3229eb5ef445d3a7ac2e611a994f4`; `multitheftauto/mtasa-blue`
commit `05c79aa03a324070f595f03fb584fbcd0ed86534`.

This file records native entry points and lifetime rules found while preparing
the Windows x86 backend. These addresses are **not portable** to other GTA
executables, SA-MP revisions, architectures, or Android. A runtime implementation
must repeat the executable-profile gate before every native subsystem is enabled.
Unknown profiles must fail closed.

## Current integration boundary

The Windows x86 ASI now contains an integrated source-level native pipeline
for the exact GTA SA 1.0 US executable profile above. The network adapter
supports the six legacy client builds listed in
[`README.md`](README.md), but that compatibility is limited to the documented
packet/RPC hook profiles; SA-MP 0.3.DL artwork traffic remains untouched.

On the verified native game-thread callback, the adapter now:
- processes pending TXD and DFF lifecycle work using verified in-memory buffers;
- allocates and retires native model-info / TXD resources through generation-
  aware registries and guarded pool operations;
- attaches DFF clumps and performs ordered native cleanup;
- consumes queued RPC 164 stream-in and RPC 165 removal work;
- validates generation-tagged GTA vehicle handles and concrete vtables before
  invoking the class-specific model setter; and
- retains model-slot leases until native entity/resource cleanup is confirmed.

The mutating setter repeats its full live preflight immediately before changing
the vehicle. Unknown or third-party vtables, stale handles, unsupported game
executables, and failed lifecycle states are rejected. The R2 and R4-2 client
profiles remain network/download-only because they do not expose the verified
native game-state reader required by the current callback.

This describes the code path and compile/CI coverage, not a completed in-game
validation. Collision behavior, rendering across representative vehicle
classes, DFFs with and without embedded collision, stream-in/stream-out under
load, and repeated connect/disconnect cycles still require testing in GTA SA
1.0 US with supported SA-MP clients. No native renderer is implemented here
for other GTA executables, Windows x64, Android/AML, or other operating systems.

The pinned `modkit-sdk` service supplies a callback-scoped game-thread token,
`SampPoolService::vehicle_handle`, and `GtaSaService::entity_exists`. The
vehicle handle is a GTA pool reference, not a pointer. The pinned SDK's pool
adapter computes it through GTA's `CPools::GetVehicleRef` entry
(`0x54FFC0`) after resolving the SA-MP pool entry. The matching GTA accessor
`CPools::GetVehicle(handle)` is at `0x54FFF0`; the audited implementation
returns `ms_pVehiclePool->GetAtRef(handle)`.

This means a separate host-service extension is not inherently required for
the Windows x86 profile: a profile-gated wrapper can resolve the handle to a
`CVehicle*` inside the callback-scoped game-thread window. It must still check
`entity_exists` first, call `CPools::GetVehicle` only on that game thread,
and validate the returned pointer, entity type, model ID, and vtable before
using it. Never cast the integer handle directly to a pointer, and never use a
handle after a pool-remap or entity-existence check has failed.

The pinned `CEntity` layout places `m_nModelIndex` at offset `0x22`; MTA's
matching interface also records entity type at offset `0x36` (vehicle type
value 2). The vtable contains the virtual `SetModelIndex` override. Vehicles
such as `CAutomobile` override this method to perform additional setup, so
the backend must dispatch through the live object's verified vtable slot,
not call the base `CEntity::SetModelIndex` address unconditionally.

## Verified model-info facts

For the pinned executable:

| Item | Value | Evidence |
| --- | ---: | --- |
| Model-info pointer table | `0x00A9B0C8`, 20,000 entries | `CModelInfo::ms_modelInfoPtrs` |
| Streaming-info table | `0x008E4CC0`, 26,316 entries | `CStreaming::ms_aInfoForModel` |
| `CStreamingInfo` size | `0x14` | pinned layout |
| `CVehicleModelInfo` size | `0x308` | pinned layout |
| Vehicle visual-structure pointer | model-info offset `0x5C` | `CVehicleModelInfo` layout |
| `CVehicleStructure` size | `0x314` | pinned layout |
| Initial `CVehicleStructure` pool capacity | 50 | `SetupCommonData` |
| `CVehicleStructure::m_pInfoPool` pointer storage | `0x00B4E680` | `VehicleModelInfo.h` |
| `CTxdPool` pointer storage used by MTA | `0x00C8800C` | `CTxdPoolSA.cpp` |
| `CTxdPool` capacity | 5,000 | project layout / MTA pool adapter |
| GTA vehicle-pool pointer storage | `0x00B74494` | `CPools::ms_pVehiclePool` |
| Initial GTA vehicle-pool capacity | 110 | `CPools::Initialise` |
| `CPools::GetVehicle(handle)` | `0x0054FFF0` | `Pools.cpp` |
| `CPools::GetVehicleRef(vehicle)` | `0x0054FFC0` | `Pools.cpp` |

The `CVehiclePool` derives directly from `CPool<CVehicle, CHeli>`, so the
pool header uses the pinned x86 `CPool` layout: storage pointer at `0x00`,
one-byte slot-state array pointer at `0x04`, capacity at `0x08`, last-free
index at `0x0C`, ownership byte at `0x10`, and no-memory policy byte at
`0x11`; the header is `0x14` bytes. The native read-only vehicle probe checks
this header and the full slot-state array before calling `CPools::GetVehicle`.
The stock capacity is 110; the probe accepts bounded larger pools to allow
well-behaved pool expansion while rejecting implausible capacities.

The project already encodes the model-info and streaming-info layouts in
`Windows/include/gta_sa_vehicle_model_info_layout.hpp`. The table addresses
must still be checked against the live module range before dereferencing them.

### Model-info allocation

The MTA reference implementation uses a heap-owned
`CVehicleModelInfoSAInterface`, copies the complete `0x308` interface from a
compatible stock vehicle, then resets ownership-sensitive fields before
publishing the pointer in the model-info table. It does not append to the
fixed-size `CStore<CVehicleModelInfo>`.

For this project, the preparation helper already resets the reference count,
RW object, vehicle visual-structure pointer, 2D-effect state, and required
sentinels. It also clears `bDoWeOwnTheColModel` while retaining the source
collision-model pointer. This is intentional: the collision pointer is shared,
so the clone must not independently free it.

A native allocator must perform the following as one transaction:

1. Confirm the executable profile, slot range, source model ID (400-611), source
   model-info pointer, source vtable, and target table entry.
2. Retain the base model using `CBaseModelInfo::AddRef` before publishing the
   shallow clone. On this profile, the audited function entry is `0x4C4BA0`.
   `AddRef` increments both the model reference and its TXD reference.
3. Allocate the full typed `CVehicleModelInfo` interface, copy the compatible
   source interface, run the pure clone-preparation helper, and assign the
   custom TXD pool index.
4. Publish the pointer only after all pre-publication checks have succeeded.
   Roll back the heap allocation and base reference if publication fails.
5. Retain explicit ownership metadata outside the GTA structure: source model
   ID, source reference held, custom TXD slot, clone pointer, loaded clump, and
   the completed lifecycle stage.

The source-model reference is released with `CBaseModelInfo::RemoveRef`
(`0x4C4BB0`) only after the clone has been fully detached and destroyed.
Do not infer ownership from the pointer value or the clone's current flags.

## TXD loading and ownership

The audited GTA functions are:

| Operation | Entry point |
| --- | ---: |
| `CTxdStore::AddTxdSlot` | `0x731C80` |
| `CTxdStore::RemoveTxdSlot` | `0x731CD0` |
| `CTxdStore::AddRef` | `0x731A00` |
| `CTxdStore::RemoveRef` | `0x731A30` |
| `CTxdStore::LoadTxd(index, RwStream*)` | `0x731DD0` |
| `CTxdStore::RemoveTxd` | `0x731E90` |
| `CTxdStore::SetCurrentTxd` | `0x7319C0` |

`CTxdStore::LoadTxd(index, stream)` validates the TXD chunk, reads the
RenderWare dictionary, assigns it to the allocated pool entry, and establishes
the TXD parent relationship. It is suitable for the project's verified TXD byte
buffer; it is not the same thing as writing an entry into the model-info table.

The pinned `TxdDef` record is exactly `0x0C` bytes: RenderWare dictionary
pointer at `0x00`, signed 16-bit reference count at `0x04`, signed 16-bit
parent slot at `0x06`, and 32-bit name hash at `0x08`. The GTA `CPool<TxdDef>`
header uses the same x86 `0x14)-byte CPool layout recorded above.

`LoadTxd` calls `SetupTxdParent` after a successful read. When a parent exists,
that call links the dictionaries and increments the parent's reference count.
During removal, `CTxdStore::RemoveTxd` destroys the dictionary, removes that
parent reference, and nulls the dictionary pointer. `CTxdStore::RemoveRef`
decrements the count and requests streaming removal when it reaches zero or
below. Native cleanup must track both the custom slot's own reference count
and any parent reference acquired by the loaded TXD; never release the pool
slot while either remains active or streaming has not reached the verified
empty state.

### Direct-memory TXD loading must synchronize CStreamingInfo

The pinned `CStreaming::RemoveModel` implementation returns immediately when
the resource's `CStreamingInfo` load state is `LOADSTATE_NOT_LOADED`. It calls
`CTxdStore::RemoveTxd` for TXD resources only when the entry is marked
`LOADSTATE_LOADED` (or is in the relevant finishing path).

`CTxdStore::LoadTxd(index, stream)` reads the RenderWare dictionary but does
not set the streaming record's load state. A direct-memory loader that leaves
the record at `NOT_LOADED` can therefore leak the dictionary: when the final
`CTxdStore::RemoveRef` reaches zero, it requests `CStreaming::RemoveModel`,
but that function returns before calling `CTxdStore::RemoveTxd`. The
dictionary and its parent reference can remain alive.

The native loader must treat this TXD as an explicitly loaded in-memory resource:

1. Initialize the resource's `CStreamingInfo` with `CStreamingInfo::Init()`
   semantics: list links `-1`, flags 0, image ID/offset/size 0, state
   `NOT_LOADED`.
2. Parse the TXD from the validated memory stream. Do not publish the model
   while parsing or partial cleanup is still in progress.
3. After successful dictionary creation, mark the matching TXD resource entry
   `LOADSTATE_LOADED` with `m_CDSize=0`. This is not an IMG/archive entry.
4. Hold an explicit loader reference while the model-info clone and attached
   clump acquire their own TXD references.
5. Release the loader reference only after model-info/clump references have
   been established. When the final reference is later removed,
   `CStreaming::RemoveModel` sees `LOADED`, calls `CTxdStore::RemoveTxd`,
   releases the TXD parent reference, and returns the resource to
   `NOT_LOADED`.
6. Only after the dictionary is null, parent references are balanced, and the
   streaming entry is reinitialized may the TXD pool slot be freed.

Do not call `CTxdStore::RemoveTxd` manually and then later trigger the same
streaming removal path while a parent reference is still recorded; that can
double-release the parent. One idempotent teardown path must own dictionary
destruction and reference release.

The `custom_vehicle_native_txd_slot_registry` contract requires the allocator
to preflight `CTxdPool::GetNoOfFreeSpaces()` before calling
`CTxdStore::AddTxdSlot`. This matters because the GTA pool's allocation path
must not be treated as an ordinary fallible heap allocation. The allocated
`CTxdPool` slot and the project's streaming resource ID
`20000 + txd_pool_slot` are different namespaces.

TXD lifecycle requirements:

- Allocate one real `CTxdPool` slot on the verified game thread.
- Load the TXD from a validated in-memory RenderWare stream.
- Set the custom model-info's TXD index to that pool slot.
- Balance the model-info and clump TXD references.
- On retirement, remove the loaded dictionary and references before releasing
  the pool slot.
- Confirm both pool vacancy and an empty corresponding `CStreamingInfo`
  record before returning the slot to the registry.

Do not free a TXD slot merely because a dictionary pointer is null. The
streaming record and pending requests must also be reset.

## TXD pool interface layout and safe slot allocation

The pinned MTA GTA SA 1.0 US wrapper exposes the TXD pool pointer at
`0x00C8800C`. The interface used by MTA is a 20-byte x86 structure:

| Offset | Field | Type |
| ---: | --- | --- |
| `0x00` | `m_pObjects` | pointer to TXD pool object storage |
| `0x04` | `m_byteMap` | pointer to one-byte slot-state entries |
| `0x08` | `m_nSize` | signed 32-bit slot capacity |
| `0x0C` | `m_nFirstFree` | signed 32-bit allocation cursor |
| `0x10` | `m_bOwnsAllocations` | byte |
| `0x11` | `field_11` | byte |

The slot-state byte is a bitfield: generation/ID occupies the lower seven
bits and `bEmpty` occupies the high bit. A TXD object is 12 bytes:

| Offset | Field | Type |
| ---: | --- | --- |
| `0x00` | `rwTexDictonary` | pointer |
| `0x04` | `usUsagesCount` | unsigned 16-bit |
| `0x06` | `usParentIndex` | unsigned 16-bit |
| `0x08` | `hash` | unsigned 32-bit |

This layout is design evidence from the pinned MTA revision, not an invitation
to blindly cast native pool memory. A Windows accessor must verify the exact
GTA profile, readable/writable ranges for the pool object and every selected
slot, positive bounded `m_nSize`, non-null object/state arrays, and the
computed slot offset/stride before reading or writing.

### Critical allocation rule

The MTA `CPoolSAInterface::AllocateAt(index)` implementation does **not**
validate the index, does not check `bEmpty`, and does not confirm the pool arrays
are initialized before it writes. It computes the object pointer from
`m_pObjects + index * stride`, zero-assigns the object, marks the slot occupied,
and adjusts the generation byte. Calling it with an untrusted, out-of-range,
or already occupied index can corrupt memory or overwrite a live dictionary.

The native `CTxdStore::AddTxdSlot` entry (`0x731C80`) uses the GTA
`CPool::New()` path. The pinned `CPool::New()` first finds a free slot using
`m_LastFreeSlot` and the slot-state bitmap, then marks it occupied, increments
its 7-bit generation reference, fills the storage, and returns the new
`TxdDef`. The pinned `AddTxdSlot` implementation then returns
`CTxdPool::GetIndex(txd)`, which is the allocated slot index, not the name hash.
The Windows x86 backend now includes a guarded allocation primitive
that reproduces the exact `FindFreeSlot()` scan order, validates the cursor and
full pool arrays, and confirms the paired `CStreamingInfo` entry is initialized
before calling `AddTxdSlot` on the same verified game-thread callback. It
compares the returned index with the predicted candidate and publishes no slot
when the values differ. On a mismatch it deliberately does not free an entry
whose ownership cannot be proven.

The native `CTxdStore::RemoveTxdSlot` entry (`0x731CD0`) is **not** the full
TXD teardown path. It destroys `m_pRwDictionary` if non-null and deletes the
pool entry, but it does not release `m_wParentIndex` or reset the associated
`CStreamingInfo`. The correct active-TXD teardown is to release all model,
clump, and loader references; let the final `CTxdStore::RemoveRef` invoke
`CStreaming::RemoveModel` while the TXD resource is marked `LOADED`; verify
that `CTxdStore::RemoveTxd` has nulled the dictionary and balanced the parent
reference; verify the streaming record has returned to its initialized
`NOT_LOADED` state; and only then call `RemoveTxdSlot` to free the CPool entry.
Never call `RemoveTxdSlot` first on a loaded TXD and assume it will perform
parent-reference or streaming cleanup.

The MTA wrapper first invokes this helper only after its caller has selected a
free slot. Our native allocator must go further and perform all checks itself:

1. Run only on the verified game thread and only after the strict native
   executable gate has passed.
2. Validate the pool pointer and the full 20-byte pool-header range.
3. Read and bound `m_nSize` (expected TXD pool capacity is 5,000); validate
   `m_pObjects` and `m_byteMap` across their complete required ranges.
4. Select the desired slot from the registry, then require
   `0 <= slot < m_nSize` and the corresponding `bEmpty` bit to be set.
5. Validate the full 12-byte object range using the correct object stride
   before creating a slot. Do not trust a computed pointer until the range check
   succeeds.
6. Only then allocate the requested exact slot and initialize every field:
   null RenderWare dictionary, zero usages, parent `-1`, and deterministic
   uppercase name hash.
7. On teardown, call the corresponding TXD removal semantics, release the pool
   slot only after streaming has cleared the dictionary and references, and
   verify both `bEmpty` and the reset TXD streaming record before registry reuse.

The pool has a `GetFreeSlot()` helper, but it is only safe after its pool object
and map pointers have been validated. It selects a currently empty slot; it does
not itself allocate it. The actual `AllocateAt` remains unsafe to call before
the independent index/occupancy/range checks above.

### Current native allocation and download pipeline

`custom_vehicle_windows_native_allocate_txd_slot(custom_model_id, &slot)`
is connected to the Windows Rust adapter through the portable
`TxdResourceSlotRegistry`. The registry owns the custom-model-to-TXD-slot and
streaming-resource mapping; the native allocator still accepts only custom IDs
30001-32767 and uses the exact GTA SA 1.0 US x86 fingerprint and PE32 range
checks described above.

The Rust adapter exposes allocate/release requests and consumes them only from
the registered game-thread callback. For normal asset loading, the download
worker verifies HTTP size and CRC, retains TXD bytes in a bounded queue tagged
with the originating connection generation, and lets the game-thread consumer
allocate the slot and invoke
`custom_vehicle_windows_native_load_txd_from_memory`. The adapter marks the
TXD ready and completes its download RPC only after native loading succeeds.
A stale worker result from an earlier connection generation is rejected.

The in-memory TXD loader validates the complete pool entry and matching
streaming record, opens the audited 12-byte RenderWare memory stream, calls
`CTxdStore::LoadTxd`, closes the stream, marks its `CStreamingInfo` loaded,
and acquires one explicit loader reference. The Rust model lifecycle releases
that temporary reference only after `CVehicleModelInfo::SetClump` has taken
the clump-owned TXD reference.

Teardown distinguishes two cases. Before a clump owns the TXD, the backend may
abort the sole loader reference through `CTxdStore::RemoveRef`. After clump
teardown, the last model reference invokes `CStreaming::RemoveModel`; the
new `custom_vehicle_windows_native_finalize_released_txd_slot` then verifies
a null dictionary, exactly zero references, no parent, and an initialized
streaming record before removing the remaining `TxdDef` entry. The portable
registry releases its mapping only after the native vacancy probe succeeds.

This connects TXD allocation, memory loading, reference transfer, and teardown
to the model-resource lifecycle. The Windows Rust adapter now binds an active
custom model to the SA-MP vehicle-pool ID using an exact generation token,
applies the custom native model slot from the verified game-thread callback,
and defers binding release after RPC 165 until the old GTA entity no longer
references that slot.

### Guarded live vehicle model swap

The Windows native helper accepts only the pinned GTA SA 1.0 US x86 profile,
an entity resolved through `CPools::GetVehicle`, the expected stock base model,
and a custom model-info clone still owned by this backend with its DFF clump
attached. The SDK vehicle handle is a generation-tagged GTA `CPool` reference,
not a raw slot index: the helper extracts the slot index from the high bits and
requires the low-byte generation/state to exactly match the current pool entry
before calling `CPools::GetVehicle`. The Rust binding record retains that exact
old handle so a reused SA-MP vehicle ID cannot make cleanup inspect a new entity
in place of the one that originally acquired the lease. It reads the object's vtable pointer and rejects any value outside
the exact GTA vehicle vtable whitelist. The dispatch table maps:

| GTA vehicle class/vtable family | `SetModelIndex` entry |
| --- | ---: |
| `CAutomobile`, `CPlane`, `CHeli`, `CMonsterTruck`, `CQuadBike`, `CTrailer` | `0x006A6590` |
| `CBike`, `CBmx` | `0x006B8970` |
| `CBoat` | `0x006F1140` |
| `CTrain` | `0x006F5530` |

These addresses and vtable families are taken from the pinned
[gta-reversed vehicle sources](https://github.com/gta-reversed/gta-reversed/tree/master/source/game_sa/Entity/Vehicle).
The constexpr dispatch table is compile-time tested for every supported family.
The generic `CVehicle` base vtable is deliberately excluded; only the ten
concrete audited vehicle vtables are eligible. Immediately before mutation,
the native helper reads the live slot-5 `SetModelIndex` and slot-8
`DeleteRwObject` entries and compares both function addresses with the pinned
profile. A vtable with patched/replaced entries is rejected instead of trusting
its vtable address alone. The helper also requires writable memory protection
for the vehicle flags and upgrade array before attempting to preserve them.
Unknown, generic, or third-party vtables fail closed.

Before replacing the current RenderWare instance, the helper snapshots
the `CVehicle` flag word (offset `0x42C`), `m_anUpgrades` (15 signed
16-bit model IDs at object offset `0x43A`), and the active remap index via
`CVehicle::GetRemapIndex` (`0x6D0B70`). `CVehicle::DeleteRwObject` (`0x6D6410`) clears remap state and
removes upgrades, so after the class-specific `SetModelIndex` the helper
reapplies upgrades through `CVehicle::AddVehicleUpgrade` (`0x6E3290`) and
restores the remap through `CVehicle::SetRemap` (`0x6D0C00`). If an upgrade
cannot be restored on the custom clump, it rebuilds the stock base model and
attempts to restore the same appearance before reporting failure. An unverified
rollback returns a distinct error and keeps the binding lease so model cleanup
cannot free a slot still possibly referenced by the entity.

The Rust stream-in consumer binds only after the native model lifecycle reports
the model active. RPC 165 cancels queued stream-ins and records a deferred
removal; the exact binding is released only when the current entity is absent
or its model index no longer equals the bound custom slot. This handles normal
SA-MP vehicle-ID reuse where the replacement entity has been rewritten to the
stock base model.

This implementation has compile-time dispatch tests but has **not** been
validated in a running GTA process. In particular, repeated model swaps,
collision-bearing DFFs, damage-state clump creation, vehicle upgrade components,
remap texture dictionaries, and pool reuse require controlled runtime tests.
Native support remains limited to GTA SA 1.0 US x86; the six network-hook
profiles do not expand this native executable profile.

MTA's source also confirms the field initialization pattern in
[`CTxdPoolSA.cpp`](https://github.com/multitheftauto/mtasa-blue/blob/05c79aa03a324070f595f03fb584fbcd0ed86534/Client/game_sa/CTxdPoolSA.cpp)
and the interface layout in
[`CPoolSAInterface.h`](https://github.com/multitheftauto/mtasa-blue/blob/05c79aa03a324070f595f03fb584fbcd0ed86534/Client/game_sa/CPoolSAInterface.h)
and
[`CTextureDictonarySA.h`](https://github.com/multitheftauto/mtasa-blue/blob/05c79aa03a324070f595f03fb584fbcd0ed86534/Client/game_sa/CTextureDictonarySA.h).
The pool's address and layout must not be assumed for another executable,
platform, or architecture.

## DFF parsing, collision, and clump attachment

The pinned MTA implementation demonstrates reading a DFF from a memory buffer:

1. Set the model's current TXD before parsing, because the DFF reader resolves
   material textures while it creates the clump.
2. Open an RW memory stream and require the DFF chunk ID `0x10`.
3. Read the clump with `RpClumpStreamRead` and close the stream on every path.
4. For vehicles with embedded collision data, establish the GTA collision
   plugin's current-model context and the common-vehicle-TXD state before
   parsing; restore both contexts on success and failure.

The reverse-engineered GTA SA 1.0 US `CFileLoader::LoadClumpFile(stream, modelIndex)`
path at `0x5372D0` confirms the complete vehicle-specific sequence:

1. Resolve the already-published `CClumpModelInfo` from the native model slot
   and determine whether it is `MODEL_INFO_VEHICLE`.
2. For vehicles, call `CCollisionPlugin::SetModelInfo(modelInfo)`
   (`0x41B350`) and `CVehicleModelInfo::UseCommonVehicleTexDicationary()`
   before parsing. The latter saves the active RenderWare texture-find callback
   and installs the common-vehicle callback, including vehicle/remap texture
   lookup behavior.
3. Call `RpClumpStreamRead` (`0x74B420`) while both contexts are active.
   The clump collision plugin stream callback (`0x41B1D0`) obtains its target
   through `CCollisionPlugin::ms_currentModel` and can install a newly read
   `CColModel` on that object.
4. Restore the collision context with `SetModelInfo(nullptr)` and restore the
   previous texture-find callback with `StopUsingCommonVehicleTexDicationary()`
   immediately after the read, including when the read returns null.
5. Only after a non-null clump is returned, call the vehicle model-info's
   virtual `SetClump` path. On a vehicle this reaches
   `CVehicleModelInfo::SetClump` (`0x4C95C0`), which creates the visual
   structure and applies vehicle-specific callbacks, hierarchy IDs and
   render pipelines.

This is not optional scaffolding: parsing a vehicle DFF without the collision
plugin context can direct embedded collision data to a null or stale
`ms_currentModel`; omitting the common-vehicle texture callback changes how
vehicle materials/remap textures resolve. A future memory-buffer DFF reader
must scope both contexts with exception-/early-return-safe restoration and
must not publish/attach the clump until the entire stream read succeeds.

The server's protocol model IDs (`30001-32767`) are not native
`CModelInfo` table indices. The pinned `CModelInfo::ms_modelInfoPtrs` table
contains exactly 20,000 pointers at `0x00A9B0C8`, so direct indexing with a
protocol ID would be out of bounds. The shared
`VehicleModelSlotRegistry` deliberately maps those protocol IDs to a
separate native model-info slot in `612-19999`, checking native vacancy before
reservation. This model-info slot is also distinct from the TXD pool slot and
the TXD streaming resource ID; the three namespaces must never be conflated.

Source references for this confirmed load path:
- [CFileLoader.cpp, LoadClumpFile](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/FileLoader.cpp)
- [CollisionPlugin.cpp](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Plugins/CollisionPlugin/CollisionPlugin.cpp)
- [VehicleModelInfo.cpp](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Models/VehicleModelInfo.cpp)
- [ClumpModelInfo.cpp](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Models/ClumpModelInfo.cpp)
- [ModelInfo.h](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Models/ModelInfo.h)

The corresponding TXD chunk is `0x16`. The MTA reference
[`CRenderWareSA.cpp`](https://github.com/multitheftauto/mtasa-blue/blob/05c79aa03a324070f595f03fb584fbcd0ed86534/Client/game_sa/CRenderWareSA.cpp)
shows the buffer-backed TXD and DFF stream path. This project retains verified
asset bytes in bounded, connection-generation-tagged Rust queues. The caller
keeps each immutable buffer alive until the synchronous RW stream is closed;
shared DFF/TXD buffers are released only after their dependent model operations
finish or their failure/teardown paths complete.

### Pinned RenderWare memory-stream entry points

The pinned MTA GTA SA 1.0 US implementation records these RenderWare function
entries and signatures:

| Operation | Address | x86 signature |
| --- | ---: | --- |
| `RwStreamOpen` | `0x007ECEF0` | `RwStream* __cdecl(RwStreamType, RwStreamMode, const void*)` |
| `RwStreamClose` | `0x007ECE20` | `int __cdecl(RwStream*, void*)` |
| `RwStreamFindChunk` | `0x007ED2D0` | `int __cdecl(RwStream*, uint32, uint32*, uint32*)` |
| `RpClumpStreamRead` | `0x0074B420` | `RpClump* __cdecl(RwStream*)` |
| `RpClumpDestroy` | `0x0074A310` | `int __cdecl(RpClump*)` |
| `RwTexDictionaryGtaStreamRead` | `0x00730FC0` | `RwTexDictionary* __cdecl(RwStream*)` |
| `RwTexDictionaryDestroy` | `0x007F36A0` | `int __cdecl(RwTexDictionary*)` |
| `RpPrtStdGlobalDataSetStreamEmbedded` | `0x0041B350` | `void __cdecl(void*)` |

The pinned RenderWare stream enums are `rwSTREAMMEMORY=3` and
`rwSTREAMREAD=1`. The third argument to `RwStreamOpen` for this stream type
points to an `RwStreamMemory` structure, not an 8-byte `RwBuffer` pair:

| Offset | Field | Type |
| ---: | --- | --- |
| `0x00` | `position` | `RwUInt32` |
| `0x04` | `nSize` | `RwUInt32` |
| `0x08` | `memBlock` | `RwUInt8*` |

The structure is 12 bytes in the pinned x86 build. Set `position=0`,
`nSize=asset_size`, and `memBlock=asset_bytes`. The byte buffer remains
owned by the caller and must stay valid and immutable until the synchronous
RenderWare read has finished and `RwStreamClose` has returned. Reject empty
buffers and sizes above `UINT32_MAX` before narrowing the length into
`nSize`. The compile-time check in
`Windows/tests/native_txd_stream_layout_check.cpp` pins the field offsets,
size, enum values, and the outer TXD chunk envelope.

The RenderWare chunk header is 12 bytes: chunk ID, payload size, and library
version, each a little-endian 32-bit value. The TXD chunk ID is `0x16` and the
DFF clump chunk ID is `0x10`. The helpers verify the expected outer ID and that
the declared payload size exactly matches the remaining bytes; they do not
replace GTA's nested dictionary/clump parsers or validate nested geometry,
materials, plugin data, or collision records.

### Vehicle DFF memory-loader sequence

The Windows x86 native accessor now contains
`custom_vehicle_windows_native_load_vehicle_dff_from_memory` and
`custom_vehicle_windows_native_unload_vehicle_dff`. The DFF loader requires
an owned/published model-info clone, the corresponding backend-owned TXD with
its temporary loader reference still held, a readable immutable DFF buffer,
and at least one free `CVehicleStructure` slot.

The loader reproduces the vehicle-specific `CStreaming::ConvertBufferToObject`
and `CFileLoader::LoadClumpFile` context ordering:

1. Call `CTxdStore::PushCurrentTxd` (`0x7316A0`) to save the current
   RenderWare dictionary, then `CTxdStore::SetCurrentTxd(customTxdSlot)`
   (`0x7319C0`). The DFF's materials must resolve against the custom TXD.
2. Detach only the clone's shared collision pointer. Do not destroy the base
   model's collision resource.
3. Set `CCollisionPlugin::ms_currentModel` through the pinned
   `CCollisionPlugin::SetModelInfo(clone)` entry (`0x41B350`), then call
   `CVehicleModelInfo::UseCommonVehicleTexDicationary` (`0x4C75A0`) so
   vehicle/remap textures can also resolve from the common vehicle dictionary.
4. Open the caller-owned buffer with the 12-byte `RwStreamMemory` layout and
   call `RpClumpStreamRead` (`0x74B420`). The buffer remains immutable and
   alive until the synchronous reader returns and `RwStreamClose` completes.
5. Immediately restore collision context with `SetModelInfo(nullptr)` and
   restore the previous texture-find callback with
   `StopUsingCommonVehicleTexDicationary` (`0x4C75C0`). Keep the custom TXD
   selected while calling the vehicle-specific `SetClump` path.
6. Require the 50-entry vehicle-structure pool preflight to show free capacity,
   then call `CVehicleModelInfo::SetClump` (`0x4C95C0`). This creates the
   `CVehicleStructure`, attaches the clump, and takes the model-owned TXD
   reference.
7. Only after the clump and structure pointers are verified does the loader
   release the temporary TXD loader reference. Finally call
   `CTxdStore::PopCurrentTxd` (`0x7316B0`) to restore the caller's dictionary.
   The current-TXD scope deliberately lasts through `SetClump`, matching the
   original streaming call order.

On unload, `CVehicleModelInfo::DeleteRwObject` (`0x4C9890`) releases the
visual structure, clump and clump-owned TXD reference. The final TXD reference
then enters `CTxdStore::RemoveRef` and GTA's `CStreaming::RemoveModel` path;
the Rust destroy callback invokes
`custom_vehicle_windows_native_finalize_released_txd_slot` only after the
dictionary is null, the TXD refcount is exactly zero, and the streaming record
is reset. That removes the remaining `TxdDef` pool entry before the portable
TXD mapping can be released.

The Windows Rust adapter now connects these native primitives to
`VehicleModelLifecycleController`. The download worker verifies the DFF,
retains its bytes in a bounded, generation-tagged `Arc` queue, and only then
acknowledges the download RPC. The game-thread callback waits for both the
native TXD and DFF buffer, creates the model-info clone, parses/attaches the
clump, and marks the model active only after `SetClump` succeeds. Disconnect
invalidates the generation, drains queued buffers, and retires each known model
on later verified game-thread ticks. Shutdown is refused while lifecycle,
DFF-buffer, TXD, or cleanup ownership remains.

The Windows stream-in consumer now connects the active model lifecycle to live
vehicle replacement. It resolves the SA-MP vehicle ID to a generation-tagged
GTA vehicle reference, verifies that the entity still uses the expected stock
base model, runs the read-only dispatch preflight, and then invokes the separate
class-specific native setter. The helper preserves installed upgrades, remap
state, and vehicle flags, attempts rollback to the stock model on failure, and
keeps the exact vehicle-model binding until stream-out cleanup confirms that
the entity no longer references the custom native slot.

This is an integrated model-resource and vehicle-swap path for the pinned GTA
SA 1.0 US Windows x86 profile. The renderer, collision, and rollback behaviour
remain unverified inside a running GTA process; protocol download completion
must not be treated as proof of native clump attachment.



For a TXD, prefer the native `CTxdStore::LoadTxd(index, stream)` entry
(`0x731DD0`) rather than calling `RwTexDictionaryGtaStreamRead` directly.
It validates the TXD chunk, creates the dictionary, and applies the TXD parent
relationship. The memory stream must still be closed after success or failure.

For a DFF, set the model's custom TXD as current before opening/parsing the
clump. Require chunk ID `0x10`, call `RpClumpStreamRead`, and close the
stream on every path. The corresponding TXD chunk is `0x16`. The enum values, `RwStreamMemory`
field order, and `RwStreamOpen`/close signatures are pinned to
[Plugin-SDK's GTA SA RenderWare headers](https://github.com/DK22Pac/plugin-sdk/blob/15f15b60bbf74c106e1b496ff92c98764abf4605/plugin_sa/game_sa/rw/rwplcore.h)
and
[RenderWare function wrappers](https://github.com/DK22Pac/plugin-sdk/blob/15f15b60bbf74c106e1b496ff92c98764abf4605/plugin_sa/game_sa/RenderWare.cpp).
The audited `CTxdStore::LoadTxd` implementation is pinned to
[GTA-reversed's TxdStore.cpp](https://github.com/gta-reversed/gta-reversed/blob/85bce0be4bd3229eb5ef445d3a7ac2e611a994f4/source/game_sa/TxdStore.cpp).
These are profile-specific native entry points; they must be called only on
the verified GTA SA 1.0 US game thread with the RenderWare runtime initialized.

### Embedded collision context and ownership

The collision plugin's stream reader targets
`CCollisionPlugin::ms_currentModel` and installs a newly allocated
`CColModel` through `CBaseModelInfo::SetColModel(newModel, true)`. The
vehicle DFF path therefore establishes `CCollisionPlugin::SetModelInfo(clone)`
(`0x41B350`) before parsing and resets it to null immediately after the
stream read.

The shallow clone initially shares its base model's collision pointer. The
native DFF loader does **not** call `DeleteCollisionModel` on that shared
pointer. Instead it temporarily clears the clone's pointer and collision
ownership flags before the stream read:

- If the DFF has no embedded collision chunk, the clone restores the pinned
  base collision pointer and its original collision-related flags.
- If the plugin installs a new collision model, the loader verifies the full
  `CColModel` header and `bIsLod` state, then marks the private collision as
  owned by the clone through `CClumpModelInfo::bOwnsCollisionModel`.
  The plugin also sets `bDontWriteZBuffer`; the attach path preserves that
  parser-owned flag for private collision models. `CVehicleModelInfo::DeleteRwObject`
  can then release the private collision through the normal clump cleanup path.
- If parsing or attachment fails, the loader calls the pinned
  `CBaseModelInfo::DeleteCollisionModel` only for a verified private
  collision pointer, then restores the shared base pointer. It never asks GTA
  to delete the source model's shared collision.
- During unload, `CVehicleModelInfo::DeleteRwObject` destroys the clump and
  vehicle structure and releases a private collision. The backend verifies
  the clone has no clump/structure and restores the pinned shared collision
  pointer before freeing the clone.

The original base model remains pinned through `CBaseModelInfo::AddRef` until
the clone is fully destroyed. The source model's collision pointer and native
model-info slot are checked again during teardown. This is an implemented,
compile-gated ownership path, not yet proof of in-game collision correctness;
it still needs runtime validation with DFFs that contain collision chunks and
DFFs that do not.

### Vehicle visual-structure pool

The pinned GTA code defines `CVehicleModelInfo::SetClump` at `0x4C95C0`.
Its implementation allocates a new `CVehicleStructure`, invokes
`CClumpModelInfo::SetClump`, then applies vehicle render callbacks, frame IDs,
and render pipelines. `CVehicleStructure::operator new` delegates to
`m_pInfoPool->New()`; its delete operator returns the entry to that pool.

The pool pointer is stored at `0xB4E680` and is initialized with capacity 50.
The attachment callback must read the pool pointer, confirm it is valid for the
active profile, and check free capacity before calling `SetClump`. If the pool
is full, it must return the lifecycle controller's retryable
`CUSTOM_VEHICLE_NATIVE_ATTACH_CALLBACK_PENDING` result. It must not call
`SetClump` speculatively and hope that allocation succeeds.

This capacity is independent of the 20,000-entry model-info pointer table.
The first implementation should keep the number of simultaneously attached
custom vehicle model-info clumps bounded; pool expansion is not required and
must not be attempted without a separate allocator audit.

### Clump teardown

The pinned `CVehicleModelInfo::DeleteRwObject` entry is `0x4C9890`. It deletes
the model's `CVehicleStructure`, clears the visual-structure pointer, and calls
the clump-model cleanup. That base cleanup destroys the clump, clears the RW
pointer, releases the model's TXD and animation-block references, and deletes
collision only when the model owns it.

The destroy callback must be idempotent and stage-aware. It must not free the
heap-owned interface until native clump/visual-structure teardown is complete.
After that, it must clear the model-info pointer table entry, reset the
streaming-info entry, release the TXD slot after its references are balanced,
release the retained source-model reference, and finally free the typed clone.
A failed or partial cleanup must leave the model slot retired and unavailable
for reuse.

## Vehicle entity model swap: read-only dispatch preflight implemented

A live vehicle cannot be changed safely by writing `m_nModelIndex` or by
calling the base `CEntity::SetModelIndex` on an arbitrary vehicle. The GTA
class hierarchy has a virtual destructor in `CPlaceable` at vtable slot 0;
`CEntity` then declares `Add`, `Add(rect)`, `Remove`, and `SetIsStatic`
before `SetModelIndex`. Therefore the virtual `SetModelIndex` entry is slot
5 (byte offset `0x14`) for the pinned executable.

The read-only native preflight now checks the live object's exact vtable,
reads slot 5 (`SetModelIndex`) and slot 8 (`DeleteRwObject`), and compares
both function pointers against an explicit whitelist from the GTA SA 1.0 US
reverse-engineered source. All accepted vehicle subclasses inherit
`CVehicle::DeleteRwObject` at `0x6D6410`; unknown or replaced entries are
rejected. It also verifies that the handle still resolves to the queued base
model, that the custom model-info clone belongs to this backend and has an
attached clump plus `CVehicleStructure`, and that custom/base
`vehicle_type` matches the live dispatch family.

| Concrete class | Vtable | Slot 5: `SetModelIndex` | Slot 8: `DeleteRwObject` |
| --- | ---: | ---: | ---: |
| `CAutomobile` | `0x871120` | `0x6A6590` | `0x6D6410` |
| `CMonsterTruck` | `0x8717D8` | `0x6A6590` | `0x6D6410` |
| `CQuadBike` | `0x871AE8` | `0x6A6590` | `0x6D6410` |
| `CHeli` | `0x871680` | `0x6A6590` | `0x6D6410` |
| `CPlane` | `0x871948` | `0x6A6590` | `0x6D6410` |
| `CTrailer` | `0x871C28` | `0x6A6590` | `0x6D6410` |
| `CBike` | `0x871360` | `0x6B8970` | `0x6D6410` |
| `CBmx` | `0x871528` | `0x6B8970` | `0x6D6410` |
| `CBoat` | `0x8721A0` | `0x6F1140` | `0x6D6410` |
| `CTrain` | `0x872370` | `0x6F5530` | `0x6D6410` |

The preflight deliberately excludes unknown vtables and the generic `CVehicle`
base. The six automobile-family entries are `CAutomobile` plus
`CMonsterTruck`, `CQuadBike`, `CHeli`, `CPlane`, and `CTrailer`; the
pinned class declarations confirm those five subclasses inherit
`CAutomobile`, so their virtual slot resolves to `CAutomobile::SetModelIndex`.
`CBmx` inherits `CBike` and therefore shares `CBike::SetModelIndex`.
Each concrete vtable remains explicitly listed so a new/unrecognized subclass
cannot be accepted merely because its model type looks compatible. Boats and
trains use their own verified setter path.

The `vehicle_type` family gate accepts only automobile family types 0, 1, 2,
3, 4, 7, 8, and 11; bike/BMX types 9/10; boat type 5; and train type 6. The
custom clone's type must also exactly equal the selected stock base model's
type. Compile-time assertions pin all ten vtable profiles and all twelve
supported model-type/family mappings.

`custom_vehicle_windows_native_preflight_vehicle_model_swap` is diagnostic
only. It returns copied integers (entity vtable, setter address, deleter
address, vehicle type,
dispatch family) and never returns a GTA pointer, calls the setter, deletes an
RW object, or changes a vehicle. The Rust game-thread probe exposes the latest
preflight status and fields through the `CustomVehicleWindows_PendingVehicle*`
diagnostic exports. A successful read-only preflight is **not** proof by itself that a swap has
been performed; it only reports whether the entity and custom model currently
satisfy the native preconditions.

The mutating path is implemented by
`custom_vehicle_windows_native_set_vehicle_model_index`. Immediately before
mutation it revalidates the generation-tagged GTA vehicle-pool handle, the
expected stock base model, backend ownership of the active model-info clone and
clump, and the live slot-5/slot-8 function pointers. It rejects generic,
unknown, and third-party vtables. The setter dispatches the verified
class-specific `SetModelIndex` implementation after the vehicle's existing
`DeleteRwObject` path has removed the old RenderWare instance.

The native helper snapshots installed upgrade IDs, remap index, and the vehicle
flag word before teardown. It reapplies upgrades and remap state after the
custom model is created. If restoration fails, it attempts to rebuild the stock
base model and restore those appearance components. A failed or unverifiable
rollback returns a distinct status so the Rust consumer retains the model
binding instead of freeing a slot that the entity may still reference.

The Windows game-thread consumer uses the generation-tagged
`VehicleModelBinding` lease and defers release until stream-out cleanup confirms
that the old entity is absent or no longer references the custom native slot.
The method dispatch and rollback path have compile-time/source-level coverage,
but still require in-game testing for damage, paintjob, colours, vehicle-specific
state, and actual RenderWare/collision behaviour.

Pinned sources for the vtable and method addresses:
[GTA-reversed CPlaceable](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Placeable.h),
[CEntity](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Entity.h),
[CVehicle](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/Vehicle.cpp),
[CAutomobile](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/Automobile.cpp),
[CMonsterTruck](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/MonsterTruck.cpp),
[CQuadBike](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/QuadBike.cpp),
[CHeli](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/Heli.cpp),
[CPlane](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/Plane.cpp),
[CTrailer](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/Trailer.cpp),
[CBike](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/Bike.cpp),
[CBmx](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/Bmx.cpp),
[CBoat](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/Boat.cpp),
and
[CTrain](https://github.com/gta-reversed/gta-reversed/blob/7beed6d04dc4a113dcce06e096c1d432882896de/source/game_sa/Entity/Vehicle/Train.cpp).
The class definitions in the corresponding `.h` files confirm the inheritance
used above. These addresses are for GTA SA 1.0 US x86 only.
## Implementation sequence

Keep this backend inside `Client/CustomVehicle/Windows`; do not restructure the
rest of open.mp.

1. **Profile and memory guards:** validate the exact GTA image identity, module
   bounds, all required table ranges, source vtable, pool pointers, and hook
   signatures. Add read-only tests where possible. No mutation on failed checks.
2. **TXD slot service:** implement preflight, slot allocation, stream-backed TXD
   load, reference accounting, and complete slot rollback.
3. **Model-info clone service:** implement typed heap allocation, base-model
   reference pinning, collision ownership rules, table publication, and
   rollback-safe teardown.
4. **DFF/clump service:** preload verified bytes off-thread; parse RW streams only
   on the game thread; add explicit collision policy; preflight the 50-entry
   vehicle-structure pool; attach through the vehicle-specific `SetClump`.
5. **Vehicle access/swap:** add a verified raw-entity access path or a typed host
   service, validate subclass dispatch and current model, then integrate the
   existing pending queue and generation-safe bindings.
6. **Runtime validation:** test load, repeated stream-in, stream-out, model
   replacement, client disconnect, asset failure, pool exhaustion, stale
   vehicle IDs, and cleanup. Compile success alone does not complete this step.

## Compatibility boundary

This audit covers only the strict GTA SA 1.0 US native executable profile. The
currently built Windows ASI network layer recognizes a small set of legacy
SA-MP client revisions, but that does not widen the native profile. No support
claim is made here for other GTA executables, 0.3.DL native model hooks,
distinct open.mp client binaries, Windows x64, Linux, macOS, or Android.

Android requires a separate native backend for the actual Android GTA
multiplayer client and its RenderWare/AML environment. The existing JNI
libraries compiling for four ABIs proves only that the portable bridge builds;
it does not provide a usable Android game-thread hook or native vehicle loader.


## Guarded in-memory TXD loader primitive

The Windows x86 native layer contains an internal memory-buffer TXD loader
for slots created by this backend. It is wired to the Rust download worker
through a bounded, connection-generation-tagged buffer queue; the native
loader is invoked only from the registered game-thread callback, and the
adapter records a model as TXD-loaded only after native loading succeeds.

The helper accepts a model ID plus a caller-owned byte buffer and performs
these checks on the verified GTA SA 1.0 US game thread.

1. Validate the model ID, non-empty buffer, 512 MiB bound, readable memory
   range, and the outer TXD RenderWare chunk envelope.
2. Recheck the strict executable profile and every newly used native function
   address: `RwStreamOpen` (`0x7ECEF0`), `RwStreamClose` (`0x7ECE20`),
   `CTxdStore::LoadTxd` (`0x731DD0`), `CTxdStore::AddRef` (`0x731A00`),
   and `CTxdStore::RemoveRef` (`0x731A30`).
3. Find the slot recorded for this exact custom model ID and require the
   backend's unique TXD name hash, null dictionary, zero references, no parent,
   and initialized paired streaming record.
4. Build the audited 12-byte `RwStreamMemory` (`position=0`,
   `nSize=buffer_size`, `memBlock=buffer`), open a
   `rwSTREAMMEMORY/rwSTREAMREAD` stream, call `CTxdStore::LoadTxd`, and
   always close the stream before the caller may release the buffer.
5. Only after a dictionary exists, set the matching
   `CStreamingInfo::load_state` to `LOADSTATE_LOADED` and acquire one
   explicit backend loader reference through `CTxdStore::AddRef`.

That loaded-state write is necessary: `CTxdStore::LoadTxd` itself does not
update `CStreamingInfo`, while the final `CTxdStore::RemoveRef` relies on
`CStreaming::RemoveModel` to see a loaded TXD and invoke
`CTxdStore::RemoveTxd`. This is the path that destroys the dictionary and
balances a TXD parent reference. Do not directly destroy a loaded dictionary
or call `RemoveTxdSlot` before streaming teardown.

The backend tracks the model ID, TXD name hash, loaded state, and whether the
loader reference is still held:

- `custom_vehicle_windows_native_load_txd_from_memory`: returns 1 for a
  successful load, 2 for an idempotent repeat, 3 when a dictionary exists but
  the load needs explicit abort, 0 for invalid/occupied input, and negative
  values for invalid arguments, unsafe profile, or ownership mismatch.
- `custom_vehicle_windows_native_release_txd_loader_reference`: releases
  only the temporary loader reference and requires at least two references
  first, so it cannot accidentally trigger final teardown. The model-info and
  clump must already own their references.
- `custom_vehicle_windows_native_abort_txd_memory_load`: allowed only when
  the loader owns the sole reference. It calls `CTxdStore::RemoveRef`, lets
  GTA's streaming path destroy the dictionary and parent link, verifies the
  empty streaming record, then frees the slot.
- `custom_vehicle_windows_native_rollback_empty_txd_slot`: refuses to run
  while the loader reference is still held. It handles a never-loaded empty
  allocation after native vacancy checks pass.
- `custom_vehicle_windows_native_finalize_released_txd_slot`: handles the
  different post-clump case where the last `CTxdStore::RemoveRef` has already
  invoked `CStreaming::RemoveModel`. It requires a null dictionary, exact
  zero references, no parent, and initialized streaming metadata before
  removing the remaining `TxdDef` pool entry.

The caller's input buffer must remain stable and immutable until the function
returns. The helper never stores the input pointer. The Rust adapter now
transfers verified TXD bytes through a bounded game-thread queue and tracks
the successfully loaded models; model-info clone creation, DFF attachment,
and teardown are handled by the adjacent lifecycle callbacks. The remaining
major validation gap is a controlled GTA SA 1.0 US runtime test; compile/CI
success is not proof of native memory, collision, or rendering correctness.

### Verified download-to-game-thread handoff

The Windows Rust adapter now connects the verified TXD cache to the native
loader:

1. The download worker validates exact file size and CRC32, writes the file
   through the existing temporary-file/cache validation path, and matches the
   TXD checksum and size against registered custom vehicle model manifests.
2. It moves the verified byte vector into a bounded TXD-load queue. The queue
   holds at most four transfer records and at most 512 MiB of retained buffers
   in aggregate. Multiple model IDs referencing the same TXD checksum share
   the same reference-counted byte buffer.
3. The verified GTA game-thread callback processes at most one model's TXD per
   tick. It finds or reserves that model's native TXD slot through the
   TxdResourceSlotRegistry, calls
   custom_vehicle_windows_native_load_txd_from_memory, and keeps the buffer
   alive until the synchronous RenderWare stream is closed.
4. RPC 226 (FinishDownload) is deferred until every model ID referencing that
   TXD checksum has loaded successfully. Therefore the session's TXD
   downloaded/acknowledged state cannot advance merely because the file was
   written to disk.
5. A native parser result that reports a partial dictionary is sent through
   custom_vehicle_windows_native_abort_txd_memory_load. An empty failed slot
   uses the narrow rollback helper. The Rust adapter releases the portable
   mapping only after both the native pool and streaming record report vacancy.
   If teardown cannot be proven, it retires the mapping and retains it rather
   than making the slot reusable.
6. On connection lifecycle reset, queued-but-not-active TXD buffers are
   discarded. If an active load completes after the adapter session has ended,
   the adapter rejects completion and the native loader reference is aborted;
   cleanup failure leaves the mapping retired.
7. Successfully acknowledged TXD models remain recorded as native
   loader-owned resources until the multiplayer session ends. Disconnect and
   reinitialization advance a session generation under the TXD queue lock,
   invalidate stale active work, and schedule these loaded models for
   game-thread abort/teardown. The cleanup queue retries incomplete teardown
   without releasing the portable mapping. ASI shutdown remains blocked while
   cleanup is pending or any TXD registry mapping remains reserved.

CustomVehicleWindows_TxdLoadQueueSize and
CustomVehicleWindows_TxdLoadOperationResult expose copied diagnostic state
only; they never expose native pointers. The result status is 1 for loaded,
2 for an idempotent already-loaded TXD, and negative for validation/profile/
cleanup failures.

The loader reference remains owned by the backend at this stage. It must not
be released until the future model-info/clump implementation has acquired its
own balanced native references. In-game GTA SA TXD parsing and teardown remain
unverified runtime tests; Windows/portable/Android build success does not prove
the native RenderWare path works in a running game process.
