# Android multiplayer client integration audit

**Status:** two source candidates inspected; neither is a verified runtime target.  
**Candidate repository:** [kuzia15/SAMP-Mobile](https://github.com/kuzia15/SAMP-Mobile).

## Candidate matrix

| Candidate branch | Reviewed revision | Android application ID | App version in source | ABI declared by source |
| --- | --- | --- | --- | --- |
| [GTA-2.10](https://github.com/kuzia15/SAMP-Mobile/tree/GTA-2.10) | `c67c8bdfbc95840ec2d016c456a1a978bdef8fbf` (2026-09-21) | `com.samp.mobile` | `0.8.2.1` | `armeabi-v7a`, `arm64-v8a` |
| [GTA-2.11](https://github.com/kuzia15/SAMP-Mobile/tree/GTA-2.11) | `0a805d4c3d1adbc0baccd02125901f9987cb1ab1` (2026-09-24) | `com.gta.game` | `1.0.0` | `arm64-v8a` only |

The `GTA-2.11` value is the candidate repository branch/client label. It is
not evidence that its installed `libGTASA.so` matches the AML Plugin SDK's
documented GTA:SA v2.10 profile. The source APK and game-library binaries have
not been fingerprinted.

## Shared source observations

Both branches contain a multiplayer RakNet client and in-process vehicle model
code. In `CNetGame::CNetGame`, the client obtains a
`RakClientInterface`, initializes player/vehicle pools, and registers RPC
handlers. Its destructor disconnects, unregisters RPC handlers, destroys the
RakClient interface, and tears down the pools. `RegisterRPCs` registers
vehicle-related RPC callbacks through the client's internal RakNet object.

Both branches include `CVehicleModelInfo` setup/teardown code. The inspected
`CVehicleModelInfo__SetClump` allocates a `CVehicleStructure`, attaches the
clump, and runs vehicle hierarchy/render setup. Its matching teardown destroys
the vehicle structure and delegates clump cleanup. This is internal client
implementation code, not a public plugin interface.

The 2.10 CMake target is C++20 and uses `-fvisibility=hidden`. The 2.11
release target also hides symbols and adds stack-protector and 16 KB page-size
link options; its debug visibility setting does not make the release ABI
public. The 2.11 model-info header declares different 32-bit/64-bit object
sizes, reinforcing that native layouts must be validated per actual binary.

## Host integration gap

The inspected sources do not provide a stable, exported third-party C ABI for:

1. obtaining the live `CNetGame` / RakClient instance;
2. observing and consuming extension RPCs without replacing existing handlers;
3. enqueueing outgoing extension RPCs;
4. completing downloaded assets on a worker thread and handing them to the
   game thread; or
5. registering a drained game-thread callback with a documented lifetime.

Hidden C++ symbols mean an AML plugin must not assume it can find
`RegisterRPCs`, `CNetGame`, or vehicle-pool objects through `dlsym`.
Finding a function name or an address would not prove that its object lifetime,
thread, binary layout, and callback ordering are safe.

A narrow, versioned C host API is therefore defined in
[`custom_vehicle_android_host_api.h`](include/custom_vehicle_android_host_api.h).
ABI v3 specifies fixed-width fields, application/game identity, an exact
64-character lowercase SHA-256 build identifier, callback drain barriers,
and buffer-copy/borrowed-buffer lifetime rules. RPC callbacks can pass through,
consume, replace, or reject packets. For RPC 164 the host must provide a
63-byte replacement buffer so the shared adapter can rewrite a custom model
ID to its compatible base vehicle ID. The host must validate the replacement
length before forwarding the bytes to the stock handler. The AML bootstrap checks only
for the explicit `custom_vehicle_android_get_host_api` export in an already
loaded `libsamp.so` and validates the returned structure. It does not search
for C++ internals or load an unknown host library.

A valid ABI structure is not a supported game profile. No Android
`libGTASA.so` SHA-256 allowlist is configured, and the candidate clients do
not yet export this host API. Consequently the plugin logs diagnostics only:
it does not register RPC or tick callbacks, hook the game, register models,
read/write game structures, or change vehicles.

## Confirmed RPC 164 integration seam

The reviewed SAMP-Mobile source provides a concrete location for ABI v3
dispatch. In both reviewed revisions:

- `SAMPRPC.cpp` assigns numeric ID 164 to `RPC_WorldVehicleAdd`.
- `RakPeer::Receive()` routes incoming `ID_RPC` packets into
  `HandleRPCPacket()`. The source explicitly states that RPC callbacks run on
  the user thread rather than the network update thread.
- `HandleRPCPacket()` resolves the `RPCNode`, copies the payload into
  `RPCParameters::input`, and then calls the registered stock function.
  `RPCNode::uniqueIdentifier` contains the numeric RPC identifier.
- `vehiclepool.h` defines a packed 63-byte `NEW_VEHICLE`; its 32-bit
  `iVehicleType` field starts at byte offset 2.
- `WorldVehicleAdd()` validates that model field as 400-611 before adding the
  vehicle to the client pool.

Therefore the best source-level integration point is immediately before the
stock function call in `HandleRPCPacket()`, after the RPC node and copied
payload are available. The host can dispatch ABI v3 using the numeric RPC ID
and byte-aligned payload, then preserve the stock function for
`PASS_THROUGH` or invoke it with the same-size rewritten buffer for
`REPLACE_PAYLOAD`. This avoids replacing the built-in RPC 164 handler.

The shared vehicle rewrite helper already changes only bytes 2-5 of the
63-byte RPC 164 payload to the manifest's compatible base model ID. The full
callback contract, action mapping, bit-length checks, host-buffer lifetime,
and client shutdown ordering are recorded in
[HOST_ABI_V3_INTEGRATION.md](HOST_ABI_V3_INTEGRATION.md).

This is a source-level integration plan, not a committed SAMP-Mobile patch.
The host ABI export, callback dispatch, game-thread identity, installed APK
fingerprints, and Android model/rendering backend still require implementation
and runtime verification.

## Candidate frame-loop entry points

The source audit follows the network receive path back to the startup code,
not just to hook definitions:

- **GTA-2.10:** `JNI_OnLoad()` calls `InstallSpecialHooks()`, which calls
  `InjectHooks()`, which calls `CGame::InjectHooks()`. That redirects the
  engine's `CGame::Process()`. The candidate implementation calls
  `MainLoop()`, and `MainLoop()` calls `pNetGame->Process()`. This is a
  complete source-level route to the RakNet receive loop.
- **GTA-2.11:** \`JNI_OnLoad()\` calls \`InstallSpecialHooks()\`, which registers the \`MainMenuScreen::Update\` hook. That hook calls \`MainMenu_OnStartSAMP()\`; the SAMP start callback calls \`pGame->StartGame()\`, which invokes \`InstallHooks()\`. \`InstallHooks()\` registers \`Render2dStuff_hook()\`, and that hook calls \`MainLoop()\`, which processes \`pNetGame\`. This establishes a connected source-level network tick route for the pinned revision.
- \`CGame::Process()\` itself does not call \`MainLoop()\` in this snapshot, but that is not the only route. The actual runtime timing/order of the menu callback, hook success, and RPC/game-thread identity still require device instrumentation. Do not install a duplicate Render2d hook.
- The Java `GameThread.ExecutorThread` calls
  `GameNative.implOnDrawFrame()` inside its exit-controlled loop. Its native
  implementation is supplied by a prebuilt `Game` library and is not in the
  reviewed source tree. This call does not prove the Render2d hook is active
  or that the RakNet RPC callback shares that thread.

These are source-level findings only. They do not prove runtime thread IDs,
lifecycle stability, installed APK fingerprints, or native vehicle-model
behavior. To progress GTA-2.11, a concrete client fork must either connect
`InstallHooks()` to its actual startup path or establish a different active
`MainLoop()` caller. Then instrument the frame and RPC callback in the built
client and compare thread IDs across connect, disconnect, pause, and resume.

Keep Android diagnostics-only until the active network loop, runtime thread
identity, exact APK/native-library fingerprints, and model/rendering layouts
are independently verified.
 
## AML profile distinction

The pinned AML Plugin SDK build in this repository documents these profiles:

| AML profile | PSDK game target |
| --- | --- |
| `armeabi-v7a` / AML32 | GTA:SA v2.00 |
| `arm64-v8a` / AML64 | GTA:SA v2.10 (64-bit) |

These PSDK targets must not be inferred from the SAMP-Mobile branch names.
In particular, the candidate's `GTA-2.11` branch is not currently declared
as a supported PSDK target. The portable JNI bridge can cross-compile for
Android x86/x86_64 as well, but that does not make those ABIs supported AML
game profiles.

## Runtime thread probe

A diagnostics-only patch for the pinned GTA-2.11 candidate is maintained in
[`SAMP-Mobile-Patches/GTA-2.11`](../SAMP-Mobile-Patches/GTA-2.11/README.md).
It records `gettid()` at the Render2d hook, SAMP start callback,
`CNetGame::Process()`, RPC 164 / registered extension callback dispatch, and
network-game teardown. CI checks that the patch applies to the exact pinned
source revision. This is a patch artifact for a client fork; it does not
modify upstream SAMP-Mobile.

The probe does not register extension RPCs or enable vehicle-model operations.
RPC 164 is the first practical callback to compare. RPC 220-227 only appear
after those handlers are registered in a later client integration. Keep AML
diagnostics-only until device logs and APK/library fingerprints are collected.

## Required next implementation steps

1. Add the ABI v3 export to a concrete SAMP-Mobile host build, with explicit
   default symbol visibility and a stable host-context lifetime.
2. Implement RPC dispatch and outgoing RPC enqueueing at the client's existing
   RakNet boundary; support safe replacement of the RPC 164 payload before
   calling the stock handler, without disrupting unrelated stock RPCs.
3. Implement a game-thread callback that has a documented unregister/drain
   guarantee and owns vehicle/model mutation.
4. Record SHA-256 fingerprints of the actual supported APK-native libraries
   and allowlist exact application/version/ABI/game-build combinations.
5. Independently audit the Android vehicle-model, TXD, collision, and RenderWare
   layouts for each 32-bit/64-bit binary before enabling any native operation.

Until these steps are complete, keep Android in diagnostics-only mode. Do not
reuse Windows x86 addresses, model layouts, vtable assumptions, or collision
ownership rules on Android.

No source from SAMP-Mobile is copied into this repository, and no runtime test
against either candidate has been performed.
