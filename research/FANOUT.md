# Milestone 8 · Dispatch, recovery and sustained bandwidth

**1,632 players passed all three short trials. The measured sustained link rate was 1.56 Gbit/s.** A five-minute run at 1,440 players passed before bandwidth calibration. The repeat after calibration stopped on a temporary socket send failure. This distinction matters when sizing the server for a sustained breach.

[Open the interactive comparison](results/ec2-fanout/comparison.html) to inspect timing, delivery failures and the bandwidth transition.

## Conditions

One authoritative server and three load generators ran on four rack-separated `c7i.xlarge` instances in `us-east-2a` on December 27, 2026. Each had four vCPUs, an Intel Xeon Platinum 8488C and Linux 7.0.0-1021-aws. Six client processes shared the three worker machines except in the explicit two-process control. Only the server sends snapshots. Every client still reconstructs the whole roster every tick.

The [strict contract](../ROADMAP.md#measurement-contract) requires dispatch p99 **below 25 ms** from the scheduled cutoff through the last initial send. Missed inputs, replay differences, missing remote updates or missing ACKs fail a trial, including during warm-up. The ACK deadline is exclusive at 50 ms. Capacity trials used seed 2026, 60 Hz, a two-tick input lead, 3–7 ms downstream delay and one suppressed fragment for player 12 every 13 ticks. The server used a 16 MiB send default, a 1 MiB receive request, batches of 32 and up to 64 reads between batches.

Short runs measured 600 ticks after 60 warm-up ticks. Rows show the range of **per-run** p99 values across all completed runs, including failures. Rates come from host interface counters and include startup and drain. CPU uses one core as 100%. See the [trial tables](results/ec2-fanout/tables.md) and [scored captures](results/ec2-fanout).

The lab ran about 48 minutes from provisioning through cleanup. Terraform removed all 20 managed resources, and follow-up checks found no active lab instances or tagged volumes. The [lab guide](../infra/aws/README.md) rate implies roughly $0.58 before storage, applicable transfer and taxes. This is an estimate.

## What changed at 1,440 players

| Configuration | Pass | Dispatch p99 ms | Server CPU | TX Gbit/s |
| --- | ---: | ---: | ---: | ---: |
| Prioritized post-fanout retries, one sender, grid16 | 2/3 | 22.624–25.024 | 93% | 4.02 |
| Add up to eight early retries | 2/3 | 24.276–26.381 | 93–94% | 4.04 |
| Early retries and two senders, grid16 | 3/3 | 12.972–13.177 | 120–121% | 4.04 |
| Early retries and one sender, delta8 | 3/3 | 16.386–18.081 | 73% | 2.25 |
| Early retries and two senders, delta8 | 3/3 | 11.401–11.584 | 89–91% | 2.25 |

All five configurations verified every update and ACK. The two failed runs exceeded the dispatch target. Both parallel rows use two persistent senders on **one bound UDP socket**. The simulation thread retains input sealing, ACK processing and repairs. Both senders borrow the same immutable frame. Compare each parallel row with its single-sender equivalent. The extra CPU bought a shorter dispatch tail.

The [delta format](NETWORKING.md#shared-delta-baseline) encodes signed 5 mm offsets against a shared, verified absolute snapshot. Across 660 ticks at 1,440 players it reduced initial UDP datagrams from 4,751,950 to 3,046,990 (35.9%) and application payload from 5,635,812,700 to 3,122,701,660 bytes (44.6%). Both counts exclude repairs. Every run reached the same final checksum, `11180849575478200720`. Absolute anchor ticks still send a full grid16-sized frame.

### Which losses to repair early

The first selector treated a missing ACK near four received ones as a likely loss. In the serial grid16 comparison, the affected worker's p99 time to verify the last player in a tick fell from 41.335–42.460 to 25.593–28.175 ms. Its clock is estimated from the server exchange. The server measures ACK deadlines directly. Early work counts inside dispatch.

The initial rule also used all eight slots on all 659 eligible ticks. The [retained rule](NETWORKING.md#repairs-before-fanout) requires an isolated hole within 16 roster positions in either direction and remembers a late client at the early pass for four ticks. It never consults the injected target to make that decision.

| Two senders, grid16 | Early snapshots per run | Early pass mean µs | Dispatch p99 ms | Affected worker p99 ms |
| --- | ---: | ---: | ---: | ---: |
| First selector | 5,272 | 129–136 | 12.972–13.177 | 24.497–24.576 |
| Retained selector | 88–105 | 13–15 | 13.123–13.801 | 24.843–25.130 |

Both passed three runs. The retained selector covered 150/150 induced losses early and reduced the extra traffic substantially. It did not improve dispatch p99 in this comparison. The remaining early sends may include genuine loss and delayed ACKs. The counters cannot distinguish them.

### Two-process stress control

The [previous 960-player test](CAPACITY.md#resend-limit) put half the roster on each client process. Repeating that setup with the revised priority order produced zero strict passes. Every server input arrived in these runs.

| 960 players, grid16, one sender | Pass | Dispatch p99 ms | Missed ACKs per run |
| --- | ---: | ---: | ---: |
| Unlimited post-fanout repairs | 0/3 | 21.705–25.811 | 180,833–302,668 |
| Limit of 60 with priority | 0/3 | 9.685–10.495 | 2–41 |
| Same limit, up to eight early | 0/3 | 10.074–10.251 | 32–36 |

The limit protected dispatch. Under sustained client delay the new rule rarely saw an isolated gap and covered only two of 150 induced losses early. Increasing the number of client processes remains important.

## Short-run boundary

All these runs use the retained selector, two senders, delta8 and six client processes. Counts within each series ran in reverse order on alternate repeats. No ENA allowance counter rose during these series.

| Players | Pass | Dispatch p99 ms | Server CPU | TX Gbit/s | First observed failure |
| ---: | ---: | ---: | ---: | ---: | --- |
| 1,440 | 3/3 | 11.332–11.815 | 89–90% | 2.23–2.24 | None |
| 1,536 | 3/3 | 14.047–14.430 | 97–99% | 2.54 | None |
| 1,632 | 3/3 | 14.970–15.315 | 103–106% | 2.86–2.89 | None |
| 1,728 | 2/3 | 16.567–17.994 | 113–114% | 3.31–3.35 | 41 missing ACKs in one run |
| 1,920 | 0/3 | 22.722–23.210 | 140–142% | 4.23–4.24 | Missing ACKs, receive-buffer drops on both sides, missed inputs in two runs |

**1,632 was the largest count to pass three short trials.** All nine runs at 1,440, 1,728 and 1,920 met the dispatch target. At 1,920 at least one client process used 97.7% of a core in each run. Retries and client backlog grew sharply. At 1,728, repair deferrals ranged from 18,722 to 61,639. The counts give a bracket for this workload. The test did not isolate a server CPU limit.

### Five minutes at 1,440

One 18,000-tick run after 60 warm-up ticks passed. Dispatch was **6.648 / 9.912 / 11.424 ms** at p50 / p95 / p99 and peaked at 13.308 ms. All 26,006,400 ACKs arrived on time. All 1,389 induced losses were sent early, no resend was deferred, and every input and remote update matched the replay. The first worker's slowest verification on a loss tick was 29.261 ms after cutoff. The early pass cost 9.5 µs on average.

The [previous 1,440-player experiment](CAPACITY.md#higher-counts) passed two of three long runs. This single repeat exercises the failure mode over the same duration. It used 2.343 Gbit/s and no bandwidth allowance counter increased, so it demonstrates a burst result only.

## Sustained outbound bandwidth

The [private calibration](../tools/ec2_link.py) ran after the burst trials on the same lab. Three workers pulled TCP data from the server over private addresses in one Availability Zone. Each used three parallel streams. No Siege match ran concurrently. TCP is a link measurement only.

| Interval from calibration start | Aggregate receiver throughput | Observation |
| --- | ---: | --- |
| First 526.57 seconds | 12,480.3–12,481.7 Mbit/s | Burst rate |
| Next 5.06 seconds | 10,144.6 Mbit/s | The transition fell within this sample |
| Final 91.14 seconds | 1,559.6–1,559.9 Mbit/s | Sustained rate |

The last 18 intervals averaged 1,559.7 Mbit/s against 1,562 Mbit/s reported by the EC2 instance-type API. The server's [ENA outbound bandwidth allowance counter](https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/monitoring-network-performance-ena.html) increased in every interval, including during burst. No host reported packet-rate or inbound bandwidth pressure. The rate change and the counters together are consistent with [exhausting outbound burst credits](https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/ec2-instance-network-bandwidth.html). The calibration did not read a credit balance. The initial 526.57 seconds followed other trials and should not be used to predict the burst duration of a fresh instance.

The [five-second samples](results/ec2-fanout/allowance.jsonl) include elapsed microseconds, byte deltas and ENA counter deltas. The first host is the server. A counter increment measures allowance pressure and does not directly count lost game packets. Credits may recover during pauses, so each subsequent game trial also records ENA counters separately.

### UDP after calibration

| Players | Measured duration | Pass | Dispatch p99 | Server TX | Server outbound allowance events |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 1,440 | 60 s | 1/1 | 11.257 ms | 2.326 Gbit/s | 0 |
| 1,440 | 300 s planned | 0/1 | Incomplete | — | 22,253 |
| 1,200 | 180 s | 1/1 | 10.315 ms | 1.650 Gbit/s | 0 |
| 1,152 | 60 s | 1/1 | 8.551 ms | 1.475 Gbit/s | 0 |

At 1,440 the second match stopped during initial fanout on tick 10,116, about 169 seconds in. The server reported `EAGAIN` with a 16 MiB send buffer. Every sealed input through tick 10,115 arrived. No repairs were deferred through tick 10,112. The next three ticks deferred 303, 742 and 1,172 retries. The host also recorded 35 UDP receive-buffer drops, one send error and zero packet-rate allowance events. The outbound counter covers the full attempt, so the trace cannot order its increments against individual sends. The result shows bandwidth pressure and socket backpressure in the same run. The sender still terminates on temporary send failure.

The interrupted run left time for burst credits to recover while clients finished. At 1,200, steady delta8 game payload alone requires 1.583 Gbit/s before UDP/IP headers and repairs. The three-minute pass therefore depends on exceeding the measured baseline. At 1,152, the corresponding payload is 1.443 Gbit/s. These estimates average one absolute frame and nine offset frames per ten ticks at 60 Hz. They include each 34-byte fragment header and exclude startup and deliberate loss.

The [second private calibration](results/ec2-fanout/recheck.jsonl) returned to the lower plateau before the last UDP trial. Each game ran alone. Use the measured receiver rate and game results together. The highest count that can pass indefinitely remains open.

**1,152 players fit inside the measured link allowance for one minute.** Dispatch p50 / p95 / p99 was 4.732 / 7.474 / 8.551 ms. Every input, update and ACK arrived. The server and workers recorded zero UDP buffer drops and zero bandwidth allowance events. A single one-minute observation does not establish a long-run player ceiling.

## Reproduce

Use the [lab setup and cleanup guide](../infra/aws/README.md) with three worker machines. Enable `TF_VAR_link_test=true` before planning if measuring the outbound allowance. Keep the lab timer within the approved budget and leave time for teardown. Pin a commit containing the engine and scorer together.

```sh
run_siege_trial() {
    python3 -B tools/run_distributed_benchmark.py --key "$HOME/.ssh/siege-lab" \
        --receive-bytes 1048576 --server-send-default 16777216 --send-batch 32 \
        --drain-limit 64 --workers 6 --snapshot-format delta8 --fanout-threads 2 \
        --early-repairs 8 --warmup 60 "$@"
}
run_siege_trial --players 1440 1728 1920 --ticks 600 --repeats 3 --out build/scale
run_siege_trial --players 1536 1632 --ticks 600 --repeats 3 --out build/middle
```

Override one flag at a time with `--fanout-threads 1`, `--early-repairs 0` or `--snapshot-format grid16`. For the two-process stress control add `--players 960 --workers 2 --fanout-threads 1 --snapshot-format grid16`. Set `--repair-limit 0` to remove the retry cap. Each invocation needs a fresh output directory.

The [source archive builder](../tools/run_distributed_benchmark.py) excludes infrastructure, credentials, local assets and Git history. The local snapshots used in this study have parent `f4ac303`. Their commit IDs are local to the benchmark machine. The [evidence manifest](results/ec2-fanout/summary.jsonl) records source bundle digests, settings, per-host counters and recording checksums. The working branch stayed at its original commit.

| Archive name | Implementation |
| --- | --- |
| `priority`, `early`, `parallel`, `delta`, `combined` | Initial selector comparison. `priority` disables the early pass. |
| `isolated`, `scaling`, `capped`, `unlimited` | Stricter selector with post-selection loss coverage. Both 960-player controls disable the early pass. |
| `capped-early`, `middle`, `five-minute`, `link-*` | Same server and client implementation with updated archive checks and tick viewer. |

View a trial without an AWS account by decompressing the archive and running the local scorer. The **Next early repair** button advances to the next pre-fanout resend. Select a delta tick to see the exact baseline used.

```sh
mkdir -p build/udp
gzip -dc research/results/ec2-fanout/scaling-series-6.jsonl.gz > build/udp/scale.jsonl
python3 -B tools/baseline_report.py build/udp/scale.jsonl --html build/udp/scale.html
```
