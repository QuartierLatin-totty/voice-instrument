# Phase 0 — inspection record, implementation plan, and open issue

Status: **in progress**. This is a checkpoint, not a Phase 0 completion report.

## Inspection record

Repository path at inspection: `/home/user/voice-instrument-phase0`.

The directory was not a Git working tree (`git status` reported that no repository exists). No history or remote was available to identify an upstream baseline.

### Available environment

| Item | Observed | Evidence / impact |
|---|---|---|
| OS | Linux x86_64, kernel reported as `6.1.158+` | Not the target Windows environment. |
| C++ compiler | GCC 14.2.0, target `x86_64-linux-gnu` | Builds the portable C++20 tests. Does not establish MSVC compatibility. |
| Build tool | GNU Make 4.4.1 | Current Make build works. |
| CMake | Not installed | The supplied CMake configuration cannot be exercised here. |
| Clang / MSVC / Windows SDK | Not found | Windows build and WASAPI/ASIO implementation cannot be validated here. |
| Audio development headers / devices | No ALSA headers detected; `/dev/snd` unavailable | No local capture/render hardware path. |
| Existing dependencies | No PortAudio/Pulse/JACK/ALSA development setup detected in inspected include paths | No backend comparison or audio-device prototype possible in this environment. |
| CPU report | `nproc` reported 2; Intel Xeon Processor @ 2.60 GHz | Shared/containerized environment; unsuitable as the reference gaming PC. |
| Version control | `git` command exists, but directory is not initialized as a repository | Create a project baseline/commit history before sustained multi-step development. |

No network access is assumed for installing missing compilers, SDKs, libraries, or tools.

## Existing project contents

- `include/voice_rt/spsc_queue.hpp`: fixed-capacity, power-of-two SPSC ring of trivially-copyable values with lock-free 32-bit index atomics required at compile time.
- `include/voice_rt/parameter_store.hpp`: fixed atomic float-bit target store; one serialized control writer and audio reader.
- `include/voice_rt/render_plan.hpp`: minimal prepare/process/generation contract.
- `include/voice_rt/plan_lifecycle.hpp`: fixed plan slots; control-side prepare/publish/reclaim; audio-side adopt/process/retire; quiescent shutdown.
- `include/voice_rt/audio_backend.hpp`: interface types and lifecycle contract only; no concrete backend.
- `include/voice_rt/audio_engine.hpp`: callback-facing processing adapter and current combined capture/output block view.
- `tests/voice_rt_tests.cpp`: queue, parameter, callback, plan lifecycle, and concurrent stress tests.
- `Makefile`, `CMakeLists.txt`: build configuration.

## Baseline evidence (this environment only)

After the callback-span safety test was added:

- `make clean && make test`: passed.
- AddressSanitizer + UndefinedBehaviorSanitizer test binary: passed with leak detection and halt-on-error enabled.
- ThreadSanitizer test binary: passed with halt-on-error enabled.
- Existing concurrent tests transfer 1,000,000 queue records and publish/reclaim 10,000 plans; these are correctness stress tests, **not** audio-performance measurements.
- No Windows audio device tests, callback timing distributions, XRUN results, loopback latency, or clock-drift measurements have been run. No such results are claimed.

## Phase 0 work breakdown and gates

### Task 0.1 — reproducible project baseline

Deliver: documented source tree and build instructions; identify compiler/OS/dependencies; establish source control and clean build on Windows and portable host.

Gate: clean checkout builds and tests with a recorded toolchain; no generated binary is needed in source package.

### Task 0.2 — portable RT foundation

Deliver: bounded queue and parameter tests; callback behavior for valid/malformed blocks; RenderPlan ownership tests covering publication, adoption, retirement, reclamation, saturation, and shutdown; test-only allocation/lock instrumentation where practical.

Gate: callback-callable paths have no allocation, deallocation, blocking lock, I/O, logging, or exception path; queue/lifecycle ownership tests pass with evidence. Sanitizers are correctness tools, not timing tools.

### Task 0.3 — Windows backend feasibility

Deliver: enumerate devices; negotiate sample rate/channel layout/period; start, stop, disconnection, reconnection and failed-open tests; compare WASAPI Shared and Exclusive. Evaluate miniaudio as an adapter and direct WASAPI only against measured capability gaps. ASIO is optional and subject to SDK/license review.

