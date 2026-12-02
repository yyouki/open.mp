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

The current ASI handles capability negotiation, asset downloads, integrity
validation, RPC 164/165 interception, and the copied handoff queue. The optional
game-thread callback currently verifies that the corresponding GTA entity
exists; it does not pop the queue, allocate a native model, parse RenderWare
assets, attach a clump, or mutate a vehicle.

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

### Current native allocation primitive

`custom_vehicle_windows_native_allocate_txd_slot(custom_model_id, &slot)`
is a Windows x86 backend primitive, not yet connected to the RPC/model
lifecycle. It accepts only the custom vehicle model-ID range and requires the
SDK's exact GTA executable fingerprint gate plus local PE32/module checks for
the `CPools::GetVehicle`, `CTxdStore::AddTxdSlot`,
`CTxdStore::RemoveTxdSlot`, and `CKeyGen::GetUppercaseKey` code addresses.

Before mutation it validates the complete TXD pool header, 5,000-entry storage
and slot-state arrays, cursor range, the first slot selected by the pinned
`CPool::FindFreeSlot()` scan, and that slot's initialized streaming record.
It then calls `AddTxdSlot` with a deterministic per-model name, computes
that name's uppercase key through the pinned `CKeyGen::GetUppercaseKey` entry,
and verifies the returned entry has the expected hash, a null dictionary, zero
references, no parent, and a reset streaming record. If the returned slot
differs from the preflight candidate, the backend records this proven ownership
and attempts the narrow empty-slot rollback before returning failure.

`custom_vehicle_windows_native_rollback_empty_txd_slot(slot)` is deliberately
narrow: it also requires a backend-owned allocation marker, so an arbitrary
foreign empty TXD slot cannot be removed through this helper. It refuses any
entry with a dictionary, nonzero references, a parent, a non-reset streaming
record, or a name hash different from the value recorded at allocation. It calls
`RemoveTxdSlot` only for an entry that passes all those checks, then re-runs the
vacancy probe before clearing the ownership marker. This is
suitable for an allocation rejected before any TXD load/reference is attached;
it is not a replacement for loaded-TXD teardown through
`CStreaming::RemoveModel`.

The Windows x86 Rust adapter exposes
`CustomVehicleWindows_RequestTxdSlotAllocation` and
`CustomVehicleWindows_RequestTxdSlotRelease`. Requests enter a single-operation
queue and are consumed only from the registered, verified game-thread callback.
The adapter calls the portable `TxdResourceSlotRegistry` synchronously there,
which owns the custom-model-to-TXD-slot/resource-ID mapping. The operation result
and registry-size exports expose only copied integers, never GTA pointers.

Shutdown is refused while an operation is pending/processing or the registry
still owns a TXD mapping. Release retires the portable mapping and invokes the
native rollback/confirmation helper; it succeeds only when the native pool slot
and paired `CStreamingInfo` entry are both confirmed vacant. A loaded dictionary
or stale streaming record leaves the mapping retired and reserved for retry.

This integrates allocation and empty-slot release, but it does not load TXD
streams, create RenderWare dictionaries/clumps, register vehicle model-info,
attach vehicle structures, or swap live vehicles. A future loader must add the
audited TXD stream/refcount/streaming-state lifecycle before releasing any
loaded dictionary.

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
shows the buffer-backed TXD and DFF stream path. The project must implement
buffer ownership so the memory remains valid until the synchronous RW stream
reader returns.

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
version, each a little-endian 32-bit value. The TXD chunk ID is `0x16`.
The project's envelope helper verifies that ID and that the declared payload
size exactly matches the remaining bytes; it does not replace GTA's internal
dictionary parser or validate nested texture data.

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

### Embedded collision is a separate ownership milestone

The DFF collision plugin's stream reader obtains its target model through
`CCollisionPlugin::ms_currentModel` and installs a newly read collision model
on that target. The MTA vehicle DFF path first removes the existing collision
model before parsing. That exact sequence cannot be copied blindly here:
our shallow clone initially shares the base model's collision pointer and has
the collision-ownership flag cleared.

Until an independent collision allocation/ownership path is implemented and
tested, the first renderer milestone should either:

- accept only DFFs without embedded collision chunks and retain the compatible
  base vehicle collision; or
- add a distinct owned collision-model stage, with a verified rollback path
  that never destroys the source model's collision.

Do not enable arbitrary embedded collision replacement merely by setting the
clone's ownership bit. The pointer, ownership flag, source reference, and
collision teardown must change together.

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

## Vehicle entity model swap is still blocked

The pinned code exposes these functions:

| Operation | Entry point |
| --- | ---: |
| `CEntity::SetModelIndex` | `0x532AE0` |
| `CVehicle::SetModelIndex` | `0x6D6A40` |

These addresses prove that a model-index setter exists, but they do not make
calling the base function on an arbitrary vehicle safe. Vehicle subclasses
such as automobiles and bikes may override model-index setup and perform
additional node/vehicle initialization. A correct swap must use the live
entity's verified virtual dispatch (or a verified type-specific call), not
blindly call `CEntity::SetModelIndex` on every vehicle.

Before changing a spawned vehicle, the native consumer must:

- resolve the current SA-MP vehicle ID to the current GTA entity;
- verify the entity still exists and still represents the queued base model;
- prove the handle/pool mapping has not been reused since the RPC was queued;
- verify the custom model is fully active, including its attached clump;
- perform the model change using the correct vehicle subclass dispatch;
- bind the SA-MP pool ID to the custom model using the generation-tagged lease;
- release the lease only after the native entity has completed teardown.

The SDK service maps a SA-MP pool ID to a GTA handle and confirms
existence. The Windows x86 native accessor can use the verified
`CPools::GetVehicle(handle)` function to resolve the live pointer inside the
game-thread callback. Reading the current model index and invoking the correct
vehicle-subclass virtual setter remain part of the native accessor implementation;
the handle itself must never be treated as a pointer.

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
for slots created by this backend. The Rust download worker now connects
verified TXD assets to this helper through a bounded queue, but the integration
still does not register GTA vehicle model-info, parse DFFs, attach clumps, or
enable vehicle rendering.

The helper accepts a model ID plus a caller-owned byte buffer and performs
these checks on the verified GTA SA 1.0 US game thread:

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
- `custom_vehicle_windows_native_rollback_empty_txd_slot`: now refuses to
  run while the loader reference is still held. After normal model/clump
  teardown, it can remove the empty slot only after native vacancy checks pass.

The caller's input buffer must remain stable and immutable until the function
returns. The helper never stores the input pointer.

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
