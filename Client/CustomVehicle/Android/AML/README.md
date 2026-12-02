# Android AML bootstrap

This directory builds a real Android Mod Loader (AML) plugin. It is separate
from the JNI multiplayer bridge in `Client/CustomVehicle/Android`.

## Supported build profiles

The pinned AML Plugin SDK currently documents these GTA: San Andreas targets:

| AML ABI | PSDK game target |
| --- | --- |
| `armeabi-v7a` (`AML32`) | GTA: SA v2.00 |
| `arm64-v8a` (`AML64`) | GTA: SA v2.10 (64-bit) |

The separate SAMP-Mobile source audit covers its `GTA-2.10` branch
(ARM32/ARM64) and `GTA-2.11` branch (ARM64 only). Those branch labels are
multiplayer-client labels, not proof of compatibility with the PSDK's GTA game
profiles. In particular, no AML compatibility claim is made for SAMP-Mobile
GTA-2.11. See [ANDROID_CLIENT_AUDIT.md](ANDROID_CLIENT_AUDIT.md).

The build intentionally excludes Android `x86` and `x86_64`: those ABIs are
useful for the portable JNI bridge, but are not AML game profiles documented
by the current plugin SDK. A successful compile for an ABI is not evidence
that an unrelated game build or multiplayer client is compatible.

## Versioned multiplayer-host ABI contract

`include/custom_vehicle_android_host_api.h` defines a C-compatible, versioned
interface for an Android multiplayer client to expose to an AML plugin. It
covers extension RPC observation, outgoing RPC enqueueing, worker-thread asset
completion, a recurring game-thread callback, and explicit client/game identity
with capability flags. The ABI uses fixed-width integers, opaque handles,
caller-provided structure sizes, and borrowed-buffer lifetime rules. Host
functions return zero for success and a documented negative status otherwise.
Identity strings are fixed-size, null-terminated values; `game_build_id` must
identify the exact supported game-library build. Registration handles are
opaque. A successful unregister guarantees that no later callback for that
handle will run. Download requests are asynchronous and complete exactly once;
the callback receives borrowed bytes that must be copied before it returns.
The C header is compiled as both C and C++ for the two supported ARM profiles.

This is a contract only. The AML bootstrap does not resolve or call
`custom_vehicle_android_get_host_api`, and the reviewed SAMP-Mobile source does
not yet export it. Until the exact host client implements the export and its
lifecycle guarantees, the plugin remains diagnostics-only.

## Current behavior: diagnostics only

The plugin uses the AML load callbacks and checks, through AML's public
`GetLib("libGTASA.so")` interface, whether the expected game library is
present. It performs no memory reads or writes, does not resolve game
functions, installs no hooks, registers no models, and changes no vehicles.

This bootstrap is not a custom vehicle implementation yet. It does not
provide:

- an incoming/outgoing RakNet RPC hook for any SA-MP/open.mp Android client;
- a multiplayer-client identity/version check;
- a game-thread work scheduler;
- DFF/TXD registration or a RenderWare loader;
- vehicle model-info registration, construction, collision, or rendering.

The JNI bridge elsewhere in this directory remains a host integration layer.
It requires a multiplayer host to supply RPC hooks, downloading, scheduling,
and the game-specific model loader. An AML plugin loading into standalone GTA
SA does not automatically gain those multiplayer integration points.

## Build locally

Requirements: Android NDK r30 or compatible, and the AML / AML PSDK source
trees. The CI workflow checks out pinned revisions so the build is repeatable.

Set the following environment variables to the roots of the two source trees:

- `AML_ROOT`: checkout of `RusJJ/AndroidModLoader` (contains `mod/amlmod.h`);
- `AML_PSDK_ROOT`: checkout of `AndroidModLoader/aml-psdk` (contains
  `aml-psdk/game_sa/plugin.h`).

From the repository root, build one supported ABI at a time:

```sh
"$ANDROID_NDK_HOME/ndk-build" \
  NDK_PROJECT_PATH="$PWD/Client/CustomVehicle/Android/AML" \
  APP_BUILD_SCRIPT="$PWD/Client/CustomVehicle/Android/AML/Android.mk" \
  NDK_APPLICATION_MK="$PWD/Client/CustomVehicle/Android/AML/Application.mk" \
  AML_ROOT="$AML_ROOT" \
  AML_PSDK_ROOT="$AML_PSDK_ROOT" \
  APP_ABI=arm64-v8a \
  APP_PLATFORM=android-24 \
  NDK_LIBS_OUT="$PWD/dist/aml-libs" \
  -j2
```

The output is
`dist/aml-libs/arm64-v8a/libcustom_vehicle_aml.so`. Use
`APP_ABI=armeabi-v7a` for the 32-bit target.

CI also compiles and executes
`tests/host_api_probe_check.cpp` with the host C++ compiler before the ARM
plugin builds. The test covers valid ABI v2 data and fail-closed cases such as
wrong versions, missing callbacks/capabilities, wrong application/library,
pointer-size mismatches, and malformed SHA-256 values.

## Next required milestones

The next host-side work belongs in a concrete SAMP-Mobile source build:

1. Export ABI v2 from `libsamp.so` with explicit default visibility and a
   stable host-context lifetime.
2. Implement RPC dispatch and outgoing RPC queueing at the existing RakNet
   boundary without replacing stock handlers.
3. Provide a game-thread callback and guarantee that unregister drains
   in-flight work.
4. Fingerprint the actual installed APK/native libraries and add an explicit
   allowlist for the exact application, client version, ABI, and game build.
5. Audit Android model-info, TXD, collision, RenderWare, and vehicle-pool
   layouts separately for each supported binary.

Until then, do not register callbacks or enable native model operations.
Unknown builds must remain unsupported rather than receiving guessed offsets
or layouts.

The PC native renderer remains a separate GTA SA 1.0 US Windows x86 profile.
No Android runtime compatibility is implied by the shared-core cross-builds.
