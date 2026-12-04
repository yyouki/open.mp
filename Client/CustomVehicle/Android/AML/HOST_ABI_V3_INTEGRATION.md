# Android Host ABI v3 integration point

This document records the source-level integration seam found in the two
reviewed SAMP-Mobile candidates. It is an implementation guide for a future
client-side ABI v3 provider; it is not a claim that either candidate currently
exports the provider or that either APK has been runtime-verified.

## Audited source revisions

| Candidate | Reviewed revision | Relevant source |
| --- | --- | --- |
| GTA-2.10 | `c67c8bdfbc95840ec2d016c456a1a978bdef8fbf` | `app/src/main/cpp/samp/vendor/raknet/RakPeer.cpp`, `RPCNode.h`, `SAMP/SAMPRPC.cpp`; `app/src/main/cpp/samp/net/netgame.cpp`, `netrpc.cpp`, `vehiclepool.h` |
| GTA-2.11 | `0a805d4c3d1adbc0baccd02125901f9987cb1ab1` | Same source paths |

The RPC dispatch implementation and the packed `NEW_VEHICLE` declaration were
inspected in both revisions. Matching source does not prove that the built
`libGTASA.so` binaries, ABI layouts, or runtime thread behavior are identical.

## Confirmed RPC 164 contract

The audited `SAMP/SAMPRPC.cpp` defines:

- `RPC_WorldVehicleAdd = 164`;
- `RPC_WorldVehicleRemove = 165`.

`vehiclepool.h` declares `NEW_VEHICLE` inside `#pragma pack(push, 1)`.
Its fields add up to exactly 63 bytes. The model field
`iVehicleType` is the 32-bit integer at byte offset 2, immediately after the
16-bit `VehicleID`.

| Field | Offset | Size |
| --- | ---: | ---: |
| `VehicleID` | 0 | 2 |
| `iVehicleType` | 2 | 4 |
| `vecPos` | 6 | 12 |
| `fRotation` | 18 | 4 |
| Two vehicle colours | 22 | 2 |
| `fHealth` | 24 | 4 |
| `byteInterior` | 28 | 1 |
| `dwDoorDamageStatus` | 29 | 4 |
| `dwPanelDamageStatus` | 33 | 4 |
| Light, tyre and siren bytes | 37 | 3 |
| `byteModSlots[14]` | 40 | 14 |
| `bytePaintJob` | 54 | 1 |
| `iBodyColor1` | 55 | 4 |
| `iBodyColor2` | 59 | 4 |
| **Total** | | **63** |

The shared protocol already defines `StreamInVehicleWireSize == 63` and
`StreamInVehicleModelFieldOffset == 2`. Its rewrite helper changes only
bytes 2-5 to the compatible base vehicle model ID, preserving every other
byte. Regression tests check the exact size, little-endian model value,
in-place operation, and that all non-model bytes remain unchanged.

The Android JNI bridge now exposes the same operation through
`NativeBridge.rewriteStreamInVehicle(byte[])`. It returns a caller-owned copy
of the packet and the status/model-ID metadata described below; the original
Java input array is not modified. This is a portable helper for a host that
already owns the verified RPC dispatch seam. It does not patch RakNet or
replace the stock RPC handler itself.

The audited `WorldVehicleAdd(RPCParameters*)` handler reads this structure and
rejects `iVehicleType` outside 400-611 before calling
`CVehiclePool::New`. Therefore, a custom ID must be resolved and rewritten
before the stock handler runs. Replacing the model field after vehicle
construction is too late.

## Correct dispatch seam

In the reviewed RakNet source:

1. `CNetGame::Process()` calls `UpdateNetwork()` on its roughly 30 Hz update
   cadence.
2. `CNetGame::UpdateNetwork()` calls `m_pRakClient->Receive()`.
3. `RakPeer::Receive()` receives `ID_RPC` packets and calls
   `HandleRPCPacket()`. The source comment explicitly says RPC callbacks run
   on the user thread, not the network update thread.
4. `HandleRPCPacket()` resolves the registered `RPCNode`, reads the
   compressed payload bit count, copies the RPC payload to a byte buffer, and
   fills `RPCParameters`.
5. Immediately before `node->staticFunctionPointer(&rpcParms)`, the source has
   both the numeric ID in `node->uniqueIdentifier` and the exact payload in
   `rpcParms.input`.

The recommended host-side integration is a pre-handler dispatch call at step
5. The host calls the ABI v3 callback registered for
`node->uniqueIdentifier`, using `rpcParms.input` as the borrowed input. This
is narrower than replacing a registered stock RPC function: the stock
`WorldVehicleAdd` function remains registered and is called with the
replacement buffer only when the callback returns `REPLACE_PAYLOAD`.

The host-side dispatcher must implement the ABI v3 actions as follows:

| Callback result | Host behavior |
| --- | --- |
| `PASS_THROUGH` | Call the original stock handler with the original input. |
| `CONSUME` | Do not call the stock handler; finish processing this RPC normally. |
| `REPLACE_PAYLOAD` | Validate output size and capacity, set `rpcParms.input` to the replacement buffer, update the bit count to `replacement_size * 8`, then call the stock handler. |
| `REJECT` | Do not call the stock handler; record a bounded diagnostic and finish processing this RPC normally. |

