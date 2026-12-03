# Android ABI v3 host RPC dispatcher

This directory contains a platform-neutral C++17 reference dispatcher for the
Android host ABI v3 callback contract.

It is intended for a multiplayer client that has already identified and
verified its incoming RakNet pre-handler dispatch point. The host calls
`dispatchIncomingRpc()` with the numeric RPC ID, exact bit count, registered
ABI v3 callback, and a caller-owned replacement buffer.

## Dispatch behavior

- Unrelated RPC IDs are forwarded unchanged without invoking the callback.
- RPC 164 is accepted only as exactly 504 bits (63 bytes). Replacement output
  must also be exactly 63 bytes.
- Extension RPCs 220-227 must be byte-aligned and no larger than the ABI's
  1 MiB RPC limit.
- `PASS_THROUGH` forwards the original borrowed payload.
- `CONSUME` and `REJECT` suppress the stock handler.
- `REPLACE_PAYLOAD` forwards the replacement buffer and computes its exact
  bit count from the replacement byte length.
- Unknown actions, non-zero replacement sizes for non-replacement actions,
  overlapping buffers, invalid capacities, malformed RPC 164 payloads, and
  oversized payloads are rejected.

For either forward disposition, the client must invoke the original stock
handler with the returned payload pointer and bit count. Keep the supplied
replacement buffer alive until that stock handler returns. The helper never
replaces or unregisters a stock RPC handler itself.

## Important boundary

This helper is not a SAMP-Mobile patch, does not export
`custom_vehicle_android_get_host_api`, and does not install a RakNet hook.
It does not identify a game thread, load DFF/TXD files, register native models,
or validate an installed APK. The concrete client must embed this dispatcher
at its audited `RakPeer::HandleRPCPacket()` pre-handler seam, implement every
ABI v3 host function, verify callback thread/lifetime rules, and allowlist the
exact application/client/game binary before native operations are enabled.

## Test

Configure, build, and run the focused host-dispatch tests:

```sh
cmake -S Client/CustomVehicle/Android/Host -B build/custom-vehicle-android-host
cmake --build build/custom-vehicle-android-host --config Release
ctest --test-dir build/custom-vehicle-android-host --build-config Release --output-on-failure
```
