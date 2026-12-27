# Milestone 8.1 · Snapshot size and fragmentation

**At 145 players, packing the whole roster into one datagram per recipient reduced median dispatch p99 from 5.983 to 4.042 ms.** Keeping two datagrams and shrinking the positions alone gave 5.824 ms. At 144 players all three formats already fit in one datagram, and the dispatch results overlap.

All 36 local trials passed the strict [measurement contract](../ROADMAP.md#measurement-contract). Across warm-up and measurement, the clients verified 1,636,740 complete snapshots covering 391,910,400 remote player updates. No sealed command, checksum or ACK was missing or different. The slowest passing dispatch p99 was 9.788 ms.

## What changed

Siege spawns players on a 5 mm grid. A movement step changes an axis by 0, 35 or 50 mm in either direction. Collision resolution accepts or rejects each axis in full. A signed 16-bit coordinate in 5 mm units can therefore represent every reachable position in the current arena exactly. The [encoder](../games/siege/protocol.cpp) rejects any position outside that contract. The receiver restores millimeters before verifying the original checksum.

| Server setting | Bytes per player | Players per fragment | Full UDP payload |
| --- | ---: | ---: | ---: |
| `full32` (default) | 8 | 144 | 1,186 B |
| `grid16-fixed` | 4 | 144 | 610 B |
| `grid16` | 4 | 288 | 1,186 B |

Each format uses the same 34-byte header layout and encodes the snapshot once per tick. Compare the first two rows to hold the send count fixed. Compare the last two to measure the effect of fitting more positions in each datagram, including the reduction in repeated headers. Each recipient still receives the entire roster at 60 Hz. See the [wire format](NETWORKING.md#wire-format-v1) for packet types and compatibility.

## Results

Each timing is the median of three per-run p99s in milliseconds. The receiver column measures the last verified recipient for each tick, including delay, jitter and repairs. The 25 ms budget applies to dispatch. Packet counts show the scheduled initial sends per tick before deliberate loss. Payload rates are the median total UDP payload bytes sent, including repairs, divided by 3.5 scheduled seconds. They exclude transport and link headers.

| Players | Format | Packets/tick | MiB/s | Dispatch p99 | Fanout p99 | Receiver p99 |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 144 | full32 | 144 | 9.77 | 4.417 | 2.815 | 27.691 |
| 144 | grid16-fixed | 144 | 5.03 | 4.494 | 2.776 | 27.719 |
| 144 | grid16 | 144 | 5.03 | 4.357 | 2.606 | 27.647 |
| 145 | full32 | 290 | 10.19 | 5.983 | 4.395 | 28.080 |
| 145 | grid16-fixed | 290 | 5.38 | 5.824 | 4.256 | 28.724 |
| 145 | grid16 | 145 | 5.09 | 4.042 | 2.604 | 27.411 |
| 288 | full32 | 576 | 39.09 | 6.814 | 5.457 | 29.335 |
| 288 | grid16-fixed | 576 | 20.13 | 6.661 | 5.619 | 29.463 |
| 288 | grid16 | 288 | 19.57 | 5.001 | 3.674 | 29.876 |
| 289 | full32 | 867 | 39.97 | 7.717 | 6.551 | 30.055 |
| 289 | grid16-fixed | 867 | 20.84 | 8.106 | 7.535 | 29.770 |
| 289 | grid16 | 578 | 20.24 | 6.354 | 5.301 | 29.245 |

The compact 288-player format reduced payload by 48.6–50.0% across the four rosters. Dispatch p99 fell by 32.4%, 26.6% and 17.7% at 145, 288 and 289 players respectively. The fixed-fragment control was **5.0% slower** at 289 despite sending 47.9% fewer bytes. Its three dispatch p99s were 9.788, 7.438 and 8.106 ms. The first run sent 2,580 repair packets. These timings do not isolate a cause for that spike.

Dispatch gains did not always carry through to receipt. At 288, `grid16` increased the last-recipient p99 by 0.541 ms. Changing fragmentation also changes which fragments experience jitter and how much data is retransmitted. Keep `full32` as the comparison default and `grid16` as an opt-in Siege format. The [UDP batching study](BATCHING.md) holds the format and roster fixed while varying the number of system calls used for fanout.

## Reproduce

The [archived trials](results/snapshots/positions.jsonl) used an Apple M5, macOS 26.6, a Release build from the working tree based on `9959e9f`, one server and one load generator on IPv4 loopback. The server reported 9,216 B of send buffer and 786,896 B of receive buffer throughout. The archive includes executable hashes, recording hashes, server stage and worker samples, and all process verdicts.

Use the [headless build](../README.md#headless-build) with `-DCMAKE_BUILD_TYPE=Release` or the graphics Release build. To view the archive, run the first command and open the generated HTML. The second command repeats the comparison. Choose fresh output paths for additional runs.

```sh
python3 -B tools/baseline_report.py research/results/snapshots/positions.jsonl --html build/snapshots.html
python3 -B tools/baseline.py --build build/release --compare-snapshots \
  --players 144 145 288 289 --workers 1 --warmup 30 --ticks 180 --repeats 3 \
  --out build/snapshots.jsonl
```

The runner records seed 2026 once per roster, alternates roster order and rotates the first format on each repeat. All trials use a two-tick input lead, 3–7 ms of simulated downstream delay and loss of fragment zero for player 12 every 13 ticks. The scorer checks actual initial packet counts, initial bytes and repair bytes against the roster and format. Warm-up counts for correctness. Each measured p99 is the second-slowest of 180 observations, so small differences warrant longer repeats. The [EC2 study](EC2.md) used different hardware and a different revision. Sustained network capacity remains unmeasured for these formats.