The ABI v3 callback is byte-oriented. The host must not pass a non-byte-aligned
RPC payload into it: preserve normal stock behavior for unrelated non-byte-
aligned RPCs, and reject a registered extension RPC if its contract requires
byte alignment but the packet is not byte-aligned. For RPC 164, require exactly
504 payload bits (63 bytes) and provide a non-overlapping, writable
63-byte-or-larger replacement buffer. Keep the replacement storage alive until
the stock RPC handler returns. Treat unknown callback actions, over-capacity
sizes, zero-length replacement results, and malformed RPC 164 sizes as
`REJECT`. Do not change the RPC 164 bit count to a value inconsistent with the
replacement byte length.

RPC 227 (`VehicleDownloadCompleted`) is intentionally a zero-payload RPC.
In the audited `RakPeer::HandleRPCPacket()`, zero-bit RPCs invoke the registered
stock callback through a separate branch before the payload-copy path. The
host's pre-handler interception must cover this branch as well as the normal
payload branch. For RPC 227, invoke ABI v3 with `payload == nullptr` and
`payload_size == 0`; this is valid and must not be rejected as malformed.
All other custom vehicle extension RPCs (220-226) require their defined
non-empty payloads and must still fail closed when empty.

For RPC 164 specifically, use the shared
`custom_vehicle_adapter_rewrite_stream_in_vehicle()` operation:

- Return value 0: this is a standard vehicle; use `PASS_THROUGH`.
- Return value 1: known custom model with verified assets; use
  `REPLACE_PAYLOAD` with the 63-byte rewritten base-model payload.
- Return value 2: known custom model whose assets are still pending; still
  rewrite to the base model and let the game-thread lifecycle queue wait for
  asset readiness.
- Return value -1: unknown custom ID, invalid data, or insufficient output;
  use `REJECT`.

For extension RPC IDs 220-227, route the byte payload through
`custom_vehicle_adapter_handle_server_rpc()`: map its consume result to
`CONSUME`, pass-through result to `PASS_THROUGH`, and invalid input to
`REJECT`. Keep native SA-MP artwork RPCs 179 and 181-189 untouched.

## Threading and lifecycle constraints

The pinned source revisions expose different frame-loop integration states:

- **GTA-2.10:** `JNI_OnLoad()` calls `InstallSpecialHooks()`, which calls
  `InjectHooks()`, which calls `CGame::InjectHooks()`. That hook redirects
  the engine's `CGame::Process()` to the SAMP-Mobile implementation.
  `CGame::Process()` calls `MainLoop()`, and `MainLoop()` calls
  `pNetGame->Process()`. This is a complete source-level route to the RakNet
  receive loop.
