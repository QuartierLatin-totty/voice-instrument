# Voice Instrument — Phase 0 foundation

This repository contains a portable C++20 test foundation for the Windows-first Voice Instrument. It is **not** yet a Windows audio application: no device backend, microphone capture, virtual-cable routing, or measured audio latency is implemented here.

## Current status

- `voice_rt` is a header-only foundation for fixed-capacity SPSC queues, latest-value parameter targets, prepared RenderPlan ownership, and a callback-facing engine seam.
- `voice_rt_tests` exercises queue ordering/capacity, atomic parameter validation, callback span/silence behavior, plan publication/retirement/reclamation, and concurrent lifecycle stress.
- The portable tests run on Linux. They do not validate WASAPI, ASIO, device clocks, MMCSS, virtual microphone routing, or Windows audio timing.
- The callback view currently represents capture and output buffers together. Independent Windows endpoint callbacks require the separate-endpoint design recorded as an open architecture issue in `docs/PHASE0_PLAN_AND_ENVIRONMENT.md`. Do not use this seam as evidence that independent endpoint timing is solved.

## Build and test (Make)

Requirements: a C++20 compiler, GNU Make, and a threading library.

```sh
make clean
make test
```

The default build uses `-O2 -Wall -Wextra -Wpedantic -Wconversion -Wshadow`. The executable is written to `build/voice_rt_tests`.

## CMake

A `CMakeLists.txt` is provided for environments with CMake 3.20 or later:

```sh
cmake -S . -B build-cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-cmake --config Release
ctest --test-dir build-cmake --output-on-failure
```

CMake was not installed in the implementation environment at the time of this checkpoint, so this path has not yet been verified here.

## Windows validation prerequisites

The Windows Phase 0 backend work requires a Windows 10/11 machine with MSVC and Windows SDK, physical audio endpoints, an existing virtual audio cable, and at least one headphone output. ASIO comparison additionally requires an appropriate device/driver and SDK/license review. Record OS build, device/driver versions, negotiated rates/periods, and measured loopback results; do not infer Windows behavior from the Linux tests.

See `docs/PHASE0_PLAN_AND_ENVIRONMENT.md` for the inspection record, task gates, and open endpoint-callback issue.
