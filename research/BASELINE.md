# Dense-scene baseline

**288 was the largest roster that passed every trial in the initial comparison.** Across six integrated runs, clients verified all 327,317,760 required remote updates at this count. The worst per-run dispatch p99 was 6.639 ms. With two workers, the integrated server also passed all three trials at 320. With one worker, one of three trials at 320 missed 2,728 commands despite a 12.999 ms dispatch p99.

The [follow-up with kernel counters](RECEIVE.md) found an intermittent failure at 288 and isolated receive-buffer loss on the Linux bridge. None of these short studies establishes a sustainable physical capacity limit.

**The first UDP send pass dominated server dispatch.** In the five valid integrated trials at 320 players, sending snapshots consumed 81% of dispatch time. The mean simulation and publication cost was 19 µs per tick. Long send and repair passes delayed input processing in the failed trials.

## Local results

These are headless loopback results for simulated clients on one Mac. Each row shows three independent trials. The percentile columns give the minimum and maximum **per-run** value in milliseconds, including invalid trials. The pass count also requires correctness. See the [main archive](results/baseline/loopback.jsonl) and [lower control](results/baseline/control.jsonl) for the underlying observations.

| Players | Workers | Integrated passes | Dispatch p50 | p95 | p99 | Missed inputs by run |
| ---: | ---: | ---: | ---: | ---: | ---: | --- |
| 288 | 1 | 3/3 | 4.719–4.816 | 5.436–5.662 | 5.836–6.040 | 0 / 0 / 0 |
| 288 | 2 | 3/3 | 4.828–4.979 | 5.566–5.716 | 5.923–6.639 | 0 / 0 / 0 |
| 320 | 1 | 2/3 | 5.337–5.544 | 5.904–6.719 | 6.362–12.999 | 0 / 2,728 / 0 |
| 320 | 2 | 3/3 | 5.427–5.774 | 5.987–6.354 | 6.287–7.443 | 0 / 0 / 0 |
| 336 | 1 | 2/3 | 5.435–5.477 | 5.995–6.496 | 6.244–10.180 | 2,351 / 0 / 0 |
| 336 | 2 | 2/3 | 5.529–5.736 | 6.220–6.302 | 6.500–9.843 | 1,617 / 0 / 0 |

All 18 integrated trials met the p99 target. Three failed correctness. The 288-player reference is the last count that fits in two fragments per snapshot. At 289 each snapshot requires a third datagram. The gap from 289 to 319 was untested in this experiment. The control changes both population and datagram count, so the results cannot isolate fragmentation as the cause.

