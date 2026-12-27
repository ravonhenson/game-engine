# Milestone 8.2 · UDP send batching

**Keep `sendto` as the default.** With 432 players, batching cut initial send calls from 181,424 to 5,670 for the same packet count. The single-send server passed three of three trials. The batched server passed one. At 576 and 768 players both methods consistently lost inputs as the server's UDP receive buffer filled.

All 30 trials completed under the 25 ms dispatch p99 budget. Only 16 passed the [strict checks](../ROADMAP.md#measurement-contract). The slowest dispatch p99 was 8.314 ms. This experiment measures short runs on a Linux VM. Physical link saturation and sustained capacity remain open.

## Results

Each row summarizes three trials. Dispatch and fanout are medians of the three measured p99s in milliseconds. CPU is the median server share of one core. TX is the median server virtual interface rate in Mbit/s across the entire process lifetime, including setup and drain. Drops and missed commands are totals across the three trials. Timing medians include failed trials for diagnosis.

| Players | Send method | Pass | Dispatch | Fanout | CPU | TX | Server UDP drops | Missed commands |
| ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 288 | Single | 3/3 | 7.670 | 3.577 | 20.2% | 141.3 | 0 | 0 |
| 288 | Batch 32 | 3/3 | 6.559 | 3.578 | 21.8% | 141.2 | 32 | 0 |
| 289 | Single | 3/3 | 7.933 | 5.071 | 22.6% | 150.9 | 0 | 0 |
| 289 | Batch 32 | 3/3 | 7.944 | 4.721 | 21.6% | 150.9 | 0 | 0 |
| 432 | Single | 3/3 | 6.245 | 2.844 | 17.9% | 324.2 | 0 | 0 |
| 432 | Batch 32 | 1/3 | 5.765 | 3.264 | 16.7% | 324.2 | 1,480 | 139 |
| 576 | Single | 0/3 | 5.817 | 2.354 | 19.6% | 563.3 | 82,172 | 82,172 |
| 576 | Batch 32 | 0/3 | 5.678 | 1.817 | 17.6% | 563.6 | 81,150 | 81,040 |
| 768 | Single | 0/3 | 5.975 | 3.371 | 26.6% | 1,011.5 | 202,577 | 201,768 |
| 768 | Batch 32 | 0/3 | 5.505 | 2.594 | 22.6% | 1,011.5 | 201,699 | 201,530 |

At 288 players, the two fanout p99s differed by only 1 µs. At 289, splitting each roster into two fragments raised the number of initial packets from 60,464 to 121,364 per trial. Batching reduced fanout p99 by 0.350 ms there, with almost no change in dispatch. The small sample and shared VM scheduling limit comparisons across rosters.

At 432, the first batched trial missed 37 inputs on tick 174 and 43 on tick 175. Its dispatch p99 was 6.690 ms. The third missed 59 inputs despite collecting every ACK and reaching the expected final checksum. The [server's sealed command comparison](NETWORKING.md#failed-sends-and-scoring) caught the divergence. Three repeats give too little evidence to attribute the regression to batching alone.

## Where the pressure shows up

- The server requested a 1 MiB receive buffer. Linux reported **425,984 bytes receive and 212,992 bytes send** in every trial. Worker sockets kept their defaults. There were no kernel UDP send errors, partial send completions, worker receive-buffer drops or reported interface errors.
- In the 12 trials at 576 and 768 players, the server accepted an average of **443.8–445.4 commands per measured tick**. Every tick retained a receive window. Every worker sent its inputs on time with at least 23.802 ms of estimated margin before cutoff. These measurements are consistent with bursts overflowing the queue while the server does other work. Namespace counters cover all UDP traffic including ACKs and cannot identify individual dropped datagrams.
- The highest observed TX rate was **1,016.5 Mbit/s** on the virtual bridge during an invalid trial. All three processes shared one VM. The [EC2 link baseline](EC2.md#checks-on-the-setup) applies to a different setup.

The next controlled test should vary effective receive capacity while keeping send capacity, format, roster and send method fixed. Check the sizes returned by the kernel. If the cap stays fixed, test draining inputs between groups of sends with a bounded amount of work per group. Recheck dispatch, command identity and ACK deadlines. To establish a physical link limit, repeat on independent hosts and check interface throughput and allowance counters alongside socket drops, CPU and worker headroom.

## Reproduce

The [archive](results/batching/linux.jsonl) contains both sweeps in capture order. They used the same executable hashes, built in Release from the working tree based on `674e8cf` on December 27, 2026. The [bridge setup](RECEIVE.md#reproduce) used four virtual CPUs on an Apple M5, Linux 6.8.0-117-generic aarch64 and GCC 13.3. One server and two workers ran in separate network namespaces on an internal Docker bridge.

The [runner](../tools/udp_bridge.py) records seed 2026 once per roster. It reverses the roster and method order on the second repeat. Each trial uses 30 warm-up and 180 measured ticks at 60 Hz, a two-tick input lead and 3–7 ms of artificial downstream delay. The first player of the second worker loses fragment zero every 13 ticks. Every recipient still needs every tick. The scorer checks warm-up for correctness and uses the second-slowest of 180 measured samples for p99.

Both methods send [grid16](SNAPSHOTS.md) with the same initial datagram sizes and destinations. The [batch path](NETWORKING.md#udp-send-batching) changes how many datagrams are submitted per call. Repairs depend on actual ACKs. The scorer reconstructs initial packets, bytes and submissions, including the suppressed fragments and any short sends, and checks repair traffic separately.

Generate the offline viewer and open `build/udp/batching.html`. Select a pass count to inspect the first failing run for that configuration, then switch methods to compare the same tick. The two collection commands require a local toolchain image and new output directories. A failed strict trial gives a nonzero exit after the sweep and remains in its `batches.jsonl`.

```sh
python3 -B tools/baseline_report.py research/results/batching/linux.jsonl --html build/udp/batching.html
python3 -B tools/udp_bridge.py --image siege-m4-toolchain --players 288 289 432 \
  --warmup 30 --ticks 180 --compare-batch 32 --snapshot-format grid16 \
  --receive-bytes 1048576 --out build/udp/fragmentation
python3 -B tools/udp_bridge.py --image siege-m4-toolchain --players 576 768 \
  --warmup 30 --ticks 180 --compare-batch 32 --snapshot-format grid16 \
  --receive-bytes 1048576 --out build/udp/pressure
```
