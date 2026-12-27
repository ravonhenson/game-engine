# Engine review before Milestone 8

Reviewed `dfabdda` and the local test targets on 27 December 2026 while the EC2 study was running. Findings, reproductions and line numbers below refer to that revision.

**Milestone 7.5 follow-up.** The [delivery window](../games/siege/replication.cpp) now enforces the same deadline through the final drain. The [path checks](../tests/trace_paths.py), [send failure fixtures](../tests/send_failure.py) and [scoring regressions](../tests/udp_baseline.py) cover the other four findings. The [one-player launcher](NETWORKING.md#one-player-with-headless-bots) separates the viewer from replay-driven load generation. Original EC2 captures still describe `dfabdda`.

**Keep the ECS, simulation and renderer boundaries. Prioritize UDP delivery accounting and the separation of the playable client from the load generator.** These are the areas where the next experiments could change what a successful run means.

## Findings

### High — ACK validity depends on match length

The [server](../apps/network/siege_server.cpp#L228) checks whether an ACK matches the tick currently occupying a ring slot. The [three slots](../apps/network/siege_server.cpp#L170) expire through reuse during play. The last three frames stay in the ring throughout the drain. The [recovery contract](NETWORKING.md#recovery-and-convergence) gives a tick two repairs and one final ACK interval, or 50 ms at 60 Hz.

In a one-player loopback test, I acknowledged every other tick immediately and sent tick 1's ACK 70 ms after its cutoff. A three-tick match succeeded with 3/3 ACKs. A four-tick match rejected the same late ACK and failed with 3/4. Separately, a one-tick match accepted ACKs sent 151–300 µs after the final cutoff. [The UDP wait](../networking/udp.cpp#L102) rounds up to milliseconds and can return a datagram read after its deadline.

**Fix before comparing recovery policies.** Check the server receipt timestamp against `cutoff(session, ack.tick + retries + 1)` as well as the slot and owner. Reject arrivals at or after expiry. Test just before, at and after expiry with a controllable clock, including the end of a match. Keep the input path's existing per-command cutoff check. Current archives lack per-ACK timestamps, so the frequency of this edge case in the EC2 runs is unknown.

### High — Offline capture can destroy its input replay

[Offline argument validation](../apps/battlefield/main.cpp#L76) permits the recording and capture to name the same file. The viewer loads the entire recording, then [writes the capture](../apps/battlefield/main.cpp#L126). I reproduced a successful exit that replaced a three-tick BREACH1 recording with a 1600 × 900 PNG.

**Fix before recording portfolio footage.** Validate inputs and outputs before opening a window or writing files. Share a path check with the live viewer and network CLIs. Cover identical names, relative aliases, symlinks and existing hard links. Assert that rejecting an alias preserves the original bytes.

### High — A temporary UDP send failure ends the match and loses the trace

[SocketSet::send](../networking/udp.cpp#L89) uses nonblocking sends and retries interrupted calls. A full buffer raises an exception. The [fanout loop](../apps/network/siege_server.cpp#L236) unwinds past [trace export](../apps/network/siege_server.cpp#L253). All 44 failed trials in the initial 66 default-buffer measurements ended with a send error and no complete server trace. The first long 144-player trial also failed this way. The six short passes at 144 cannot establish sustained capacity.

**First change after freezing 7b.** Preserve strict failure. Record the last completed tick, failed tick, initial send or repair, recipient, fragment, error, effective buffer sizes and completed samples. Expose a distinct temporary send result from transport. Let the server decide how much time it can spend retrying. Test failure mid-fanout and during a repair. Never score partial dispatch as complete. Evaluate bounded retries or pacing separately so their time remains visible.

### Medium — The two sweep paths enforce different correctness rules

The [legacy sweep](../tools/dispatch_sweep.py#L45) starts a server using only roster size and duration. The [host study](../tools/host_study.py#L50) passes the recording, enabling direct comparison of every sealed command batch. With 32 players, 60 ticks and seed 2026, I changed player 25's tick 51 command from code 6 to neutral code 4 in the worker copy. Collision resolution left every state checksum unchanged. The legacy sweep passed. The replay-aware server rejected one different batch despite all 1,920 ACKs.

**Use one strict scoring path.** Pass the original replay to the legacy server and reuse the baseline checks. Label interactive runs with manual input separately. The 7b runner already uses replay comparison.

### Medium — An inconsistent archive can render as a pass

[Capture validation](../tools/baseline.py#L64) compares worker samples to receipt summaries. [Archive validation](../tools/baseline_report.py#L28) checks their lengths and recomputes the server score, leaving the worker summaries unchecked against their samples. In an in-memory copy of a passing trial I changed a measured `whole_us` value to −1, which means a missing receipt. The report reader still returned a pass. The original files were untouched.

**Share worker validation between import and reporting.** Recompute missing receipts, send percentiles and late batches from the stored samples. Test a contradictory archive alongside the existing truncated-matrix test. I found no missing-receipt flag or send-p99 discrepancies in the 71 worker records checked during this review.

## Architecture decisions

| Area | Recommendation |
| --- | --- |
| ECS and simulation | Keep the world-local entity pool, chunk storage and game-owned stable IDs. [Siege](../games/siege/world.cpp#L37) explicitly resolves collision priority by ID. Preserve that order when testing parallel work. |
| History and prediction | Keep immutable snapshots and bounded [tick history](../engine/simulation/include/engine/tick_history.h). Historical position queries work today. A future server restore needs the mutable world, collision occupancy and game-specific state reconstructed and verified by replay. |
| Networking | Keep sockets in `networking/` and Siege's wire schema in `games/siege/`. Extract server delivery and expiry decisions from the executable into a testable Siege library. Keep workload injection, trace verification and process reporting in the benchmark application. |
| Playable client | [The viewer's worker](../apps/network/client.cpp#L300) requires the whole roster, preloads commands and receipts, and runs a second world to verify steering. Before Milestone 9, separate one player's input, snapshot assembly and ACKs from the replay verifier. Prove that one interactive endpoint can join a roster driven by a separate headless generator. |
| Renderer | Retain the headless scene representation and Vulkan modules. For Milestone 8, complement [visibility counts](../tools/profile_battlefield.py#L45) with a matched-camera image or visible-ID comparison. Equal counts can hide a different set of visible soldiers. |

## First controlled comparison

The [encoder](../games/siege/protocol.cpp#L87) already shares one encoded snapshot across recipients. A direct probe of the Release encoder gave the following first-pass costs before deliberate loss or repairs.

| Players | Fragments per recipient | Datagrams per tick | UDP payload bytes per tick |
| ---: | ---: | ---: | ---: |
| 144 | 1 | 144 | 170,784 |
| 145 | 2 | 290 | 178,060 |
| 160 | 2 | 320 | 215,680 |
| 288 | 2 | 576 | 683,136 |
| 289 | 3 | 867 | 697,646 |

The extra player at 145 raises bytes by 4.3% while more than doubling send calls. The EC2 sweep jumped from 144 to 160. Add 145 as a control, then hold N and packet contents fixed when comparing send strategies. Keep the hardware, buffers, workload, delivery requirements and clock checks identical. The packet count alone cannot establish the cause of the failures.

## Verification

Fresh builds on the Apple M5 passed 30/30 graphics-enabled Release tests including Vulkan and loopback, 23/23 headless tests under AddressSanitizer and UndefinedBehaviorSanitizer, and 9/9 standalone tests with Siege and graphics disabled. These suites overlap. The focused reproductions above used separate disposable fixtures under `build/review-7b/`. No cloud resources or active captures were modified.
