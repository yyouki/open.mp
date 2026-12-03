# Android ABI v3 host integration components

This directory contains reusable, platform-neutral C++17 components for a
concrete Android multiplayer client to implement the ABI v3 contract.

- `include/custom_vehicle_android_rpc_dispatch.hpp`: validates incoming RPC
  actions and preserves unrelated stock traffic.
- `include/custom_vehicle_android_host_provider.hpp` and
  `src/android_host_provider.cpp`: implements the versioned host function
  table, registration handles, callback drain barriers, outgoing RPC copy
  semantics, download completion/cancellation, identity validation, and the
  exported `custom_vehicle_android_get_host_api` entry point.
- `tests/`: focused tests for packet policy, provider lifecycle, and callback
  quiescence.

The host-provider backend contract, lifecycle ordering, identity gate, and
remaining client-specific work are documented in
[PROVIDER_INTEGRATION.md](PROVIDER_INTEGRATION.md).

## Build and test

Configure, build, and run the host-provider and dispatcher tests:

```sh
cmake -S Client/CustomVehicle/Android/Host -B build/custom-vehicle-android-host \
  -DCUSTOM_VEHICLE_ANDROID_HOST_BUILD_TESTS=ON
cmake --build build/custom-vehicle-android-host --config Release
ctest --test-dir build/custom-vehicle-android-host --build-config Release --output-on-failure
```

These tests exercise the portable provider contract. They do not replace
integration testing inside an actual Android multiplayer client.
