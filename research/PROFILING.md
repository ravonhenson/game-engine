# Playground frame baseline

Run from the repository root on macOS with Metal access, Python 3.9+ and the Vulkan SDK. Keep the window visible and at its original size. Avoid other GPU workloads during a comparison.

```sh
cmake -S . -B build/release -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_GRAPHICS=ON
cmake --build build/release -j
ctest --test-dir build/release --output-on-failure
python3 tools/profile_playground.py
```

The runner writes `build/release/profile.json` and four numbered JSONL traces in the build directory. Use `--output path.json` to archive a summary. The [milestone 2 report](results/orrery-m2.json) includes the compiler, platform, GPU and driver, executable digest, framebuffer size, draw count, per-run diagnostics, allocation counts and pooled percentiles.

## Workload and interpretation

The runner launches the same Release executable in baseline, profile, profile, baseline order. Each launch renders a stationary camera and a deterministic 1/60-second animation step, ignores movement input, discards 60 warm-up frames and measures 240 frames. The current runner drains the last profiling results after the measured frames without submitting extra work. A skipped submission or changed framebuffer dimensions invalidates the run. The validation layer and FIFO presentation remain enabled.

- **Frame** measures elapsed monotonic time from polling events through return from rendering. It includes waits. It does not measure screen scanout, simulation latency or network latency.
- **CPU scopes** time the frame slot wait (the historical `fence_ms` field), image acquisition, command recording, queue submission and presentation calls. These are wall times and can include blocking inside a driver. Unmeasured host work includes updating animation and camera data.
- **GPU** measures work between top and bottom pipeline timestamps. Readback happens when a frame slot is reused or explicitly drained. The runner matches each result to the originating submission ID. Devices reporting zero valid timestamp bits omit GPU percentiles. CPU and GPU timings can overlap.
- **Allocation counters** cover explicit Vulkan device memory allocated for engine buffers and images, including temporary staging buffers. They exclude driver internals, swapchain-owned storage and general CPU heap allocations. The loop count includes warm-up.
- **Percentiles** use nearest rank on pooled samples as well as each run independently. The runner compares mean frame time with internal CPU scopes and GPU queries on versus off. Both modes retain the outer clock, validation, submission and allocation counters. Raw baseline scope fields are disabled placeholders, so the report excludes them.

## Initial observation

On the Apple M5 at 2200×1440 with 90 draws, pooled baseline P99 was 8.789 ms. Profiled P99 was 8.871 ms and GPU P99 was 2.099 ms. No new tracked device allocations occurred in the loop. Mean wall time changed by −0.00062 ms, too small to distinguish from pacing and noise. One profiled run reached 12.477 ms P99 while the other reached 8.832 ms. FIFO can hide instrumentation costs and short runs are sensitive to outliers. Use longer, repeated runs with a CPU-bound workload before budgeting profiler overhead.

The 25 ms siege research target applies to a multiplayer latency interval still to be specified. This graphics baseline cannot establish player capacity.
