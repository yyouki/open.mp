# GTA-2.11 runtime thread probe (diagnostics only)

Pinned SAMP-Mobile source revision:

`0a805d4c3d1adbc0baccd02125901f9987cb1ab1`

Patch set:

- `0001-runtime-thread-probe.patch` — bounded runtime thread-ID logging.
- `0002-fix-player-tab-list-include-case.patch` — fixes the exact-case header include required by Linux case-sensitive builds.

## Purpose

The first patch adds bounded diagnostic log entries to an instrumented
GTA-2.11 client. It does not register extension RPCs, change packet payloads,
load vehicle assets, hook model/RenderWare APIs, or enable the Android host ABI.

It records Linux thread IDs (`gettid()`) at:

- the Render2d frame hook (first frame and every 300 frames);
- the SAMP start callback;
- `CNetGame::Process()` (first tick and every 300 ticks);
- stock/registered RPC callback dispatch for RPC 164 and RPC IDs 220-227;
- the beginning of `CNetGame` destruction.

The second patch changes the include in `gui.h` to match the tracked file name
`samp_widgets/playertablist.h`. The original include used different
capitalization, which fails on Linux case-sensitive filesystems. This is a
build-portability fix only; it does not alter vehicle or networking behavior.

## Apply

Apply the patches only to a fork/worktree at the pinned revision. Do not apply
them to GTA-2.10 or a different SAMP-Mobile revision without re-auditing them.

The patches are stored in this open.mp repository, not at the root of the
SAMP-Mobile checkout. From the SAMP-Mobile worktree, set `OPENMP_REPO` to the
local path of your `yyouki/open.mp` checkout, then run:

```sh
OPENMP_REPO=/path/to/open.mp
PATCH_DIR="$OPENMP_REPO/Client/CustomVehicle/Android/SAMP-Mobile-Patches/GTA-2.11"

git checkout --detach 0a805d4c3d1adbc0baccd02125901f9987cb1ab1
for PATCH in "$PATCH_DIR"/000*.patch; do
    test -f "$PATCH"
    git apply --check "$PATCH"
    git apply "$PATCH"
done
```

## Automated diagnostic APK build

The workflow
[`Custom vehicle GTA-2.11 diagnostic APK`](../../../../.github/workflows/custom-vehicle-gta211-diagnostic-apk.yml)
checks out the pinned source revision, applies both patches in numeric order,
builds the debug ARM64 APK, verifies that ARM64 native libraries are packaged,
and uploads the APK plus a SHA-256 build manifest as a GitHub Actions artifact.

Run it manually with **Actions → Custom vehicle GTA-2.11 diagnostic APK →
Run workflow**, or let it run when the patch/workflow files change. The
artifact is named `gta211-diagnostic-apk-arm64` and is retained for seven days.

This is a debug APK for instrumentation on a test device, not a production
client or a Play Store release. It is built from the pinned SAMP-Mobile source
without committing changes to the upstream `kuzia15/SAMP-Mobile` repository.

## Runtime log collection

Install the debug APK on a test device, connect to a test server, and collect
Android logs:

```sh
adb logcat -c
adb logcat -s AXL
```

Filter the captured output for `CV_THREAD_PROBE`. Compare the `tid=` values
for:

- `phase=render2d`
- `phase=netgame_process`
- `phase=rpc_callback`

For callbacks reached synchronously through the audited path, the IDs should
match. A mismatch or missing phase needs investigation; it is not safe to
enable model mutation based only on source-level call paths.

RPC 164 is the immediate useful stock-handler probe. RPC 220-227 will only
appear after those extension handlers are registered in the client; the probe
patch does not add that registration.

Capture logs during menu startup, server connect, vehicle stream-in, disconnect,
pause, and resume. Include the APK version, ABI, and SHA-256 of the installed
`libGTASA.so` and `libsamp.so` alongside the logs.

## Safety boundary

These are temporary changes for a development build. They are not a
production integration and do not validate callback drain behavior, APK
identity, ABI layouts, vehicle-model loading, collision, TXD, or rendering.
Keep AML in diagnostics-only mode until those checks are completed.