- **GTA-2.11:** \`JNI_OnLoad()\` calls \`InstallSpecialHooks()\`, which registers the \`MainMenuScreen::Update\` hook. That hook calls \`MainMenu_OnStartSAMP()\`; the SAMP start callback calls \`pGame->StartGame()\`, which invokes \`InstallHooks()\`. \`InstallHooks()\` registers \`Render2dStuff_hook()\`, and that hook calls \`MainLoop()\`, which processes \`pNetGame\`. This establishes a connected source-level network tick route for the pinned revision.
- \`CGame::Process()\` itself does not call \`MainLoop()\` in this snapshot, but that is not the only route. The actual runtime timing/order of the menu callback, hook success, and RPC/game-thread identity still require device instrumentation. Do not install a duplicate Render2d hook.
- The Java `GameThread.ExecutorThread` runs
  `GameNative.implOnDrawFrame()` inside its exit-controlled loop. The native
  implementation is supplied by the prebuilt `Game` library and is not
  present in the reviewed source tree. This Java call alone does not prove
  that `Render2dStuff_hook()` is registered or that RPC callbacks share its
  runtime thread.

The audit deliberately distinguishes source-level function bodies from
installed hook paths and runtime thread identity. Before enabling the ABI v3
game-thread callback, inspect the complete startup path of the selected
client build and instrument the actual target binary at the frame hook and
RPC callback. Record thread IDs and verify lifecycle behavior across connect,
disconnect, pause, and resume.

The source path shows that the RakNet RPC handler is invoked from the thread
that calls `RakPeer::Receive()`. The candidate's `CNetGame::Process()` owns
the call site, but the exact caller thread must still be verified on each
built client and ABI before the host advertises a verified game-thread
callback. Do not infer Android native-game safety from the phrase "user
thread" alone.



The provider should:

1. Publish one stable host context per live multiplayer-client instance.
2. Register the ABI v3 RPC callbacks only after the `RakClientInterface`
   exists, without unregistering or replacing the stock RPC 164 handler.
3. Copy and enqueue outgoing RPC bytes; do not synchronously re-enter the
   custom-vehicle adapter from a callback that runs while adapter state is
   locked.
4. Dispatch the game-thread callback only from a positively verified game
   thread. Asset download and file I/O remain on worker threads.
5. On shutdown, stop accepting new work, unregister RPC and tick callbacks
   using the ABI drain barriers, cancel/drain accepted downloads, and only then
   destroy the host context or multiplayer client. Do not wait for a callback
   to drain from inside that same callback.

The reviewed `CNetGame` destructor disconnects the RakClient, unregisters
stock RPCs, destroys the RakClient interface, and then destroys the game pools.
The host provider must be quiesced and its callbacks drained before the
RakClient is destroyed and before any callback can reference the vehicle pool.
The provider's own storage must outlive every callback it registered.

## What remains unverified

This source audit does not provide:

- an ABI v3 export in either SAMP-Mobile candidate;
- a device-tested hook or patch at the pre-handler dispatch seam;
- a verified game-thread ID or runtime callback ordering;
- installed APK signing-certificate evidence or actual native-library hashes;
- Android model-info, TXD, RenderWare, collision, streaming, or vehicle-pool
  layouts for the built binaries; or
- a functioning Android DFF/TXD loader or custom vehicle renderer.

Until the provider is implemented in a concrete client build and the installed
APK/native libraries are audited, AML must remain diagnostics-only. No
Windows x86 address, layout, vtable, or collision assumption may be reused on
Android.

## Repeatable source audit

The source-level assumptions above are checked by
[the pinned SAMP-Mobile source audit workflow](../../../../.github/workflows/custom-vehicle-samp-mobile-audit.yml).
It fetches the reviewed revisions rather than mutable branch names:

- GTA-2.10: `c67c8bdfbc95840ec2d016c456a1a978bdef8fbf`
- GTA-2.11: `0a805d4c3d1adbc0baccd02125901f9987cb1ab1`

The audit checks the RakPeer dispatch seam, stock-handler payload handoff,
RPC 164 identifier, packed `NEW_VEHICLE` field order, and CNetGame network
and teardown order. It is deliberately a static source audit. It does not
verify an installed APK, a native-library SHA-256, Android thread identity,
or any RenderWare/model-info runtime behavior.


## RakNet RPC registration and mapping prerequisites

The open.mp server declares the extension as eight numeric RPCs (220–227) in
`Shared/NetCode/custommodels.hpp`. The SAMP-Mobile candidates currently
register RPC 164 and the other stock handlers in `RegisterRPCs()`; neither
candidate registers handlers for 220–227.

This matters because `RakPeer::HandleRPCPacket()` resolves the incoming
identifier through its local `RPCMap` before calling the stock function
pointer. A pre-handler dispatch hook alone cannot receive an extension RPC
that the client has not registered: the packet is rejected as unregistered
before the hook's intended callback path.

For the audited SAMP-Mobile revisions, the live `RakPeer::RPC()`
implementation serializes `*uniqueID` directly as the one-byte RPC ID,
followed by the compressed payload bit count and payload bytes. It uses the
normal `RakClientInterface::RPC()` BitStream path; the legacy
`HandleBufferedRPC()` code containing a per-connection map lookup is inside
a commented-out block and is not the active outbound serializer. Therefore,
the current source does **not** require the server to advertise an additional
per-connection `ID_RPC_MAPPING` entry for custom RPC IDs 220–227.

The client still needs local entries for all eight custom IDs. Incoming
`HandleRPCPacket()` resolves the one-byte ID through its local `RPCMap`
before it invokes the registered callback. If an extension ID is not
registered, the packet is rejected before the ABI v3 pre-handler dispatch
can process it. The concrete client patch must therefore register and
unregister the eight extension identifiers symmetrically, preserve the
stock RPC 164 registration, and call the existing typed RPC serializer for
outgoing extension traffic rather than crafting an unframed `Send()` packet.

The cross-repository check is automated by
`AML/tools/audit_android_rpc_interop.py`. It compares the server's exact
220–227 declarations to the client source, verifies local numeric RPC lookup
and direct one-byte outbound serialization, and reports the missing
SAMP-Mobile extension registrations as **PENDING** until all eight are
registered and unregistered symmetrically. It does not change upstream
SAMP-Mobile or claim runtime interoperability.


## GTA-2.11 runtime thread probe

A diagnostics-only patch is stored in
[`SAMP-Mobile-Patches/GTA-2.11`](../SAMP-Mobile-Patches/GTA-2.11/README.md)
and validated against the pinned candidate source by CI. It records the
thread ID at Render2d, `CNetGame::Process()`, RPC callback dispatch, and
network-game teardown. The expected synchronous call path should report the
same Linux TID at Render2d, NetGame processing, and the RPC callback. This
must be confirmed with logs from an actual built APK; the static audit cannot
prove runtime thread identity.

The patch does not register RPC 220-227, alter RPC payloads, or enable model
loading. Initially compare stock RPC 164 callback logs. Keep all model and
asset operations disabled until the runtime evidence, APK fingerprints, and
per-binary RenderWare/vehicle layouts have been independently verified.
