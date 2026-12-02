# Android multiplayer client integration audit

**Status:** candidate identified; not a supported runtime target.  
**Candidate source:** [kuzia15/SAMP-Mobile, `GTA-2.10` branch](https://github.com/kuzia15/SAMP-Mobile/tree/GTA-2.10)  
**Reviewed source revision:** `c67c8bdfbc95840ec2d016c456a1a978bdef8fbf` (2026-09-21).

This audit identifies one concrete Android multiplayer-client source tree to
investigate for a first host-specific integration. It does not establish that
the current AML bootstrap works as a custom vehicle plugin for this client.

## Evidence from the inspected source

- The Android application declares package `com.samp.mobile`, version
  `0.8.2.1`, and ABI filters `armeabi-v7a` and `arm64-v8a` in
  `app/build.gradle`.
- `app/src/main/cpp/samp/CMakeLists.txt` builds a native shared target named
  `samp`, selects a 32-bit or 64-bit compile profile through
  `VER_x32`, and applies `-fvisibility=hidden`.
- `CNetGame::CNetGame` in `app/src/main/cpp/samp/net/netgame.cpp` obtains a
  `RakClientInterface` from `RakNetworkFactory::GetRakClientInterface()`,
  then calls `RegisterRPCs` and `RegisterScriptRPCs`.
- `RegisterRPCs` in `app/src/main/cpp/samp/net/netrpc.cpp` registers the
  client-side handlers using `RegisterAsRemoteProcedureCall`. The same
  file registers vehicle-related RPC handlers.
- `CNetGame` exposes accessors for its RakClient and vehicle pool inside the
  client source, but this review did not establish a stable, exported
  third-party ABI for obtaining a live `CNetGame` instance from an AML module.
- `app/src/main/cpp/samp/game/Models/VehicleModelInfo.cpp` contains the
  vehicle clump attach and RenderWare object teardown paths. Those are part of
  the client source implementation, not a documented external plugin API.

## Integration implications

The source confirms that this candidate contains both a RakNet client and
vehicle-model lifecycle code in the same application. It does **not** provide
a safe external hook contract by itself:

1. The native client build applies hidden symbol visibility. An AML module
   cannot assume that `RegisterRPCs`, `CNetGame`, or other C++ implementation
   details are discoverable through `dlsym`.
2. The address and lifetime of the live `CNetGame` / `RakClientInterface`
   objects have not been established as a stable public interface.
3. The client tick that owns vehicle/model mutation has not yet been wired to
   the portable lifecycle controller.
4. The application's actual installed APK and loaded `libGTASA.so` binaries
   have not been fingerprinted. A branch name and source code are not a binary
   compatibility guarantee.
5. The game-thread, vehicle-pool, TXD pool, model-info, collision, and
   RenderWare contracts must be verified separately for 32-bit and 64-bit
   builds before any mutation is enabled.

## Required next implementation step

A maintainable integration should be made at the multiplayer-client source
boundary: add a narrow, versioned host interface that exposes (a) incoming
extension RPC dispatch, (b) outgoing RPC enqueueing, (c) worker-thread asset
completion, and (d) one game-thread lifecycle callback. The AML module can
then consume that interface after validating the client identity and ABI.

Until that host interface exists and is tested against the exact APK/library
builds, keep this candidate in diagnostic-only mode. Do not guess addresses,
scan for undocumented object pointers, or reuse Windows x86 layouts and
addresses on Android.

No source from the candidate repository is copied into open.mp here, and no
runtime test against that Android client has been performed.
