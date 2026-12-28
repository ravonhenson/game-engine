# Milestone 8.5 · Capacity on EC2

**1,152 players passed all three five-minute trials on separate machines.** So did 864 and 960. No passing trial missed a command or dropped a packet at the server. The slowest dispatch p99 was 11.460 ms against the 25 ms budget.

**The passing setup needs a larger server send buffer.** With the default 212,992 bytes, 960 players failed 0/3. The server still stops the match when that buffer fills. These runs raised it to 16 MiB through the operating system.

**1,296 players also passed 3/3 five-minute trials, in a [follow-up](#follow-up-more-load-generators-and-a-resend-limit) with a third worker machine.** 1,440 passed 3/3 short trials and 2/3 long ones. Its earlier failures came from the load generators.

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

**1,440 players.** The server used 99% of a core, fell 12–14 seconds behind and resent about twice as many packets as it first sent. That does not establish a server limit. At 1,152 with two client processes the server collapsed in the same way, and the same count passes with four. Late acknowledgements can therefore start this spiral. The follow-up below settles it: with six client processes, 1,440 passes short trials even without a resend limit.

## Follow-up: more load generators and a resend limit

A second lab the same day added a third worker machine and ran six client processes. Other settings are unchanged unless stated. [Per-run results](results/ec2-resends/tables.md) and [archives](results/ec2-resends) are separate from the first set.

### The fifth fragment

One extra player moves `grid16` from four fragments to five. Six short trials of each count alternated in one series, and all 12 passed.

| Players | Fragments | Datagrams per tick | Fanout p50 ms | Dispatch p99 ms | Server CPU |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1,152 | 4 | 4,608 | 7.983–8.784 | 11.555–12.028 | 61–65% |
| 1,153 | 5 | 5,765 | 10.857–11.049 | 13.890–14.408 | 73–74% |

The snapshot payload grows by about 1%, while datagrams grow by 25%. Typical fanout grows by about 2.4 ms, or 28%. At this size the number of datagrams sets the cost, not the bytes.

### Higher counts

| Players | Trial | Pass | Dispatch p99 ms | Slowest tick ms | Server CPU | Transmit Mbit/s |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| 1,296 | Short | 3/3 | 16.300–16.855 | – | 83% | – |
| 1,440 | Short | 3/3 | 22.216–23.402 | – | 91% | – |
| 1,440, no resend limit | Short | 3/3 | 21.733–22.099 | – | 90–91% | – |
| **1,296** | **Five minutes** | **3/3** | 16.445–16.615 | 21.763 | 85% | 3,442 |
| **1,440** | **Five minutes** | **2/3** | 21.855–22.995 | 29.754 | 93% | 4,219 |

The prediction written before launch said 1,440 would fail from server work alone, with fanout p99 near 17 ms. Fanout p99 was 19–20 ms, yet short trials passed because typical ticks fit in the frame. In the long runs about one tick in five took longer than the 16.67 ms frame. The server caught up each time and mean dispatch did not grow.

The failed 1,440 trial missed one acknowledgement out of 26,006,400. Every client had every update. On tick 15,561, where the test suppresses a fragment, the resend waited behind the next tick's fanout and completed the snapshot 50.9 ms after its cutoff. The acknowledgement deadline is 50 ms. The resend limit deferred nothing in that run. **At 1,440 the time left to recover a loss is the weak point.**

### Resend limit

The server used to resend every unacknowledged snapshot at both later cutoffs. It now resends at most `--repair-limit` whole snapshots per simulated tick. The default is one sixteenth of the roster, at least 32, and zero removes the limit. The [acknowledgement deadline and scoring](NETWORKING.md#recovery-and-convergence) are unchanged. A snapshot that is never acknowledged still fails the trial.

These trials deliberately used too few client processes. At 1,152 both processes used 98% of a core.

| 1,152 players, 2 processes | No limit | Limit 72 |
| --- | ---: | ---: |
| Strict pass | 0/3 | 0/3 |
| Dispatch p99 | 5,912–6,323 ms | 12.457–12.754 ms |
| Missed commands per trial | 739,584–743,040 | 0 |
| Resent datagrams per trial | about 6,030,000 | 203,616 |

The limit keeps the server on schedule and accepting every command while clients stall. It does not make an overloaded client pass.

At 960 with two processes the client is only sometimes overloaded. No limit passed 9 of 11 trials, limit 60 passed 9 of 11 and limit 120 passed 3 of 3. The pass rates do not separate the settings, but the failures differ. Without a limit, a client process collapsed and about half of all acknowledgements were lost. With the limit, each failure missed **one** acknowledgement of 633,600.

**The first version of the limit caused those two misses.** Both fell on ticks with a suppressed fragment, during a burst of late acknowledgements from slow clients. That version sent second attempts before first ones and could not tell the real loss from slow clients. The real loss waited for its second attempt and completed after 53.7 and 55.6 ms.

The order has since changed. Players who usually acknowledge on time go first, and a first attempt goes before a second. A record of late acknowledgements fades over several ticks, so a client that is late only sometimes still counts as slow.

**The first check of the new order used Mac loopback.** It used 200 players, a limit of 16 and one client process paused for 12 ms in every 18 ms cycle, in five alternating pairs. The subsequent [two-process EC2 control](FANOUT.md#two-process-stress-control) missed ACKs at 960. These were the Mac results for the process that was not paused.

| Order | Updates missed over 5 runs | Whole-tick p99 ms |
| --- | ---: | ---: |
| First version | 1 | 43–45 |
| Current | 0 | 28–29 |

That percentile falls on ticks with a suppressed fragment, so it measures recovery time. The five-minute 1,296 and 1,440 results used the first version, but nothing was deferred in any of them.

## Limits of these results

- **Network allowance.** Counts from 960 up transmit above the [1.562 Gbit/s instance baseline](EC2.md#checks-on-the-setup) and depend on burst credits. No ENA allowance counter rose on any host. Five minutes does not show that these counts hold indefinitely. 864 stays just below the baseline.
- **Delivery time.** The pass rule covers server dispatch and exact delivery. The client process whose first player loses a fragment every 13 ticks completes its slowest ticks late: its whole-tick p99 was 34.551–36.373 ms in the long runs.
- **Send buffer size.** Only the default and 16 MiB were tested here. The smallest sufficient size is unknown.
- **Shared worker machines.** With four client processes, interface counters on a worker cover both of its processes. Do not add them up.
- **Several changes since the first study.** Snapshot format, batching, interleaved reads and buffer sizes all differ from the [first EC2 study](EC2.md). The gain cannot be credited to one of them.

## Follow-up experiments

The [fanout study](FANOUT.md) repeats the 960-player control and tests early repairs, parallel sends and delta snapshots. Letting the server request its own send buffer and survive temporary send pressure remains open.

## Environment

Three `c7i.xlarge` instances (Intel Xeon Platinum 8488C, 4 vCPUs) on separate racks in `us-east-2a`, Ubuntu 24.04, kernel 7.0.0-1021-aws, on December 27, 2026. The lab ran for one hour, cost roughly $0.55 and was destroyed. The follow-up used four of the same instances for about 48 minutes, cost roughly $0.60 and was also destroyed.

All trials used [`grid16`](SNAPSHOTS.md), [batches of 32](BATCHING.md), [up to 64 reads between sends](INTERLEAVING.md) and a 1 MiB receive request, which Linux doubles to 2 MiB. The workload is unchanged: seed 2026, two-tick input lead, 3–7 ms of added downstream delay and one suppressed fragment every 13 ticks.

The engine was built from the working tree based on `674e8cf`, before it was committed. The revisions in the evidence are local snapshots that are not in the project history. The bundle hashes identify the exact sources. The four-process runs changed only the Python runner and one scoring check, which now expects four client processes to come from two addresses.

The [evidence](results/ec2-capacity) holds a sanitized summary and the scored archive of each series. Raw captures and HTML reports stay in `build/m84-ec2` and `build/m86-ec2` on the operator's machine.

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

For the follow-up, set `TF_VAR_worker_hosts=3` before planning. It needs 16 vCPUs of quota. Later options override earlier ones.

```sh
capacity --workers 6 --players 1152 1153 --repeats 6 --out build/aws-fragment
capacity --workers 6 --players 1296 1440 --ticks 18000 --isolate --out build/aws-high
capacity --workers 2 --players 1152 --repair-limit 0 --out build/aws-stall-unlimited
capacity --workers 2 --players 1152 --repair-limit 72 --out build/aws-stall-limited
```
