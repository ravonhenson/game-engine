# Independent-host baseline on EC2

**No sustained player count is established for the default settings.** 144 players passed every 11-second trial but only 2 of 6 five-minute trials, so it is not sustained. 128 passed all six short trials and its only completed five-minute trial. The study was stopped there at the operator's request, with five trials at 128 outstanding.

**Dispatch time was never the limit.** The slowest dispatch p99 in any completed trial was 4.27 ms, against a 25 ms budget. All 48 failures with default settings have one cause: the server process exits when its UDP send buffer is full.

**With both server socket buffers raised to 4 MiB, all 24 trials from 288 to 432 players passed.** Those were 11-second trials in a separate experiment. They are a tested bound, not a sustained capacity.

## Results

Pass counts by worker count. Each short trial has 60 warm-up and 600 measured ticks. Dispatch p99 gives the range over completed runs. [Per-run p50, p95, p99 and maximum](results/ec2/tables.md) are listed separately.

| Settings | Players | 1 worker | 2 workers | Dispatch p99 ms |
| --- | ---: | ---: | ---: | --- |
| Default | 64 | 3/3 | 3/3 | 1.254–1.309 |
| Default | 128 | 3/3 | 3/3 | 1.369–1.432 |
| Default | 144 | 3/3 | 3/3 | 1.358–1.479 |
| Default | 160 | 2/3 | 1/3 | 1.741–1.922 |
| Default | 176 | 1/3 | 0/3 | 1.961 |
| Default | 192, 256 | 0/6 | 0/6 | none completed |
| Default | 288, 320, 336, 432 | 0/12 | 0/12 | none completed |
| Default, 5 minutes | 144 | 1/3 | 1/3 | 1.420–1.523 |
| Default, 5 minutes | 128 | 1/1 | not run | 1.406 |
| Send 4 MiB | 288, 320, 336, 432 | 0/12 | 0/12 | 2.337–4.252 |
| Send and receive 4 MiB | 288, 320, 336, 432 | 12/12 | 12/12 | 2.347–4.267 |

In the short trials 144 is the highest clean count, 160 is the first failing count, and no lower count failed. Counts between 145 and 159 were not tested. The five-minute runs show that the short boundary is optimistic.

## What stops the server

**First limit: the send buffer.** Every default-settings failure ends with `UDP sendto: Resource temporarily unavailable`, and the kernel counted exactly one send-buffer error in each. The server sends a whole tick in one burst without blocking and treats a full buffer as fatal. At 288 players and above most exits came within the first 20 ticks. At 144 they came at roughly ticks 250, 7,500, 8,100 and 10,600. Tick numbers are estimated from datagram counts because the server exits before writing its trace.

Raising only the server's send buffer removed these exits in all 24 trials, which supports the send buffer as the cause. Why completions are sometimes late was not measured. Delayed transmit-completion processing is a hypothesis.

**Second limit: the receive buffer.** With only the send buffer enlarged, all 24 trials ran to the end and lost inputs. Server UDP drops matched missed commands, apart from a few extra drops in some runs. From 320 to 432 players the server kept about 221 commands per tick whatever the roster size. That fits one burst of inputs arriving during the send pass and overflowing a 212,992-byte buffer. It also agrees with the [Linux bridge result](RECEIVE.md). Enlarging both buffers removed the loss.

**Next limit: not found.** At 432 players with both buffers enlarged, the first send pass took about 2.5 ms of a 3.1 ms mean dispatch.

## Checks on the setup

- **Load generators.** No worker sent a late batch, dropped a received packet or had an overdue fragment in any trial. The smallest send margin after the clock allowance was 27.966 ms of 33.333 ms. Peak worker CPU was 48% of one core.
- **Server.** Peak process CPU was 22% of one core. Every tick kept at least 7.754 ms of receive time.
- **Link.** The highest server transmit rate was 726 Mbit/s, 46% of the 1.562 Gbit/s instance baseline. All ENA allowance counters stayed at zero on every host.
- **Clock.** The largest measured uncertainty was 344 µs and the largest endpoint shift was 264 µs. Dispatch uses only the server clock.
- **Queue growth.** The three completed five-minute runs show none. Mean dispatch in the last third was within 1% of the first third.

## Limitations

- Sustained capacity is unresolved for both default and enlarged buffers. Only 144 players has a full set of five-minute trials.
- The operator stopped the study during the second 128-player confirmation trial. That trial has no result and is not scored. The generated summary labels it an infrastructure failure because it has no archive. The hosts did not fail.
- Trials that exit early have no dispatch percentiles, so timing at failing counts reflects survivors only.
- The hosts are VMs on separate racks in one zone. AWS controls the physical machines and switches.
- Host CPU and ENA counters cover a whole series, not single trials, except in the five-minute runs.

## Environment

The study used three `c7i.xlarge` instances (Intel Xeon Platinum 8488C, 4 vCPUs, 8 GB) in `us-east-2a` with Ubuntu 24.04 and kernel 7.0.0-1021-aws, on 27 December 2026. It ran for 67 minutes and cost about $0.62. The lab was destroyed afterwards.

