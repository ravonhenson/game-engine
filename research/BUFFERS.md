# Milestone 8.4 · Server receive buffer size

**The 2 MiB buffer passed all 12 trials through 960 players.** The 416 KiB buffer passed one of 12. With 2 MiB, the server missed zero commands, the kernel reported zero UDP buffer drops, and the worst dispatch p99 was 5.617 ms. At 960 players the server transmitted a median 1.791 Gbit/s on the virtual bridge.

These are 11-second trials on one Linux VM. **960 is the highest count tested here.** Sustained capacity and physical link saturation remain open. The server keeps its existing defaults. The larger buffer is an explicit lab setting.

## Results

Each entry covers three repeats, with 60 warm-up and 600 measured ticks per run. The [strict checks](../ROADMAP.md#measurement-contract) include warm-up. Dispatch p99 measures the scheduled cutoff through the last initial send. The table shows medians of per-run p99s and medians of server interface rates. Drops and missing commands are totals over all three runs. Failed runs retain their timings for diagnosis.

| Players | Effective receive | Pass | Dispatch p99 ms | TX Mbit/s | Server buffer drops | Missed commands |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 576 | 416 KiB | 1/3 | 5.269 | 637.4 | 74 | 64 |
| 576 | 2 MiB | 3/3 | 5.251 | 637.4 | 0 | 0 |
| 768 | 416 KiB | 0/3 | 4.502 | 1,141.0 | 5,964 | 5,772 |
| 768 | 2 MiB | 3/3 | 4.480 | 1,141.9 | 0 | 0 |
| 864 | 416 KiB | 0/3 | 4.733 | 1,436.0 | 8,243 | 8,147 |
| 864 | 2 MiB | 3/3 | 4.686 | 1,434.1 | 0 | 0 |
| 960 | 416 KiB | 0/3 | 5.503 | 1,799.8 | 13,055 | 12,963 |
| 960 | 2 MiB | 3/3 | 5.436 | 1,790.9 | 0 | 0 |

Every trial met the 25 ms dispatch p99 budget. Increasing receive capacity eliminated 26,946 missed commands across the four rosters. The smaller buffer recorded 27,336 drops. Those counters cover all UDP traffic in the server namespace, including ACKs. No run recorded a UDP send error, worker buffer drop or interface error. The workers sent every input batch on time.

The larger-buffer runs verified **6,272,640 complete player snapshots** covering 5,121,325,440 remote player updates. Client verification still took at least 25 ms for 1,737 of those snapshots. The test includes deliberate loss, 3–7 ms of downstream delay and bounded repairs. At 864 players, repeat two sent 7,467 repair datagrams and accounted for 1,151 late verifications. The [delivery metrics](NETWORKING.md#recovery-and-convergence) track this separately from server dispatch.

## Where the link matters

At 864 players, three fragments carry the entire roster. At 960, four fragments carry 3,976 bytes per recipient. Across 960 recipients at 60 Hz that is **1.832 Gbit/s of scheduled snapshot payload** before deliberate loss, repairs and transport headers. The measured interface rate uses a longer interval that includes setup and drain. The three 960-player dispatch p99s with 2 MiB were 5.617, 5.436 and 5.353 ms.

The measured virtual transmit rates at 864 and 960 bracket the [earlier EC2 instance baseline of 1.562 Gbit/s](EC2.md#checks-on-the-setup). All three processes here share a VM. To identify a physical link limit, repeat those two counts on independent hosts, check sustained throughput and allowance counters, and verify that socket drops and worker delays stay under control. No cloud resources were used for this experiment. The [EC2 follow-up](CAPACITY.md) ran on independent hosts.

## What changed

The [interleaved read study](INTERLEAVING.md) still lost commands during bursts with a 425,984-byte server receive buffer. Its 1 MiB request ran into the Linux VM's 212,992-byte `net.core.rmem_max`. Before this study, a socket probe confirmed that both a 212,992-byte request and a 1 MiB request produced the same 425,984-byte buffer.

For each sweep, the VM's receive ceiling was temporarily raised to 1,048,576 bytes. The two requests then produced **416 KiB** and **2 MiB** respectively. Both ran under the same raised ceiling. The server send buffer and worker receive buffers stayed at 212,992 bytes. The runner checks the actual socket sizes in every completed trial and the archive reader repeats those checks.

Only the server receive request varied within a pair. Both configurations used [grid16](SNAPSHOTS.md), batches of 32 datagrams, up to 64 reads between send groups, two workers, two ticks of input lead, 3–7 ms of downstream delay and one deliberately suppressed fragment every 13 ticks for the first player on worker two. Every player still needs every other player's update at 60 Hz.

## Reproduce

The [archive](results/receive-buffers/linux.jsonl) combines two sweeps in capture order. They used identical executable hashes. Each roster reused one seed-2026 recording. The order of both rosters and requests reversed on the second repeat. The Release binaries were built from the working tree based on `674e8cf` on December 27, 2026, using the [isolated bridge setup](RECEIVE.md#reproduce) on an Apple M5 with four virtual CPUs, Linux 6.8.0-117-generic aarch64 and GCC 13.3.

Build the offline report and open `build/udp/buffers.html`. Select a pass count to inspect the first failure or first passing run at that size. Switch rows to compare the same tick. The network panel shows requested and effective sizes in bytes.

```sh
python3 -B tools/baseline_report.py research/results/receive-buffers/linux.jsonl --html build/udp/buffers.html
```

To collect the same workloads, use an idle Linux VM with a receive ceiling of at least 1 MiB and the local toolchain image. On Colima the following subshell temporarily raises a lower ceiling and restores it on exit. Start the VM first and use its Docker context. Each command needs a fresh output directory. The runner returns nonzero for a strict failure and preserves the results in `buffers.jsonl`. Check both archives for complete trial counts.

```sh
(
  previous=$(colima ssh -- sysctl -n net.core.rmem_max | tr -d '\r') || exit 1
  if [ "$previous" -lt 1048576 ]; then
    trap 'colima ssh -- sudo sysctl -w "net.core.rmem_max=$previous"' EXIT
    colima ssh -- sudo sysctl -w net.core.rmem_max=1048576 || exit 1
  fi
  run_buffer_pair() {
    python3 -B tools/udp_bridge.py --image siege-m4-toolchain --players "$1" "$2" \
      --warmup 60 --ticks 600 --send-batch 32 --drain-limit 64 --snapshot-format grid16 \
      --receive-bytes 212992 --compare-receive-bytes 1048576 --out "build/udp/buffers-$1"
  }
  run_buffer_pair 576 768
  run_buffer_pair 864 960
)
```