The [earlier sweep](NETWORKING.md#dispatch-sweep) used different binaries and included live and longer trials. Its seven clean runs at 320 remain a historical observation. This experiment adds stage timestamps, command comparisons and worker instrumentation. Keep the results separate.

### What removing simulation changed

The isolated simulation p99 includes publication. Replication p99 includes input sealing and the full first send pass. Each cell lists the three runs in milliseconds.

| Players | Simulation only | Replication, one worker | Replication, two workers |
| ---: | --- | --- | --- |
| 288 | 0.093, 0.097, 0.092 | 5.897, 5.880, 5.711 (3/3) | 6.047, 5.916, 5.920 (3/3) |
| 320 | 0.096, 0.110, 0.093 | 6.598, 6.698, 6.355 (3/3) | 6.515, 10.007, 6.849 (2/3) |
| 336 | 0.122, 0.098, 0.087 | 77.121, 6.398, 6.229 (2/3) | 22.584, 6.450, 6.536 (2/3) |

All isolated simulation trials verified. The precomputed path still missed inputs. At 336, one replication trial spent 35.314 ms in the first send pass on tick 256, then 50.370 ms on tick 257. It missed all 336 commands on tick 258. The precomputed state stayed correct while the server missed 7,728 inputs over the run. Checking the final checksum alone would have concealed this failure.

### Where the time went

The table pools **valid integrated trials** across worker configurations. Each dispatch column is a mean in µs computed from individual ticks. CPU and peak memory cover the server process. Snapshot traffic includes retries.

| Players | Timed ticks | Cutoff to seal | Update | Encode | First sends | Server CPU | Peak KiB | UDP payload Mbit/s | Mean kB/s per client |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 288 | 3,600 | 1,292 | 21 | 10 | 3,501 | 30.1–33.1% | 5,296 | 327.9–328.1 | 142.4 |
| 320 | 3,000 | 1,023 | 19 | 10 | 4,474 | 35.6–38.7% | 5,776 | 409.0–411.4 | 160.0 |
| 336 | 2,400 | 974 | 21 | 12 | 4,605 | 37.0–39.3% | 5,232 | 450.0–450.5 | 167.5 |

At 288 players each tick requires 82,656 remote updates and 576 initial datagrams before the deliberate drops. At 320 it requires 102,080 updates and 960 datagrams. At 336 it requires 112,560 updates and 1,008 datagrams. About 94% of server CPU time in valid trials at these counts was system time. Average CPU use alone misses short stalls.

**The first observed failure was a missed input deadline after a long send or repair pass.** The server handles inputs, sends and repairs on one thread. At 336 with one worker in run 1, tick 65 dispatched in 7.174 ms. Its 1,350 repair packets took another 32.310 ms. By the time the server sealed tick 66 it was 22.820 ms behind schedule and lacked 335 commands. The worker had finished sending that batch 5.438 ms into its 33.333 ms lead. At 320 with one worker in run 2, tick 580 similarly spent 11.825 ms on dispatch and 27.388 ms on repairs before the first miss.

Early sends establish sender timing only. At 320 with one worker the server eventually read 1,768 of the 2,728 missed commands late. The trace cannot locate the remaining 960 or distinguish kernel queue pressure from process scheduling as the original trigger. A large repair pass can compound a stall because the server waits until the next receive loop to process queued ACKs. Compare the receive loop and repair scheduling under identical input and delivery requirements before changing the simulation.

### Generator headroom

No integrated input batch exhausted its 33.333 ms lead. At 320 and 336 one worker used 51.4–55.8% of a core. Two used 26.9–34.8% each. The slowest batch across those single-worker runs took 23.477 ms, compared with 7.126 ms for split workers. This shows local spare capacity for **sending inputs**. Receiving, verifying and acknowledging snapshots shares time with sending. At 336 the one-worker replication failure included a delayed fragment more than 50 ms overdue. Splitting the workers reduced average per-process CPU demand and still allowed failures. Independent hardware is needed to isolate the server from the shared host and kernel.

## Reproduce the experiment

Measured on 26 December 2026 with an Apple M5, 10 logical CPUs, 16 GiB RAM, macOS 26.6 (25G72), Apple Clang 21.0.0, CMake 4.4.4 and Python 3.15.2. The parent revision was `203ad15154279b8636464a24c6bca470f747effd` with the instrumentation in this study applied. Both archives identify the exact executable and replay hashes. The measured commands used `build/release` with `-O3 -DNDEBUG` and the graphics build enabled. Only the three headless targets ran.

Use Python 3.9+ and the [headless build](../README.md#headless-build) on macOS or Linux. Run the two commands sequentially on an otherwise idle machine. Each JSON Lines file is created once. A nonzero benchmark exit means at least one trial failed. The runner retains those trials and continues through the matrix.

```sh
cmake -S . -B build/udp -DENGINE_BUILD_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release
cmake --build build/udp --parallel 6 --target breach siege_server siege_client
python3 -B tools/baseline.py --build build/udp --players 320 336 --out build/udp/loopback.jsonl
python3 -B tools/baseline.py --build build/udp --players 288 --out build/udp/control.jsonl
```

The [runner](../tools/baseline.py) generates one verified BREACH1 recording per population. All modes replay the same seed 2026 movements on the same 60 Hz schedule. Each trial starts fresh, runs 60 warm-up ticks plus 600 measured ticks and includes the entire session in correctness checks. Three passes reverse population and profile order on the middle pass. The 288-player control was added separately after observing failures at 320. Adjust the matrix with `--players`, `--workers`, `--warmup`, `--ticks` and `--repeats`.

| Mode | Timed work | How to read it |
| --- | --- | --- |
| Simulation | Feed recorded commands to a fresh world. Step it and publish into the 32-tick history. | Update time excludes pacing and the per-tick checksum check. No sockets or dispatch score. |
| Replication | Accept and seal real UDP commands. Look up the precomputed state, encode it once, send to every endpoint and process ACKs and repairs. | Snapshot preparation finishes before the server listens. The extra retained states increase peak memory. |
| Integrated | Run the same UDP path and step the authoritative world using the actual sealed inputs. | Only these trials measure end-to-end server dispatch for the game. |

Both network modes run the [strict protocol](NETWORKING.md#recovery-and-convergence) over IPv4 loopback. A separate process drives either the full roster or one contiguous half. Every player has an independent UDP socket. All clients send one command two ticks ahead, then assemble and check every full snapshot. They add deterministic downstream delay of 3–7 ms. The server suppresses the first fragment for player 12 every 13 ticks, 50 losses per trial. Each retry resends every fragment of the affected snapshot. No renderer runs in this experiment.

**Pass criteria.** Use the [scheduled cutoff](NETWORKING.md#how-to-read-the-measurements) through the last initial send for each tick. Take nearest-rank p99 over the measured window and require strictly less than 25,000 µs. Require every command, exact state, remote update and acknowledgement, plus a clean exit for each process. The server compares every sealed command batch to the recording after repairs. This catches a wrong movement even when replication would send the correct precomputed snapshot. Missing commands also fail independently if the neutral substitute matches the recording.

## Inspect a trial

The [report tool](../tools/baseline_report.py) checks matrix coverage, recomputes stage percentiles and verdicts, and prints per-run numbers. Use `--html` to write a new standalone report. No web server or external scripts are required.

```sh
python3 -B tools/baseline_report.py research/results/baseline/loopback.jsonl --html build/udp/main.html
python3 -B tools/baseline_report.py research/results/baseline/control.jsonl --html build/udp/control.html
```

Open the first HTML file, select 336 players and run 1, choose **Integrated · 1 worker** and select **First missed input**. Move back one tick with the slider to inspect the repair burst. The same tick stays selected when switching modes. Each mode ran separately, so spikes can occur at different times.

The first line of each archive records the platform, source revision, workload, executable hashes and recording hashes. Each subsequent line contains a trial with server and worker summaries, exit codes, verdicts and raw samples in tick order. Array index zero corresponds to tick 1. The executable summaries include warm-up. Only the runner's `timings_us` excludes warm-up.

| Field | Meaning |
| --- | --- |
| `wake_us` | Simulation-only delay from scheduled tick until starting the update |
| `seal_us` | UDP cutoff to closed input batch, including scheduling or previous backlog |
| `update_us` | Simulation and history capture, or a snapshot lookup in replication |
| `encode_us` | Checksum, packet construction, fragmentation and ACK bookkeeping setup |
| `fanout_us` | Initial send loop over the entire roster |
| `dispatch_us` | Sum of seal, update, encode and fanout for that tick. Calculate percentiles after summing. |
| `repair_us`, `repair_packets` | Post-dispatch bookkeeping and retry pass for earlier ticks. The server summary includes final drain traffic too. |
| `missing_inputs`, `different_batch` | Absent commands and whether the sealed batch differs from the recording |
| `late_inputs` | Session total of owned commands the server read at or after their cutoff. Unobserved packets have no receive timestamp. |
| Worker `send_us` | Scheduled send to last command sent in the batch. The lead is 33,333 µs. |
| Worker `queued`, `overdue_us` | Delayed fragment count and delay of the oldest overdue fragment immediately before sending. The queue includes intentional delay and excludes unread kernel data. |
| Worker `whole_us` | Slowest exact verification for this tick in this group, or −1 for any missing receipt. Take the maximum across groups by tick before computing a percentile, preserving missing observations. |

Process CPU is 100 × (user + system) / elapsed wall time, where 100% is one core. The network interval begins after registration and includes the startup lead and final drain. Peak resident memory includes replay preparation and is sampled before writing traces. Payload rates divide server snapshot bytes including repairs by scheduled duration, 11 seconds per trial. They exclude headers below UDP, inputs, ACKs and registration.

## Independent hosts

For a temporary three-machine setup, follow the [EC2 lab guide](../infra/aws/README.md). Its runner checks rack-level spread placement and automates both worker counts. The following manual procedure also works on a private LAN.

Use [host_study.py](../tools/host_study.py) on a dedicated private network with the same source and Release build on each machine. It generates the workload locally, saves one process log, counter delta and CSV per trial, and records platform, source revision, executable hash and recording hash. Run the server on one physical host and the workers on separate physical hosts. Record the actual machine and switch assignments with the results. A count of distinct IP addresses cannot establish physical separation.

Run the following in separate terminals on those machines. Substitute the private IPv4 address of the server, the local network interface and its negotiated speed on each machine. Start all roles within the 30-second registration window. The default port is UDP 4040.

```sh
# Server
python3 -B tools/host_study.py capture --build build/udp --role 0 --server 192.168.1.10 \
  --interface en0 --link-mbps 1000 --players 288 320 336 432 --workers 2 --out build/server-2

# First load generator
python3 -B tools/host_study.py capture --build build/udp --role 1 --server 192.168.1.10 \
  --interface eth0 --link-mbps 1000 --players 288 320 336 432 --workers 2 --out build/left-2

# Second load generator
python3 -B tools/host_study.py capture --build build/udp --role 2 --server 192.168.1.10 \
  --interface eth0 --link-mbps 1000 --players 288 320 336 432 --workers 2 --out build/right-2
```

Collect the three output folders on one machine. Keep failed trials. The merger checks plans, role coverage, recording hashes, process exits, clock observations, sessions, tick alignment, checksums, input batches and exact delivery. It applies the same 60-tick warm-up exclusion to dispatch as the local baseline. Merge returns nonzero if any trial fails and keeps those failures in the archive.

```sh
python3 -B tools/host_study.py merge build/server-2 build/left-2 build/right-2 --out build/pair.jsonl
python3 -B tools/baseline_report.py build/pair.jsonl --html build/pair.html
```

Repeat with `--workers 1` on roles 0 and 1, using fresh output paths and merging just those two folders. Compare delivery and dispatch at equal offered load. Inspect per-worker send margins and receive backlog, server receive windows, UDP drops and interface rates relative to negotiated speed. Only server-local timestamps enter dispatch. Compare repeated points near the first failure before citing a physical limit.
