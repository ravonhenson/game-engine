# When UDP input processing falls behind

**At 336 simulated players on the Linux bridge, the first resource we could isolate was the server socket's receive buffer.** Increasing only its requested size changed strict delivery from 0/3 to 3/3 passes. The worst dispatch p99 in the passing runs was 7.498 ms. The Mac loopback runs exposed a second problem. Long send and repair passes can consume all the time available to read incoming packets.

These are local results from one Apple M5. The bridge uses separate Linux network namespaces in one VM. It isolates socket counters but shares CPU and physical hardware. The [independent-host study](BASELINE.md#independent-hosts) is deferred. No sustainable internet or physical-network capacity follows from these results.

## Controlled receive-buffer comparison

The [bridge runner](../tools/udp_bridge.py) built one Release server and client, recorded one 336-player breach, and ran three pairs on fresh internal Docker networks. Two workers each owned 168 sockets. All three processes had distinct private IPv4 addresses. The order was default first, requested first, then default first. Only the server's per-socket `SO_RCVBUF` request changed. No system setting or engine default changed.

Each trial had 60 warm-up ticks and 600 measured ticks at 60 Hz. Clients sent commands two ticks ahead and added 3–7 ms downstream delay. The server suppressed the first fragment for player 169 every 13 ticks. There were 50 deliberate drops per trial. Every tick including warm-up counted toward correctness. The [measurement contract](../ROADMAP.md#measurement-contract) requires dispatch p99 below 25 ms and every input, state, update and ACK.

| Kernel-reported server bytes | Pair | Dispatch p50 / p95 / p99 in ms | Server UDP buffer drops | Missed commands | Result |
| ---: | ---: | --- | ---: | ---: | --- |
| 212,992 | 1 | 5.399 / 6.613 / 7.137 | 75,827 | 75,015 | Invalid |
| 425,984 | 1 | 5.504 / 6.733 / 7.498 | 0 | 0 | Pass |
| 212,992 | 2 | 5.194 / 7.014 / 13.574 | 82,735 | 76,424 | Invalid |
| 425,984 | 2 | 5.384 / 6.731 / 7.334 | 0 | 0 | Pass |
| 212,992 | 3 | 5.246 / 6.563 / 7.256 | 76,276 | 74,983 | Invalid |
| 425,984 | 3 | 5.418 / 6.659 / 7.374 | 418 | 0 | Pass |

The [default trials](results/baseline/bridge-default.jsonl) lost 226,422 commands. In pairs 1 and 3 every worker finished sending before cutoff and the server had time to receive on every tick. Only its namespace registered buffer drops. In pair 2 each worker also had one late batch, and five server ticks had no receive window. All six trials met the dispatch target. Using dispatch alone would have passed three incorrect simulations.

The [larger-buffer trials](results/baseline/bridge-requested.jsonl) requested 1,048,576 bytes. Linux reported 425,984. Both worker buffers remained at 212,992 bytes. Every command and ACK arrived, the final checksum matched, and clients verified **222,868,800 remote updates** over three runs. The smallest observed input send margin after the clock allowance was 21.907 ms. Workers used 30.3–35.0% of one core each. Neither worker namespace registered a receive-buffer drop in any of the six trials.

The server receives ACKs, commands and control packets. Its namespace counter cannot tell which messages were lost. The 418 drops in the last passing trial coincided with 2,019 repair packets. All required game updates still verified. The experiment supports receive pressure as a local cause of failure. It does not establish a universal buffer size or prove the issue is solved at higher counts.

## macOS loopback

The [one-worker](results/baseline/host-1.jsonl) and [two-worker](results/baseline/host-2.jsonl) sweeps used the same recordings and schedule as the [initial baseline](BASELINE.md), with 432 added as a stress point. These runs used explicit clock checks, host counters and per-tick receive instrumentation. Player 12 received the deliberate losses. The OS reported 786,896 bytes for each socket. macOS counters include all UDP sockets on the host, so these runs cannot attribute individual buffer drops to the server.

| Players | One worker passed | Two workers passed | One worker p99 in ms by run | Two workers p99 in ms by run |
| ---: | ---: | ---: | --- | --- |
| 288 | 3/3 | 2/3 | 6.549, 6.757, 6.448 | 12.602, 6.556, 6.608 |
| 320 | 3/3 | 3/3 | 7.397, 7.886, 7.599 | 7.918, 7.267, 7.430 |
| 336 | 2/3 | 2/3 | 7.375, 219.435, 7.463 | 7.283, 7.286, 7.569 |
| 432 | 0/3 | 1/3 | Send error, 7.134, 7.009 | 6.687, 6.670, 6.965 |

**320 was the largest clean count in this sweep.** Earlier trials failed there, and the lower count of 288 failed once here. The first 432-player trial ended with `No buffer space available` on send. It stays in the denominator with no dispatch percentile. These results show why the tested counts cannot be treated as a monotonic capacity curve.

Three cases in the viewer illustrate different failure modes.

- **336, one worker, run 2.** Tick 544 took 15.151 ms through dispatch and another 4.729 ms on repairs. The server had no time left to read packets on tick 545. It missed all 336 commands on tick 546. Over the trial it skipped 105 receive windows and missed 35,995 inputs. The worker retained at least 22.126 ms of send margin. The host recorded 124,792 UDP buffer drops.
- **336, two workers, run 1.** The server read all 672 missed commands late. There were no UDP buffer drops. The fifth tick had no receive window. Extra socket capacity cannot make a late read meet a past cutoff.
- **288, two workers, run 1.** The cutoff-to-seal interval reached 31.167 ms on tick 106. A worker later had a delayed fragment 38.497 ms overdue. The smallest send margin fell to 1.075 ms. The shared machine does not isolate the origin of that stall.

No completed loopback trial had a late worker send batch. The single worker used 53.1–60.1% of one core. Split workers used 31.2–39.3% each. This establishes local input generation headroom under typical load. The 288-player outlier shows that average CPU leaves burst behavior unresolved. The next scheduling experiment should measure whether bounded repair work preserves receive time and strict delivery.

## Reading the counters

- `receive_window_us` is the time remaining until cutoff on entering the receive loop, clamped to zero. `datagrams_read` counts all inbound packets during that interval, including control messages and ACKs. The first interval includes registration lead. The skipped-window count excludes it. A missed command may have been due for transmission two ticks earlier.
- `min_send_margin_us` subtracts the slowest batch's completion time from the 33,333 µs lead for each worker, then deducts the larger of startup uncertainty and absolute endpoint shift plus closing uncertainty. The trial reports the smallest worker margin. This is a scheduling diagnostic. It excludes transit and cannot bound clock changes between [clock samples](NETWORKING.md#clock-alignment).
- The [counter reader](../tools/host_counters.py) takes before-and-after readings outside the tick loop. Linux uses IPv4 UDP `RcvbufErrors` per network namespace. macOS uses UDP drops due to full socket buffers. Interface rates divide byte deltas by the counter interval, including startup and drain. The bridge archives report only namespace UDP counters. A dash means unavailable.
- In the 23 complete loopback trials, the maximum startup and closing uncertainties were 81 and 90 µs. The largest absolute shift was 59 µs. In the six bridge trials the respective maxima were 31, 77 and 18 µs. Clock checks never alter dispatch timing or reopen scoring.

## Reproduce

Measurements ran December 26–27, 2026 on the [M5 setup](BASELINE.md#reproduce-the-experiment). The parent revision was `203ad15154279b8636464a24c6bca470f747effd` with this study's working-tree changes. The archives record binary and trace hashes. The Mac sweeps predate the optional socket-size flag. Run each command sequentially. Output paths must be new. A nonzero study exit preserves failures and is expected for these mixed results.

```sh
cmake -S . -B build/7/headless -DENGINE_BUILD_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"
cmake --build build/7/headless --parallel 6
python3 -B tools/host_study.py local --build build/7/headless --players 288 320 336 432 --workers 1 --out build/one.jsonl
python3 -B tools/host_study.py local --build build/7/headless --players 288 320 336 432 --workers 2 --out build/two.jsonl
```

The bridge used Colima on this Mac with four virtual CPUs, 8,307,167,232 bytes of VM memory, Linux 6.8.0-117-generic aarch64, Docker 29.5.2 and GCC 13.3.0. It used an existing local C++ toolchain image, built without networking and published no ports. The image must include CMake, Make, a C++20 compiler, a shell, `cat` and `hostname`. Paired output includes CSV traces and two JSON Lines files.

```sh
python3 -B tools/udp_bridge.py --image siege-m4-toolchain --players 336 --warmup 60 --ticks 600 \
  --compare-receive-bytes 1048576 --out build/pairs
python3 -B tools/baseline_report.py research/results/baseline/host-1.jsonl --html build/worker.html
python3 -B tools/baseline_report.py research/results/baseline/bridge-requested.jsonl --html build/bridge.html
```
