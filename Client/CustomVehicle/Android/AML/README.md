# Android AML bootstrap

This directory builds an Android Mod Loader (AML) plugin. It is separate from
the portable JNI multiplayer bridge in `Client/CustomVehicle/Android`.

## Supported AML build profiles

The pinned AML Plugin SDK documents these GTA: San Andreas targets:

| AML ABI | PSDK game target |
| --- | --- |
| `armeabi-v7a` (`AML32`) | GTA: SA v2.00 |
| `arm64-v8a` (`AML64`) | GTA: SA v2.10 (64-bit) |

The SAMP-Mobile source audit separately covers its `GTA-2.10` branch
(ARM32/ARM64) and `GTA-2.11` branch (ARM64 only). These are multiplayer-client
branch labels, not proof of compatibility with the PSDK game profiles. In
particular, no AML runtime compatibility claim is made for SAMP-Mobile
GTA-2.11. See [ANDROID_CLIENT_AUDIT.md](ANDROID_CLIENT_AUDIT.md).

The AML build intentionally excludes Android `x86` and `x86_64`: those ABIs
are useful for the portable JNI bridge, but are not AML game profiles
documented by the pinned plugin SDK. A successful compile is not evidence
that an unrelated game build or multiplayer client is compatible.

## Versioned multiplayer-host ABI v3

`include/custom_vehicle_android_host_api.h` defines a C-compatible host
interface at ABI version 3. It covers extension RPC registration, outgoing
RPC enqueueing, worker-thread asset downloads, a game-thread callback, and
explicit client/game identity. RPC callbacks can pass through, consume, replace,
or reject an incoming packet. The host supplies a writable replacement buffer
and must forward the replacement bytes to the stock RPC handler only when the
callback returns `REPLACE_PAYLOAD`.

The identity includes the application ID, client version, pointer size,
`libGTASA.so` library name, and a 64-character lowercase SHA-256 build
fingerprint. The host API uses fixed-width integers, opaque registration
handles, caller-sized structures, and documented buffer lifetimes. Incoming
RPC payloads are borrowed for the duration of the callback; replacement bytes
are written into a host-owned buffer and must not exceed its capacity. For
RPC 164, the host must provide at least 63 writable bytes because the shared
adapter rewrites the custom model ID to its compatible base vehicle ID. The
host must reject input or replacement-buffer sizes above 1 MiB, validate the
reported output length, and treat unknown callback actions as rejection. The
callback must not retain input or output pointers.

The host must copy outgoing RPC payloads and download URLs before returning.
Download completion is exactly once, and callback asset bytes are borrowed
only until the callback returns. A successful unregister is a drain barrier:
no new callback starts and all in-flight callbacks have returned before it
succeeds.

ABI v3 supersedes the earlier draft ABIs v1 and v2 because the RPC callback
signature changed. Hosts must implement the v3 structure and replacement-buffer
contract; ABI v1/v2 providers are rejected.

## Current behavior: diagnostics-only host probe

The AML plugin checks that AML reports `libGTASA.so` as loaded. It then uses
`RTLD_NOLOAD` to inspect an already-loaded `libsamp.so`; it does not load a
multiplayer host by itself. It resolves only the explicit C symbol
`custom_vehicle_android_get_host_api` from that library and validates the
returned ABI version, structure size, required capability bits, function
pointers, application ID, pointer size, game-library name, and SHA-256 string
format.

The probe does **not** search unrelated libraries through `RTLD_DEFAULT`.
It does not register RPC handlers or a game-thread callback. Even a
structurally valid ABI is not enough to enable native work: no exact Android
`libGTASA.so` fingerprint has been allowlisted. The plugin performs no game
hooks, no native model registration, no game-memory reads/writes, and no
vehicle mutation.

The two audited SAMP-Mobile branches do not currently export this host API.
Until a concrete client implements ABI v3 and its exact installed APK/library
fingerprints are verified, the AML plugin remains diagnostics-only.

## APK fingerprint auditor

`tools/audit_android_apk.py` reads APK and split-APK files directly as ZIP
archives. It parses each binary `AndroidManifest.xml` and reports the
application ID, version name, version code, and split name. Package and
version metadata are cross-checked across the base APK and every supplied
split APK. It also reports SHA-256 hashes and file sizes for packaged
`libGTASA.so` and `libsamp.so`, checks ELF class, machine type, and
endianness against each Android ABI directory, and detects conflicting
library copies across split APKs. The JSON report uses schema version 3.

Run it from the repository root, passing every APK that forms one installed
client package:

```sh
python3 Client/CustomVehicle/Android/AML/tools/audit_android_apk.py \
  path/to/base.apk \
  path/to/split_config.arm64_v8a.apk \
  > android-apk-audit.json
```

The report is local evidence for later review. It does not extract, execute,
or modify APK contents. Manifest fields are package-supplied metadata, not
publisher authentication: this tool does not verify APK signing certificates
or prove that a package was published by a particular developer. A matching
ELF ABI and a SHA-256 hash do not prove that native offsets, object layouts,
RenderWare behavior, or multiplayer integration are compatible. Do not add a
hash to the runtime allowlist solely because the audit command succeeds.
Do not commit or upload proprietary APK files to this repository.

CI runs synthetic binary-manifest, split-identity, APK/ELF fingerprint, and
host ABI tests before building the AML plugin. Fixtures are generated in
temporary directories; CI does not need real game APKs. The tests exercise
the binary XML parser without using any proprietary manifest or library.

## Build locally

Requirements: Android NDK r30 or compatible, and the AML / AML PSDK source
trees. The GitHub Actions workflow checks out pinned revisions so the build
is repeatable.

Set the following environment variables to the roots of the two source trees:

- `AML_ROOT`: checkout of `RusJJ/AndroidModLoader` (contains
  `mod/amlmod.h`);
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

CI compiles and executes the Python APK fingerprint auditor tests and
`tests/host_api_probe_check.cpp`, and compiles the C compatibility probe.
The host API tests cover ABI v3 structures, all four RPC dispositions, the
63-byte RPC 164 replacement buffer contract, and fail-closed cases including
unsupported versions, missing capabilities or function pointers, wrong
application/library identity, pointer-size mismatches, and malformed SHA-256
values. These host-run tests use synthetic APK/ELF fixtures and a synthetic API
table only; they do not open a multiplayer library or invoke any host callback.
The Android NDK matrix then builds the plugin for AML32 and AML64.

## Next required milestones

The next host-side work belongs in a concrete SAMP-Mobile source build.
The audited RPC 164 insertion point and its exact 63-byte payload contract are
documented in [HOST_ABI_V3_INTEGRATION.md](HOST_ABI_V3_INTEGRATION.md).

1. Export ABI v3 from `libsamp.so` with explicit default visibility and a
   stable host-context lifetime.
2. Add the dispatcher immediately before the stock RPC callback in
   `RakPeer::HandleRPCPacket()`; preserve the original handler for
   PASS_THROUGH and valid REPLACE_PAYLOAD results.
3. Implement outgoing RPC queueing and a positively verified game-thread
   callback. Guarantee that unregister drains in-flight callbacks.
4. Fingerprint the actual installed APK/native libraries and add an explicit
   allowlist for the exact application, client version, ABI, and game build.
5. Audit Android model-info, TXD, collision, RenderWare, streaming, and
   vehicle-pool layouts separately for every supported binary.

Until those steps are complete, do not register callbacks or enable native
model operations. Unknown builds must remain unsupported rather than
receiving guessed offsets or layouts.

The PC native renderer remains a separate GTA SA 1.0 US Windows x86 profile.
No Android runtime compatibility is implied by shared-core or AML build
success.