Gate: one repeatable Windows capture-to-render mode is selected; negotiated values and recovery behavior recorded on named hardware.

### Task 0.4 — processed-mic and monitor routing

Deliver: physical microphone → engine → virtual-cable render sink → downstream application capture; independent headphone monitor route; each route can fail/recover independently where supported; no self-capture loop.

Gate: confirm supported application/device selections and quantify each output FIFO’s occupancy/drift during an extended run. Adaptive resampling is added only if measured drift requires it for the chosen topology.

### Task 0.5 — latency/stability benchmark

Deliver: 48 kHz 64/128/256-frame tests where supported; callback p50/p99/p99.9/p99.99/max; XRUN/underrun/overrun counters; CPU/memory; measured electrical/acoustic loopback; at least one-hour initial soak.

Gate: results include hardware, Windows build, driver, mode, actual format/period, graph, route, measurement method, and uncertainty. Targets are compared to evidence; no inferred “round-trip” claim from buffer arithmetic alone.

### Task 0.6 — Phase 0 report

Deliver: backend trade-off report, routing/recovery results, timing/latency evidence, unresolved risk register, deviations, and recommendation for Phase 0.5.

Gate: proceed only when the selected Windows path and endpoint callback model are understood enough to implement the RT engine around them.

## Open architecture issue requiring review before changing the I/O seam

### Observation

The current `AudioBlockView` combines microphone capture, processed-microphone render output, and headphone-monitor render output into one callback invocation and one frame count. This can be valid only when the backend guarantees one compatible callback/clock domain for all those buffers. The Phase 0 requirement explicitly includes independent endpoint callbacks and clock domains, which WASAPI/device configurations may expose.

### Impact

The current view cannot represent independently scheduled capture and render callbacks. It cannot measure per-endpoint FIFO occupancy, report independent underruns, or safely prove simultaneous mic → virtual cable + monitor behavior across unlike callback sizes. Treating it as a real multi-endpoint backend would give misleading confidence.

### Proposed minimal resolution (not yet adopted)

Use distinct endpoint callbacks and an explicit bounded bridge:

1. Capture callback is a sole producer into a fixed-capacity capture→engine SPSC block/frame ring.
2. One engine-processing owner consumes captured frames, processes the active prepared plan, and is the sole producer for separate processed-mic and monitor output SPSC rings.
3. Each render endpoint callback is the sole consumer of its own output ring and writes its own negotiated buffer. If data is unavailable, it emits bounded silence and increments an underrun counter; it never waits. If producer capacity is exhausted, engine records an overrun and applies a documented drop policy without blocking.
4. Record each FIFO’s fill level, high-water/low-water values, underrun/overrun counts, and timestamps. A ring decouples callback schedules but does not correct clock drift.
5. Phase 0 measures whether selected devices drift enough to require bounded adaptive sample-rate correction. Add that only if the chosen baseline otherwise fails its long-duration stability gate.

This adds bounded buffering and therefore latency; it is not a free abstraction. The ring frame capacity and target fill level must be selected by Phase 0 measurement, reported as engine-added delay, and tested at 64/128/256 callback periods. Alternatively, if a tested WASAPI/ASIO backend provides a genuinely synchronized duplex stream for the selected route, a single-callback fast path could be retained behind the backend adapter. The implementation must not assume that all devices do.

### Decision status

**Pending review.** No combined-callback interface replacement should be made until the owner accepts this correction or Phase 0 evidence establishes a synchronized duplex baseline that satisfies the routing requirement. Portable queue/ownership work can continue independently.

## Missing prerequisites for device validation

1. Windows 10/11 workstation or VM with actual audio-device passthrough (a VM without reliable low-latency device access is not a substitute for loopback acceptance).
2. MSVC toolchain and Windows SDK; CMake 3.20+ if the CMake route is desired.
3. Physical microphone/interface, processed-output sink via an existing virtual cable, and headphone output.
4. Identify the representative PC/interface and determine whether electrical loopback is possible; otherwise document acoustic setup/calibration.
5. Decide whether ASIO testing is in scope and secure appropriate vendor SDK/driver permissions and license review.
6. Confirm installer/device permissions for the selected virtual cable and downstream application compatibility matrix.

Until these are available, Windows I/O, routing, recovery, clock drift, MMCSS, callback timing, XRUN, and end-to-end latency tasks remain blocked—not passed.
