# GTA-2.11 runtime thread probe (diagnostics only)

Pinned SAMP-Mobile source revision:

`0a805d4c3d1adbc0baccd02125901f9987cb1ab1`

Patch file: `0001-runtime-thread-probe.patch`

## Purpose

This patch adds bounded diagnostic log entries to an instrumented GTA-2.11
client. It does not register extension RPCs, change packet payloads, load
vehicle assets, hook model/RenderWare APIs, or enable the Android host ABI.

It records Linux thread IDs (`gettid()`) at:

- the Render2d frame hook (first frame and every 300 frames);
- the SAMP start callback;
- `CNetGame::Process()` (first tick and every 300 ticks);
- stock/registered RPC callback dispatch for RPC 164 and RPC IDs 220-227;
- the beginning of `CNetGame` destruction.

The source already includes `main.h` at the relevant sites, and that header
includes `unistd.h`; the GTA-2.11 hook source also already uses `gettid()`.

## Apply

Apply only to a fork/worktree at the pinned revision. Do not apply this patch
to GTA-2.10 or a different SAMP-Mobile revision without re-auditing the hunks.

The patch is stored in this open.mp repository, not at the root of the
SAMP-Mobile checkout. From the SAMP-Mobile worktree, set `OPENMP_REPO` to the
local path of your `yyouki/open.mp` checkout, then run:

```sh
OPENMP_REPO=/path/to/open.mp
PATCH="$OPENMP_REPO/Client/CustomVehicle/Android/SAMP-Mobile-Patches/GTA-2.11/0001-runtime-thread-probe.patch"

git checkout --detach 0a805d4c3d1adbc0baccd02125901f9987cb1ab1
test -f "$PATCH"
git apply --check "$PATCH"
git apply "$PATCH"
```

Build a development APK from that fork, install it on a test device, then
collect Android logcat output and filter for `CV_THREAD_PROBE`.

## Expected interpretation

Compare the `tid=` values for:

- `phase=render2d`
- `phase=netgame_process`
- `phase=rpc_callback`

For callbacks reached synchronously through the audited path, the IDs should
match. A mismatch or missing phase needs investigation; it is not safe to
enable model mutation based only on source-level call paths.

RPC 164 is the immediate useful stock-handler probe. RPC 220-227 will only
appear after those extension handlers are registered in the client; this
patch does not add that registration.

Capture logs during menu startup, server connect, vehicle stream-in, disconnect,
pause, and resume. Include the APK version, ABI, and SHA-256 of the installed
`libGTASA.so` and `libsamp.so` alongside the logs.

## Safety boundary

This is temporary instrumentation for a development build. It is not a
production integration and does not validate callback drain behavior, APK
identity, ABI layouts, vehicle-model loading, collision, TXD, or rendering.
Keep AML in diagnostics-only mode until those checks are completed.
