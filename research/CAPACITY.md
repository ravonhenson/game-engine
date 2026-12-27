# Milestone 8.5 · Capacity on EC2

**1,152 players passed all three five-minute trials on separate machines.** So did 864 and 960. No passing trial missed a command or dropped a packet at the server. The slowest dispatch p99 was 11.460 ms against the 25 ms budget.

**The passing setup needs a larger server send buffer.** With the default 212,992 bytes, 960 players failed 0/3. The server still stops the match when that buffer fills. These runs raised it to 16 MiB through the operating system.

**1,440 players failed 0/3, and the cause is open.** Counts between 1,152 and 1,440 were not tested.

## Results

Every trial has 60 warm-up ticks. Short trials measure 600 ticks and long trials measure 18,000, or five minutes at 60 Hz. All use the [strict checks](../ROADMAP.md#measurement-contract). Dispatch p99 is the range over completed trials, including failed ones. "Client processes" are spread evenly over two worker machines. [Per-run percentiles](results/ec2-capacity/tables.md) are listed separately.

| Players | Trial | Client processes | Server send buffer | Pass | Dispatch p99 ms |
| ---: | --- | ---: | --- | ---: | --- |
| 960 | Short | 2 | Default | 0/3 | none completed |
| 768 | Short | 2 | 16 MiB | 3/3 | 6.394–6.432 |
| 864 | Short | 2 | 16 MiB | 3/3 | 6.998–7.173 |
| 960 | Short | 2 | 16 MiB | 0/6 | 9.295–11.236 |
| 1,152 | Short | 2 | 16 MiB | 0/6 | overloaded |
| 1,440 | Short | 2 | 16 MiB | 0/3 | overloaded |
| 960 | Short | 4 | 16 MiB | 3/3 | 8.897–9.083 |
| 1,152 | Short | 4 | 16 MiB | 3/3 | 10.723–10.988 |
| 1,440 | Short | 4 | 16 MiB | 0/3 | overloaded |
| **864** | **Five minutes** | 2 | 16 MiB | **3/3** | 6.921–7.176 |
| **960** | **Five minutes** | 4 | 16 MiB | **3/3** | 8.997–9.117 |
| **1,152** | **Five minutes** | 4 | 16 MiB | **3/3** | 11.019–11.460 |

Three of the six two-process trials at 960, three of the six at 1,152 and the 864 long runs also raised the workers' receive buffers from 212,992 bytes to 16 MiB. That did not change any pass count. "Overloaded" means dispatch fell seconds behind schedule.

| Five-minute runs | 864 | 960 | 1,152 |
| --- | ---: | ---: | ---: |
| Slowest tick, ms | 10.459 | 12.679 | 13.310 |
| Server CPU, share of one core | 40–42% | 53% | 63–65% |
| Server transmit, Mbit/s | 1,521 | 1,900 | 2,702 |
| Smallest receive window, ms | 6.185 | 3.981 | 3.348 |
| Busiest client process, share of one core | 69% | 46% | 63% |

Mean dispatch did not rise from the first third to the last third by more than 1% in any long run.

## What failed

**The server send buffer.** The 960-player configuration that [passed on a local bridge](BUFFERS.md) did not survive a real network interface. One trial stopped with a full buffer while sending match starts and one during the first snapshot pass. In the third, the server timed out waiting for the roster. This is the [same limit as in the first EC2 study](EC2.md#what-stops-the-server), where it appeared from 160 players.

**The load generators at 960.** With two client processes and the larger send buffer, the server kept every command. In five of the six trials one client process reached about 97.5% of a core and acknowledged snapshots late. The server resent them, which gave that client more work. It resent about 2.5 million packets on top of 2.5 million originals. The sixth trial had a milder version of the same problem. Larger worker receive buffers removed about 1.9 million client-side drops per trial, but the client still could not keep up. Four processes fixed it.

**1,440 players.** The server used 99% of a core, fell 12–14 seconds behind and resent about twice as many packets as it first sent. That does not establish a server limit. At 1,152 with two client processes the server collapsed in the same way, and the same count passes with four. Late acknowledgements can therefore start this spiral. These trials do not show whether the server or the clients fell behind first.

## Limits of these results

- **Network allowance.** 960 and 1,152 transmit above the [1.562 Gbit/s instance baseline](EC2.md#checks-on-the-setup) and depend on burst credits. No ENA allowance counter rose on any host. Five minutes does not show that these counts hold indefinitely. 864 stays just below the baseline.
- **Delivery time.** The pass rule covers server dispatch and exact delivery. The client process whose first player loses a fragment every 13 ticks completes its slowest ticks late: its whole-tick p99 was 34.551–36.373 ms in the long runs.
- **Send buffer size.** Only the default and 16 MiB were tested here. The smallest sufficient size is unknown.
- **Shared worker machines.** With four client processes, interface counters on a worker cover both of its processes. Do not add them up.
- **Several changes since the first study.** Snapshot format, batching, interleaved reads and buffer sizes all differ from the [first EC2 study](EC2.md). The gain cannot be credited to one of them.

## Next

1. Let the server request its send buffer, as `--receive-bytes` does for receives, and survive a full one.
2. Limit resends when a client falls behind, so one slow client cannot overload the server.
3. Repeat 1,440 with more client capacity, and add 1,296.

## Environment

Three `c7i.xlarge` instances (Intel Xeon Platinum 8488C, 4 vCPUs) on separate racks in `us-east-2a`, Ubuntu 24.04, kernel 7.0.0-1021-aws, on December 27, 2026. The lab ran for one hour, cost roughly $0.55 and was destroyed.

All trials used [`grid16`](SNAPSHOTS.md), [batches of 32](BATCHING.md), [up to 64 reads between sends](INTERLEAVING.md) and a 1 MiB receive request, which Linux doubles to 2 MiB. The workload is unchanged: seed 2026, two-tick input lead, 3–7 ms of added downstream delay and one suppressed fragment every 13 ticks.

The engine was built from the working tree based on `674e8cf`, before it was committed. The revisions in the evidence are local snapshots that are not in the project history. The bundle hashes identify the exact sources. The four-process runs changed only the Python runner and one scoring check, which now expects four client processes to come from two addresses.

The [evidence](results/ec2-capacity) holds a sanitized summary and the scored archive of each series. Raw captures and HTML reports stay in `build/m84-ec2` on the operator's machine.

## Reproduce

Follow the [lab guide](../infra/aws/README.md) for setup, cost and cleanup. Commit first: the runner builds from a commit and refuses to score with different local Python.

```sh
capacity() {
  python3 -B tools/run_distributed_benchmark.py --key "$HOME/.ssh/siege-lab" \
    --receive-bytes 1048576 --send-batch 32 --drain-limit 64 --snapshot-format grid16 \
    --server-send-default 16777216 --workers 4 "$@"
}
capacity --players 960 1152 1440 --out build/aws-short
capacity --players 960 1152 --ticks 18000 --isolate --out build/aws-long
```
