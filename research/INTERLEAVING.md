# Milestone 8.3 · Reading inputs during fanout

**At 576 players, reading between batches cut missed commands by 99.6% in the longer comparison.** The batched server passed all three short trials with interleaving, then failed all three longer trials. Keep `--drain-limit 0` as the default. Receive-buffer pressure remains visible. These tests establish no physical link limit.

## Longer check at 576 players

The [six longer trials](results/interleaving/long.jsonl) held Linux `sendmmsg` at 32 datagrams per call. Both configurations replayed the same 660 ticks at 60 Hz, including 60 warm-up ticks. Each configuration expected 1,140,480 commands over three runs. Every command, ACK and verified replica counts for correctness from tick one.

| Reads per gap | Pass | Dispatch p99 by run, ms | Missed commands | Ticks with misses | Server UDP buffer drops |
| ---: | ---: | --- | ---: | ---: | ---: |
| 0 | 0/3 | 4.499, 5.616, 4.772 | 261,037 | 1,973 | 264,157 |
| Up to 64 | 0/3 | 4.196, 5.283, 4.866 | 984 | 10 | 1,201 |

Median dispatch p99 rose by 0.094 ms. Reads during initial sends took 0.513 ms at the median of the three p99s, already included in dispatch. Of the remaining 984 misses, 418 occurred during warm-up and 566 during measurement. Even the run that lost commands only in warm-up fails the [measurement contract](../ROADMAP.md#measurement-contract).

In all three interleaved runs, every tick had a regular receive window, the workers had at least 27.345 ms of estimated send margin and the server counted zero late commands. These runs still registered server receive-buffer drops. Linux counts all UDP traffic in the namespace, so a drop could be an ACK or a command. The counters cannot identify which tick lost a particular packet.

## Short comparison

The [36 short trials](results/interleaving/short.jsonl) compare both [send methods](BATCHING.md) with and without interleaving. Each row covers three runs of 30 warm-up and 180 measured ticks. Times are medians of the per-run p99s in milliseconds, including failed runs for diagnosis. Read time covers initial sends. Drops and misses are totals across all three runs.

| Players | Send method | Read limit | Pass | Dispatch p99 | Read p99 | Server UDP buffer drops | Missed commands |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 432 | Single | 0 | 3/3 | 6.847 | 0 | 181 | 0 |
| 432 | Single | 64 | 3/3 | 7.744 | 0.495 | 0 | 0 |
| 432 | Batch 32 | 0 | 1/3 | 6.620 | 0 | 622 | 54 |
| 432 | Batch 32 | 64 | 2/3 | 6.624 | 0.472 | 56 | 897 |
| 576 | Single | 0 | 0/3 | 5.346 | 0 | 83,662 | 82,790 |
| 576 | Single | 64 | 1/3 | 5.422 | 0.473 | 279 | 279 |
| 576 | Batch 32 | 0 | 0/3 | 4.752 | 0 | 81,804 | 81,733 |
| 576 | Batch 32 | 64 | 3/3 | 5.449 | 0.508 | 28 | 0 |
| 768 | Single | 0 | 0/3 | 5.019 | 0 | 202,306 | 202,174 |
| 768 | Single | 64 | 0/3 | 5.400 | 0.360 | 3,315 | 3,144 |
| 768 | Batch 32 | 0 | 0/3 | 4.447 | 0 | 209,811 | 203,086 |
| 768 | Batch 32 | 64 | 0/3 | 5.137 | 0.366 | 5,527 | 5,515 |

Two interleaved batch runs exceeded the budget. At 432 players the second repeat had a 43.893 ms dispatch p99 and a negative worker send margin. At 768 the second repeat reached 30.936 ms. The failures at the smaller roster and the shared VM make a capacity claim premature.

## Inspect the remaining misses

Open the longer report, select run 2 and the row with reads enabled. Tick 222 missed 132 commands. The **Input send tick** control jumps to tick 220 because workers send two ticks ahead. The server accepted 444 commands during sends there. Only six of 35 gaps used the full allowance. The per-tick counts include all eligible future commands and cannot tie a particular read to a target tick.

Some bursts precede any fanout. Two longer runs with reads enabled lost commands for tick 2, whose scheduled send precedes tick 1. Increasing the per-gap limit cannot address those losses. The next useful comparison is a larger **effective** receive buffer under the same input schedule. Check the kernel-reported size before interpreting that comparison. The VM capped the 1 MiB request at 425,984 bytes in all 42 trials. The send buffer stayed at 212,992 bytes.

There were no UDP send errors, worker receive-buffer drops or interface errors across the two studies. The highest server transmit rate was 1,151.2 Mbit/s on a virtual interface during a failed trial. Interface rates include setup and drain. A physical link claim needs independent hosts and their interface and allowance counters.

## Reproduce

Both archives use the same Release binaries built from the working tree based on `674e8cf` on December 27, 2026. The [isolated bridge](RECEIVE.md#reproduce) ran on an Apple M5 with four virtual CPUs, Linux 6.8.0-117-generic aarch64 and GCC 13.3. The server and two workers had separate network namespaces. All sessions used `grid16`, seed 2026, two-tick input lead, 3–7 ms simulated downstream delay and loss of fragment zero for the first player on worker two every 13 ticks.

The [runner](../tools/udp_bridge.py) reverses roster and method order on the second repeat. Every read opportunity occurs between groups of 32 outgoing datagrams. The [server](NETWORKING.md#interleaved-reads) processes at most 64 packets per opportunity and stops as soon as a read returns empty. It checks commands against the original replay, including warm-up. The chart separates reads from the rest of each pass.

The first two commands generate offline reports. The other two collect fresh trials using a locally installed Linux toolchain image. Choose new output paths. A sweep with failed trials exits nonzero after recording the full comparison in `drains.jsonl`.

```sh
python3 -B tools/baseline_report.py research/results/interleaving/short.jsonl --html build/udp/reads.html
python3 -B tools/baseline_report.py research/results/interleaving/long.jsonl --html build/udp/reads-long.html
python3 -B tools/udp_bridge.py --image siege-m4-toolchain --players 432 576 768 \
  --warmup 30 --ticks 180 --compare-batch 32 --compare-drain 64 \
  --snapshot-format grid16 --receive-bytes 1048576 --out build/udp/reads-short
python3 -B tools/udp_bridge.py --image siege-m4-toolchain --players 576 \
  --warmup 60 --ticks 600 --send-batch 32 --compare-drain 64 \
  --snapshot-format grid16 --receive-bytes 1048576 --out build/udp/reads-confirm
```