The [sanitized evidence](results/ec2) holds a per-trial summary and the scored archive of each series. Unzip an archive to open it with the [report tool](../tools/baseline_report.py). Raw logs, traces and HTML reports stay in `build/m7b-ec2` on the operator's machine.

## Next experiment

Run five-minute trials with both server buffers enlarged, starting at 432 players and moving up. That shows whether the 432 result is sustained and which resource limits the server next. The engine should also survive a full send buffer rather than exit.

An earlier launch attempt the same day failed because the account was on the AWS Free plan. It started no instances.

## Protocol

Written before the first launch. The amendments are dated by the results that prompted them.

The engine, protocol and scoring code are pinned at `dfabdda089c3f9ae228f03fff30c359cfe1daed0` for every trial. The [measurement contract](../ROADMAP.md#measurement-contract) and [baseline workload](BASELINE.md#reproduce-the-experiment) are unchanged: 60 Hz absolute schedule, seed 2026, two-tick input lead, 3–7 ms added downstream delay, one suppressed fragment every 13 ticks and default socket buffers. A trial passes with dispatch p99 below 25,000 µs over the measured ticks and exact delivery over every tick. A count is clean for a worker configuration at 3/3.

1. **Smoke.** 8 players with one and two workers. Both must pass.
2. **Sweep.** 288, 320, 336 and 432 players × one and two workers × three repeats, 600 measured ticks. All 24 trials count.
3. **Transition.** If 432 is clean for either configuration, extend to 528, 576, 624 and 720. Then test the midpoint, rounded to a multiple of 16, between the highest clean count and the first failing count until they are 16 apart or the time budget runs out. Same trial length and repeats.
4. **Confirmation.** At the highest count that is clean with both worker configurations and has no failure below it, run three isolated trials per configuration with 18,000 measured ticks, five minutes each. If any fails, step down to the next lower clean count and repeat once if time allows.
5. **Receive buffer, separate from the baseline.** Only if a failing trial shows server UDP buffer drops. At the first failing count, alternate the server's `net.core.rmem_default` between its default and 425,984 bytes for three pairs. That equals the effective size in the [bridge experiment](RECEIVE.md#controlled-receive-buffer-comparison).

**Amendment, 27 December 2026, after the sweep and before any later run.** All 24 sweep trials failed because the server exited with a full send buffer. The rules above only extended upward. The study therefore continues downward:

- Run 64, 128, 192 and 256 with the same trial length, repeats and both worker counts. Apply the step 3 midpoint rule between the highest clean and first failing counts, then step 4.
- **Prediction.** Linux charges roughly 2.3 KB of the 212,992-byte send buffer for each full snapshot datagram, so about 92 fit before the network card must report completed sends. Rosters whose whole burst fits should never fail. Larger ones should fail intermittently, depending on completion timing.
- **Send buffer, separate from the baseline.** Raise only the server's `net.core.wmem_default` to 4 MiB and repeat the original 288–432 sweep. If the send buffer is the cause, `UDP sendto` exits disappear and the next limit becomes visible.

**Second amendment, after the send-buffer comparison and before the confirmation runs.** Enlarging the send buffer removed every `UDP sendto` exit from 288 to 432 players, and all of those trials then lost inputs to a full server receive buffer. Step 5 is therefore replaced by one run that sets both `net.core.wmem_default` and `net.core.rmem_default` to 4 MiB on the server and repeats the 288–432 sweep. It stays separate from the baseline. Confirmation runs at 144 with default settings.

**Third amendment, after confirmation failed at 144 and before stepping down.** Step 4 allows one step down, to 128. A 128-player burst also exceeds the roughly 92 datagrams that fit in the send buffer, so it may fail for the same reason. If any trial at 128 fails, use the remaining lab time for three five-minute trials at 64 with one worker, where the whole burst should fit. That would cover one worker configuration only.

Compare the first and last third of each confirmation run for dispatch time and worker backlog. A rising trend means the count is not sustained, even if p99 passes.

## Expectations to test

These are predictions from local data and AWS limits.

- **Link rate.** Snapshot bytes grow with N². Scaling the [local payload rates](BASELINE.md#where-the-time-went) gives about 0.75 Gbit/s at 432 players and 1.33 Gbit/s at 576. Headers push 624 past the 1.562 Gbit/s instance baseline. Short trials above it can borrow burst credits, so only the long runs speak to sustained load there.
- **Send buffer.** A tick's snapshots leave in one burst. The server sends without blocking and exits if the socket's send buffer is full. Loopback and the bridge deliver synchronously and could hide this. On EC2 it would appear as an incomplete trial with `UDP sendto` in the server log.
- **Receive buffer.** The bridge lost commands to a full 212,992-byte server buffer at 336 players. If that carries over, failures will coincide with server `RcvbufErrors` and not with worker drops or late sends.

## Tooling decisions

- The runner takes the pinned commit by hash and refuses to score with different local Python. No engine or measurement code changed.
- Bootstrap disables Ubuntu's background package updates. They could otherwise start during trials.
- Long trials run as isolated series. Roles have no barrier between trials, so an early exit in a long run could push later trials past the 30-second join window.
- The self-termination timer is configurable. The runner checks the remaining time before each series.
- Lost SSH sessions and capture timeouts stop the study as infrastructure errors after evidence is collected. They are never scored as game results.
