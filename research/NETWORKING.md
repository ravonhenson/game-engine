# Siege UDP reference protocol

Milestone 6.2 measures how a fixed, fully relevant roster receives authoritative state. Milestone 6.3 adds an optional [live battlefield](#live-battlefield) to observe and control one of those players. Milestone 6.4 lets separate headless [client groups](#independent-client-groups) split the roster across private IPv4 endpoints.

## Run a paired experiment

Build the [headless targets](../README.md#headless-build). With Python 3.9+ run the [study](../tools/network_study.py) from the repository root.

```sh
python3 tools/network_study.py --build build/headless --players 8 --ticks 120 --seed 2026 \
  --drop-every 7 --lead-ticks 2 --delay-us 1800 --jitter-us 1800
```

Open `build/headless/network-study/index.html`. The report contains both runs and works offline. Choose **Next injected drop** to select a lost fragment in both runs. Switch **Exact tick** to **Convergence** and compare which snapshot became usable first. The selection stays synchronized by client ID and simulation tick across the two runs. Each has its own clock origin.

Use a different `--out` directory to preserve each experiment. It contains the input trace, one CSV per server and client group, and the HTML report. Set `--drop-every 0` to disable injected loss. Delay and jitter default to zero. The two policies always run in the same order in this smoke study. Repeated runs with balanced ordering and warm-up belong to the capacity study.

To run the binaries directly, first record the workload and start the server.

```sh
./build/headless/breach --players 4 --ticks 120 --seed 2026 --record build/session.trace
./build/headless/siege_server --players 4 --ticks 120 --port 4040 --policy strict --drop-every 7
```

Within 30 seconds, run the client from a second terminal.

```sh
./build/headless/siege_client --replay build/session.trace --port 4040 --lead-ticks 2
```

The client defaults to driving all endpoints in one process. To use one process per player, run one copy per ID with `--player ID`. Each client process reports its own receiver set. Only a complete receiver set gives a whole-match percentile. Both binaries support `--trace FILE` for separate CSV outputs. Use `--port 0` on the server to request an available port.

## Independent client groups

Each worker controls a contiguous range starting at `--player`. The optional `--count` sets the range length. Each player still has its own socket and reconstructs every other player's state. Each worker verifies the entire recording before joining. Only the inputs for the assigned IDs leave that process.

Build the [headless binaries](../README.md#headless-build) on each machine. Use the same revision and recording on both workers. This example uses a server at `192.168.1.10`. Substitute the server's private IPv4 address. The supported ranges are 10/8, 172.16/12, 192.168/16 and 127.0.0.1. The server must own the selected address.

Generate the workload before starting the server. The trace is portable, so the same file can be copied to both workers.

```sh
./build/headless/breach --players 145 --ticks 120 --seed 2026 --record build/match.trace
```

Run the server, then start both workers within the 30-second registration window. The commands below go in three separate terminals. The workers run concurrently.

```sh
./build/headless/siege_server --bind 192.168.1.10 --port 4040 --players 145 --ticks 120 \
  --policy strict --drop-every 13 --drop-player 73 > server.txt

./build/headless/siege_client --server 192.168.1.10 --port 4040 --replay build/match.trace \
  --player 1 --count 72 --lead-ticks 2 --delay-us 3000 --jitter-us 4000 > left.txt

./build/headless/siege_client --server 192.168.1.10 --port 4040 --replay build/match.trace \
  --player 73 --count 73 --lead-ticks 2 --delay-us 3000 --jitter-us 4000 > right.txt
```

Collect the three logs and run `python3 tools/verify_match.py server.txt left.txt right.txt`. The [verifier](../tools/verify_match.py) checks the session, tick count, roster coverage, server ACKs, exact receipts, per-tick mismatch counters and final checksum. Overlapping ranges and missing players fail verification. Its exit status also enforces the server's dispatch p99 target. Each worker's whole-tick percentile only covers that worker's players. Combining those percentiles would lose the per-tick maximum across workers.

### Clock alignment

Without `--server` the client uses the shared loopback clock. Passing `--server`, even for 127.0.0.1, requests five timing samples on the first registered socket. Each probe has a 20 ms timeout. The server only answers its registered owner before the first cutoff.

For a probe sent at client time `c1`, received and answered at server times `s2` and `s3`, and received back at client time `c4`, the [start window](../apps/network/clock_sync.h) for server cutoff `S` is `[c1 + (S − s2), c4 + (S − s3)]`. This assumes nonnegative transit times and equal clock rates over the exchange. The worker uses the midpoint of the narrowest valid window. `clock_uncertainty_us` is half its width rounded up plus one microsecond for timestamp rounding. The worker aborts if all probes fail or the first input cannot be scheduled with sufficient lead.

The session ID and wire ticks stay on the server timeline. The client schedules inputs on its local monotonic clock and converts verification times back to the server timeline for CSV output. An estimated receipt before its cutoff counts as zero delay and increments `clamped`. **Dispatch p99 uses only the server clock.**

The [host study](RECEIVE.md) passes `--check-clock 1` to the server and every worker. After the last ACK interval the server freezes delivery accounting and answers only registered timing probes for 250 ms. Each worker repeats the five-probe exchange after finishing its normal receive loop. The closing window projects the same epoch back from the final sample. The midpoint difference is `clock_shift_us`. Add the two uncertainties to bound the endpoint change. This estimates drift between samples and cannot observe intermediate clock changes. These probes never adjust deadlines or extend the match.

For each input batch, `send_p99_us` measures scheduled send time through the last send call, including scheduling delays. `late_send_batches` counts batches whose last call finished at or after the estimated cutoff. Compare those with the server's missing-input count to check generator timing. Early sends can still arrive late or be lost.

### Isolated bridge check

The [bridge runner](../tools/udp_bridge.py) uses a local Docker image containing a Linux C++20 compiler, CMake 3.24+, Make and `hostname`. It compiles with networking disabled, then runs one server and two workers on an internal bridge. No ports are published. The test image used here was named `siege-m4-toolchain`. Supply the name of an installed image and a new output directory.

```sh
python3 tools/udp_bridge.py --image siege-m4-toolchain --out build/udp-bridge
python3 tools/verify_match.py research/results/udp-bridge/server.txt \
  research/results/udp-bridge/left.txt research/results/udp-bridge/right.txt
```

The [server](results/udp-bridge/server.txt) completed all 120 ticks with **5.119 ms dispatch p99** and 17,400 ACKs. Each snapshot needed two fragments. Nine injected losses on player 73 led to 18 repair datagrams. The [first worker](results/udp-bridge/left.txt) verified 1,244,160 remote updates and the [second](results/udp-bridge/right.txt) verified 1,261,440. Their startup uncertainty estimates were 23 µs and 9 µs. Both reached checksum `17929489914395795981`.

The three containers used separate IPv4 addresses on the same Colima Linux VM. This checks routing and group accounting. The [worker test](../tests/network_groups.py) also runs two worker processes with five player sockets over loopback UDP. Its separate [clock fixture](../tests/shifted_clock.cpp) runs the replay client with a virtual clock, shifts the server clock ahead by 9,000 seconds and drops the first probe. It checks the two-tick input lead, ACK and exact verification timestamp without depending on host scheduling. The [Milestone 7 study](RECEIVE.md) adds closing clock samples and per-namespace UDP counters. The [EC2 study](EC2.md) tested independent hosts. Sustained capacity with default socket buffers remains open.

### Replay and snapshot regressions in CI

The [baseline test](../tests/udp_baseline.py) changes player 25's blocked movement to neutral in the worker's recording at warm-up tick 51. All 1,920 snapshots must be acknowledged, every checksum must match and only tick 51 may differ. The dispatch sweep must reject that command. The test requests a 64 KiB server receive buffer for the 32-player burst.

This case and the [snapshot test](../tests/udp_snapshots.py) use real loopback UDP and a [shared test clock](../tests/snapshot_clock.cpp). Once the server and all active workers have drained their ready sockets, the [clock driver](../tests/udp_clock.py) advances them together by at most 250 µs and never past the earliest requested deadline. A scheduler pause during dispatch therefore cannot consume the next input window.

The snapshot test covers fragmentation, delta baselines, parallel fanout and loss recovery. It checks the score at 24,999 and 25,000 µs separately and verifies that a single missing input invalidates a run. Ignore virtual timings for capacity estimates. The baseline control matrix, regular server, clients and benchmark tools still use the [monotonic host clock](../networking/clock.cpp).

### Local regression at 320 clients

The updated Release binaries also replayed the 320-player workload twice on the M5, once with [one worker](results/udp-workers/split-1-1.txt) and once split between [IDs 1–160](results/udp-workers/split-2-1.txt) and [IDs 161–320](results/udp-workers/split-2-2.txt). Both ran 660 ticks with seed 2026, two-tick input lead, 3–7 ms downstream delay, strict recovery and a drop on player 12 every 13 ticks. Both used `--server 127.0.0.1` to exercise clock sampling.

All 67,372,800 remote updates verified in each run. Server dispatch p99 over all 660 ticks was [6.325 ms with one worker](results/udp-workers/split-1-0.txt) and [6.208 ms with two](results/udp-workers/split-2-0.txt). These single runs check compatibility. They do not establish a speedup or change the earlier capacity estimate.

## Authority and the tick timeline

1. The [client worker](../apps/network/client.cpp) validates the entire [BREACH1 recording](SIMULATION.md#trace-format) before joining. It extracts its commands and the expected world checksum per tick. The normal server receives only movement commands. The optional [benchmark modes](BASELINE.md) also load a recording before accepting players. Each client's replica is built entirely from received bytes.
2. The [server](../apps/network/siege_server.cpp) binds a unique source IP and port pair to each requested roster slot. All clients must agree on population and run length. After registration it schedules the first input cutoff 250 ms ahead on its monotonic clock. Each client group translates that deadline into local time.
3. The cutoff for tick `t` is `first + floor((t - 1) × 1,000,000 / 60)`. Tick zero is the spawn state. Clients target a specific tick and send on an absolute schedule, independently of snapshot arrivals. The default two-tick lead adds about 33.3 ms of intentional queue time. Use `--lead-ticks 1`, `2` or `3` to change it.
4. The server accepts the first valid command per player for the next four unsealed ticks. The application must read the datagram before its target cutoff. Wrong sessions, wrong endpoints, invalid movements, duplicates, stale and excessively early commands are rejected. A missing input becomes neutral movement and invalidates the reference trial.
5. At each cutoff the server seals inputs in player-ID order, steps once, publishes one immutable [historical state](SIMULATION.md#historical-position-queries) and encodes it once. Every endpoint receives the full roster, including itself. A delayed client never gates simulation progress. Catch-up ticks keep their original deadlines.

## Wire format v1

The [transport](../networking/udp.cpp) uses numeric IPv4 endpoints. Both applications default to loopback. The server accepts an explicit private interface, and headless clients can specify a private destination. Use a trusted network. The session is the first scheduled cutoff. Endpoint matching and the session tag do not authenticate a peer.

The [codec](../games/siege/protocol.cpp) writes integers in big-endian order. Every datagram starts with two ASCII bytes `SG`, a one-byte version `1` and a one-byte type. The numbers in parentheses below are byte widths.

| Type | Fields after the prefix |
| --- | --- |
| 1 Join | Client nonce (8), player ID (4), population (4), ticks (4) |
| 2 Start | Echoed nonce (8), player ID (4), session (8), policy (1, strict 0 or eventual 1) |
| 3 Input | Session (8), target tick (8), player ID (4), movement code (1, same 0–8 mapping as BREACH1) |
| 4 ACK | Session (8), verified tick (8), player ID (4) |
| 5 Snapshot fragment | Session (8), tick (8), state checksum (8), population (4), fragment index (2), positions (8 each) |
| 6 Clock probe | Session (8), player ID (4), client send time (8) |
| 7 Clock reply | Echoed probe fields (20), server receive time (8), server send time (8) |
| 8 Compact snapshot fragment | Same fields as type 5 with 4 bytes per position, up to 288 players |
| 9 Compact snapshot control | Same fields as type 8 with the original 144-player fragment limit |
| 10 Delta snapshot fragment | Same header as type 5, absolute positions at 4 bytes each or signed offsets at 2 bytes each, selected by tick |

The fixed roster makes each player ID implicit in the fragment index and position. In the default `full32` format, X and Z are signed 32-bit millimeters. A full fragment carries 144 players, or 1,186 bytes including its header, within a 1,200-byte UDP payload budget. The final fragment has the exact remaining length. No raw C++ structs, ECS handles or floating-point coordinates cross the wire.

For the [snapshot experiment](SNAPSHOTS.md), pass `--snapshot-format grid16` (type 8) or `--snapshot-format grid16-fixed` (type 9) to the server. Each axis is a signed 16-bit integer in units of 5 mm. The sender rejects off-grid positions. The receiver restores millimeters before checking the original state checksum. Updated clients identify the format from the packet type and require it to stay fixed for the session. The join handshake has no capability negotiation. Older clients require the default type 5.

A tick sequences each player's input stream. Session, tick and zero-based fragment index identify a snapshot fragment. Retries reuse that identity. ACKs confirm complete snapshots. There is no separate per-packet ACK window in v1. Four independent assembly slots accommodate reordering across the repair window. Duplicates never count twice. The client checks fragment bounds, coordinate ranges, the reconstructed state checksum and the independent trace checksum. An invalid replica fails the study.

### Shared delta baseline

Use `--snapshot-format delta8` for the strict-only experiment. Every recipient gets the same encoding, including on retry. The tick identifies the baseline without adding a field to the 34-byte header.

| Tick | Position encoding | Baseline |
| --- | --- | --- |
| 1, 2, 3 | Absolute, 288 players per fragment | None |
| 4–10 | Offsets, 576 per fragment | 1 |
| 11 | Absolute | None |
| 12–13 | Offsets | 1 |
| 14–20 | Offsets | 11 |

The pattern repeats every ten ticks. Tick 1 and every tenth tick after it are absolute anchors. The first two following ticks continue using the previous anchor, or carry absolute positions at startup. At the third cutoff the new anchor's ACK deadline has expired. A passing strict run therefore has a verified anchor at every recipient before its first dependent dispatch.

Each signed byte measures displacement on one axis in 5 mm units. Twelve ticks at 50 mm per tick require at most 120 units. The encoder checks both rosters, the baseline tick, the grid, bounds and signed range. A change that exceeds the contract fails explicitly. The decoder reconstructs full positions and checks the original checksum before publishing or acknowledging. Both sides retain two anchors by tick. Losing an offset frame leaves other deltas decodable. A fragment with no matching verified anchor is ignored until a repair. An unrecovered anchor fails strict delivery and the next absolute anchor allows decoding to resume. There is no per-client fallback or delta chain.

## Recovery and convergence

The [delivery window](../games/siege/replication.cpp) accepts an ACK for published tick `t` when the session and owning endpoint match and the server read time falls in `[cutoff(t), cutoff(t + 3))`. At 60 Hz the interval is 50 ms. The upper bound is exclusive even if the socket wait wakes late. Each player counts once per tick. This rule also expires the final frames when no newer snapshot will reuse their slots.

| Policy | After the initial full send |
| --- | --- |
| Strict | At the next two cutoffs, resend all fragments of each unacknowledged tick only to its missing recipients, up to the [resend limit](#resend-limit). Report failure if any required receipt is still unacknowledged after the final drain. |
| Eventual | Send newer self-contained snapshots. Only the final tick gets the same bounded repair attempts, since no successor can cover it. Every skipped exact tick remains visible. |

A newly verified state replaces the client replica if it advances the tick. A late repair can fill the immediate predecessor slot and the viewer's presentation buffer without moving the latest state backwards. A gap leaves the predecessor unavailable.

The three absolute formats need no baseline. Type 10 retains the [two anchors](#shared-delta-baseline) separately. The server keeps three encoded ticks, covering the first send and two retry opportunities. A missing ACK triggers a resend of the entire snapshot to that endpoint. After the second retry the server has one more tick interval to accept the ACK. The four client assembly slots allow partial snapshots to coexist. The 32-tick server history and presentation buffer serve gameplay and rendering. Neither extends the repair window.

### Resend limit

`--repair-limit N` caps how many whole snapshots the server resends per simulated tick. The default is one sixteenth of the roster and at least 32. Zero removes the cap. The final drain is exempt because it delays no later tick. The cap changes neither the ACK deadline nor scoring. A snapshot that is never acknowledged still fails strict delivery.

Players who usually acknowledge on time come first, then clients with a recent record of late ACKs. Within each group, first attempts go before second ones. When the cap cuts a tick short, the next tick starts from the first player left out. The trace column `repair_deferred` counts resends skipped each tick, and the scorer accepts a deferral only if that tick used its whole allowance. The [capacity study](CAPACITY.md#resend-limit) measures the effect.

### Repairs before fanout

`--early-repairs N` reserves up to 32 first attempts before the next tick's initial sends. Zero keeps the original schedule. A candidate must be the only missing ACK within 16 roster positions on either side, with at least four neighbors. It must also have a clean recent history at both the early and ordinary passes. Missing the early pass disqualifies that recipient for the next four ticks even if the ACK arrives before the ordinary pass. This keeps most in-flight tails out of the early pass. The selector sees ACKs and the rotating start index only. After the pass the server counts deliberately suppressed snapshots covered by these sends in `early_injected`.

The early pass draws from the same whole-snapshot budget, skips interleaved reads and counts inside dispatch. A recipient sent early skips that tick's post-fanout retry for that frame. Its final opportunity remains at the next cutoff. The trace records `early_us` inside `fanout_us`. The counts nest in order from `early_snapshots` to `repair_fresh` (age one) to `repair_snapshots` (both ages). The scorer uses the ages to reconstruct packet counts across absolute and delta frames and checks the terminal drain separately.

The deterministic loss fixture suppresses the first transmission of fragment zero to one client every K ticks. The server's `--drop-player` defaults to 1. The live launcher targets the watched player. The client can also defer snapshot processing by `--delay-us` plus a deterministic offset from zero through `--jitter-us`, keyed by tick, player and fragment. The combined maximum is 30 ms for this bounded test. The input and ACK paths use ordinary network timing. These fixtures exercise recovery and reordering without modeling an Internet connection.

## Live battlefield

After the [macOS graphics build](../README.md#macos-graphics-build), run the [launcher](../tools/live_battlefield.py). The first command opens a one-minute match. The second runs a five-second loss experiment and saves the first frame at or after 0.35 seconds plus a CSV.

```sh
python3 tools/live_battlefield.py --player 12
python3 tools/live_battlefield.py --player 12 --ticks 300 --policy eventual --drop-every 6 \
  --buffer-ticks 2 --lead-ticks 2 --capture build/live.png --time 0.35 --frame-trace build/frames.csv
```

Defaults are 64 players, 3,600 ticks, seed 2026, player 1, strict recovery, a lost fragment every 13 ticks and 3–7 ms of added downstream delay. For clean loopback use `--drop-every 0 --delay-us 0 --jitter-us 0`. To reuse an existing trace, start a matching server as above and run `./build/battlefield --live --replay build/session.trace --port 4040 --player 2`. The viewer drives all endpoints in the session.

| Control | Effect |
| --- | --- |
| Arrows | Take over the marked soldier. Left/right move along X, up/down along −Z/+Z. Release to stop. |
| Space | Resume recorded input, or return to idle in single-player endpoint mode. |
| P / I | Toggle predicted vs confirmed local position, and interpolated vs latest verified remote positions. Both switches affect presentation only. |
| WASD, Q/E, Shift, drag | Fly, descend/ascend, accelerate and look. Movement releases follow. |
| F / H | Toggle follow camera and diagnostics respectively. |
| T / O / Escape | Switch shading, toggle toon outlines or leave the match. |

The gold diamond identifies the local soldier. The mint ring shows the latest confirmed ground position. A correction turns the diamond pink for 300 ms. **TICK** is the most recent confirmed tick, **LEAD** is the number of sent ticks beyond it, and **NET** measures that tick's cutoff to receipt and verification for this player. **ERR** briefly shows same-tick correction distance in millimeters. The visible gap between the moving soldier and the ring also includes intentional input lead.

![Player 12 at the breach with a 35 mm prediction correction highlighted in pink](results/live-m63/correction.png)

### One player with headless bots

Run `python3 tools/live_battlefield.py --split --players 64 --player 12` on the graphics build. The viewer joins as player 12 with a single socket. Two headless groups own IDs 1–11 and 13–64. A player at the edge of the roster needs just one group. The controlled soldier starts idle. Arrow keys steer it and Space returns it to idle.

The launcher passes `--live --players 64 --ticks 3600 --player 12` to the viewer. The [player driver](../apps/network/player.cpp) starts with Siege's fixed spawn layout and uses verified UDP snapshots from tick 1. It keeps bounded prediction and assembly history. Only the bot processes need a recording. They use `siege_client --bots --replay FILE --player FIRST --count N` to send their assigned commands.

The [shared session](../apps/network/session.cpp) manages joining, input deadlines, fragment reassembly, duplicate ACKs and the final drain. Each [replica](../games/siege/include/siege/replication.h) owns one player's protocol state. The viewer and bots report final checksums under `player` and `bots`. These interactive runs cannot verify an independent replay checksum after the player changes the match. Keep them out of capacity studies.

### Prediction and interpolation decisions

- In the default replay mode, the [network worker](../apps/network/client.cpp) samples steering when sending a command. Other players follow their recorded commands. An independent world steps exactly the submitted inputs to check the resulting snapshots even when steering changes the original trace. The [viewer](../apps/battlefield/live.cpp) consumes the common spawn state and verified UDP snapshots. The checking world never supplies positions to draw after spawn. Rendering and socket work run on separate threads.
- The [predictor](../games/siege/prediction.cpp) moves only the local soldier against the last verified positions of the others. It uses the same integer movement, wall and collision rules as the server. Crowd motion can change which moves succeed. On a newer confirmation, compare the stored prediction for that tick with its authoritative position, restore the confirmed roster, retire commands through that tick and replay later local commands. An older repair cannot rewind the local player. If more than 32 commands are pending, show confirmed motion until a snapshot covers the missing history.
- The [feed](../apps/battlefield/live_feed.cpp) keeps 32 tagged snapshot slots because arrivals can skip or repair ticks. The remote playhead follows the 60 Hz cutoff clock, delayed by `--buffer-ticks` (0–8, default 2). Blend only between consecutive snapshots. A gap holds the latest available state at or before the playhead. Late repairs can fill the gap. **HOLD** signals a missing pair or suspended prediction. Increasing the buffer can reduce holds at the cost of more intentional display delay. The viewer plays through the final verified tick and excludes the wait for final ACKs from hold counts.
- `--frame-trace` records one row per rendered frame from the first cutoff. It includes the player ID, monotonic time, confirmed and sent ticks, cutoff and verification times, lower remote tick, blend fraction, local positions, correction and replay counts, latest confirmation error, holds and display modes. Tick zero has no network timestamps. Several confirmations can occur between frames. Use the receiver measurements below for delivery percentiles. The extra checking and rendering work in a live run can affect scheduling.

### Example under loss

These short Release runs on an Apple M5 with MoltenVK 1.4.2 exercised the viewer. Both used 64 endpoints, player 12 on recorded inputs, seed 2026 and 16 lost fragments. Each run produced 420 displayed frames. To repeat with a [Release build](BATTLEFIELD.md#reproduce), leave the controls untouched.

```sh
python3 tools/live_battlefield.py --build build/release --ticks 210 --player 12 --policy strict \
  --capture build/correction.png --time 0.35 --frame-trace build/strict.csv
python3 tools/live_battlefield.py --build build/release --ticks 210 --player 12 --policy eventual \
  --capture build/eventual.png --time 1.1 --frame-trace build/eventual.csv
```

| Policy and frame trace | Frames holding remote positions | Exact remote updates | Exact whole-tick p99 | Convergence whole-tick p99 |
| --- | ---: | ---: | ---: | ---: |
| [Strict](results/live-m63/strict.csv) | 18 | 846,720 / 846,720 | 26.888 ms | 25.148 ms |
| [Eventual](results/live-m63/eventual.csv) | 63 | 845,712 / 846,720 | Missing | 27.119 ms |

Both runs ended at checksum `14233886455620602673`. Player 12 needed two 35 mm corrections, at ticks 4 and 16. Strict recovery delivered all updates. Eventual recovery skipped 16 snapshots for one player, each containing 63 remote updates. The table reports receiver timings. These single runs have no warm-up or repetitions.

## How to read the measurements

**The target is server dispatch p99 strictly below 25 ms.** For each tick subtract the scheduled cutoff from the timestamp immediately after the server completes its first send pass for all players. This includes scheduling delay, input sealing, simulation, publication, serialization and UDP fanout. Pre-fanout repair work counts toward dispatch. Queuing before cutoff, post-fanout repairs, verification and rendering have separate timings. Repairs that delay a later tick still count against its original cutoff. At 60 Hz, a new tick starts every 16.67 ms. A 25 ms tail allowance cannot sustain 25 ms of work every tick.

Every timeline row is keyed by scheduled tick. Per-client verification time is recorded after assembly and checksum validation. Server ACK timing is separate. For each client and scheduled tick, the [scorer](../apps/network/delivery.h) computes both delivery contracts, regardless of which recovery policy was used.

| Measurement | Interval or aggregation |
| --- | --- |
| First input to publish | Earliest accepted input for the tick through publication, including intentional input lead |
| Dispatch | Scheduled cutoff through completion of the first send pass. A suppressed packet is counted as injected loss. Repairs are counted separately. |
| Exact | Scheduled cutoff to verification of that exact tick |
| Convergence | Same cutoff to the earliest verification of that tick or any newer one |
| Recipient p99 | Nearest rank over receiver-tick observations |
| Whole-tick p99 | Nearest rank over the slowest receiver per tick |

The client also counts receiver delays of 25,000 µs or more as late for comparison. Missing observations rank as infinite and appear separately from finite late arrivals. A missing exact snapshot costs N−1 logical remote updates. A complete trial requires N(N−1) × ticks exact remote updates for strict delivery. Convergence never credits a replacement to that exact total. A valid trial may still exceed the dispatch budget.

The first-input clock and the cutoff clock answer different questions. Keep both when comparing lead settings. The load process shares CPU time among its sockets and records O(N × ticks) observations. Check generator capacity, scheduler delays, socket limits, queue growth and sustained throughput before drawing scaling conclusions.

## UDP send batching

The server uses `--send-batch 1` by default. On Linux, values from 2 through 64 select nonblocking `sendmmsg` for snapshot traffic. Other platforms reject those values at startup. Start and clock replies always use `sendto`. The [paired experiment](BATCHING.md) holds the wire format and socket buffers fixed.

The server walks players and fragments in order, applying loss injection and repair ACK masks before filling a batch. Each entry borrows one encoded fragment and carries its own destination. Each batch ends at the selected size or the end of its frame. Dispatch ends after the last initial batch. Each repair frame has a separate batch sequence.

If the kernel accepts a prefix, the server accounts for that prefix and submits only the unsent suffix. A failed submission identifies the first unsent player and fragment. The counters `initial_calls` and `repair_calls` count successful submissions, including short ones. The corresponding `*_partial` counters count accepted prefixes shorter than the submitted list. A final, smaller batch accepted in full counts as a complete call. All totals include warm-up and the repair totals include the final drain.

### Parallel sends

`--fanout-threads K` defaults to one and supports up to eight senders including the simulation thread. Persistent workers each take the contiguous half-open roster range from `floor(N*i/K)` to `floor(N*(i+1)/K)`. All send through the bound socket, preserving the source endpoint. Each sender has a separate batch, partial-send cursor and counters. The main thread alone receives, updates ACK masks and sends repairs. Read gaps are measured against its own range.

The dispatch clock includes waking the senders and waiting for all of them. The server joins every in-flight task before reusing a frame or reporting a failure. Another range may complete after the first error. The incomplete tick still fails. Linux permits concurrent batched submissions. On macOS concurrent nonblocking writes to the same socket returned `EAGAIN` during testing, so the server serializes individual writes there.

## Interleaved reads

The server option `--drain-limit N` controls how much inbound work to do between outgoing groups. Zero disables it by default. Values from 1 through 256 bound the number of nonblocking receive attempts per gap. A group is one complete `sendmmsg` batch or 32 successful `sendto` datagrams. Each initial or repair frame starts a new group. A gap occurs only when another datagram remains in that frame. The server finishes any short submission first.

The [socket](../networking/udp.cpp) attempts one `recvfrom` with `MSG_DONTWAIT` per read. An empty socket, an interrupt or an unusable datagram ends this gap. The [server](../apps/network/siege_server.cpp) uses the ordinary endpoint, session and deadline checks at the actual read time. The command batch for the current tick is already sealed. Future commands can fill pending slots and ACKs can suppress repairs for recipients the server has yet to select. A retry for a recipient already selected can still go out.

The [study](INTERLEAVING.md) keeps the original cutoff, dispatch and completion timestamps. The chart separates read time from the rest of each pass. The raw CSV includes read time in the corresponding pass duration.

| Per-tick column | Meaning |
| --- | --- |
| `datagrams_read` | Datagrams returned during the regular receive window leading up to this cutoff |
| `drain_gaps`, `drain_full` | Read opportunities between sends and how many used their entire allowance |
| `drain_packets`, `drain_inputs` | Datagrams returned in those gaps and the subset accepted as fresh commands for future ticks |
| `initial_drain_us`, `repair_drain_us` | Time spent reading and handling packets during each pass, including checks that found the socket empty |

Read counters in the server summary cover the traced simulation ticks, including warm-up. The final repair-only intervals still process ACKs and have no simulation rows. A closed regular receive window can coexist with successful reads during fanout.

## Receive buffer sizing

`siege_server --receive-bytes N` requests `SO_RCVBUF` for the server socket only. Omitting the flag leaves the kernel default in place. Read `rcvbuf_bytes` in the server summary to check the effective size. The kernel may adjust or cap `requested_rcvbuf_bytes`.

Use `--receive-bytes SMALL --compare-receive-bytes LARGE` with the [bridge runner](../tools/udp_bridge.py) to compare two explicit requests. The [paired study](BUFFERS.md) fixes `--snapshot-format`, `--send-batch` and `--drain-limit` across both sizes. The runner and archive reader check that the larger request produces a larger effective buffer and that each effective size, the server send buffer and the worker receive buffers stay consistent. The runner leaves kernel settings alone. The original `--compare-receive-bytes LARGE` command still compares against the default and produces separate archives.

## Failed sends and scoring

The server retries interrupted system calls. It stops immediately on any other send failure, including temporary socket pressure. The `server_failure` line identifies the phase, dispatch tick, affected snapshot, player ID, zero-based fragment, error number, temporary status and effective socket buffers. Dispatch tick zero denotes a control exchange outside the tick loop. A repair can target a snapshot older than the dispatch tick.

With `--trace`, a row is complete only after that tick's initial send and scheduled repairs finish. Dispatch time still ends after the initial send. The baseline and sweep retain the completed rows under `partial_trace`. A failure during the final drain disqualifies the run even if every simulation row was written. No partial run receives a timing score. The [send failure test](../tests/send_failure.py) covers initial delivery, repair and drain using the real server loop and a scripted socket.

Both capacity runners give the server the original replay. The server reports `replay_checked=1` when it compares every sealed batch to the recording. A [shared check](../tools/verify_match.py) requires identical commands, including warm-up ticks where movement may be blocked and produce the same checksum. Manual overrides are marked `workload=interactive`. The [archive reader](../tools/baseline_report.py) rechecks worker send p99, late batches, whole-tick p99 and missing observations against the samples used at capture. A missing whole-tick maximum bounds missing recipients between one and the worker's group size for that tick.

These checks apply to new measurements. Historical server logs without individual ACK times cannot establish how many receipts crossed the deadline. Keep the original benchmark revision with its measurements.

## Dispatch sweep

**320 simulated clients passed all seven checks in the original sweep.** The worst per-run dispatch p99 was 6.289 ms. Across 6,270 ticks including warm-up, all 640,041,600 logical remote updates verified. The next count tested, 336, passed five of seven checks. The later [instrumented baseline](BASELINE.md) found intermittent failures at 320 too. Keep the two datasets separate when citing results.

The [runner](../tools/dispatch_sweep.py) uses a Release server and a separate process with one UDP socket per simulated player. Both run on the same host. Every player sends a movement command and receives the full roster at 60 Hz. The workload matches the live demo with seed 2026, a two-tick input lead, 3–7 ms of simulated downstream delay and one lost fragment every 13 ticks for player 12. Strict recovery must repair each gap. Use `--live` to include the viewer and leave steering on automatic.

The default sweep times 600 ticks after 60 warm-up ticks and reverses the count order on alternate passes. Each count must pass three times. Each run needs a nearest-rank dispatch p99 below 25,000 µs, zero missed inputs, exact checksums and every expected remote update and ACK. Correctness includes warm-up. A timeout or a socket error fails the run even if the server cannot write a trace. The measured p99 excludes warm-up, while the binary's own summary covers the entire session.

The first JSON line records the sweep settings and executable hashes. Each following line holds one run, including the dispatch samples in tick order when available. The runner returns a nonzero status if no count passes every repeat in that invocation. A failed sweep still writes its results. These commands use the [graphics Release build](BATTLEFIELD.md#reproduce) in `build/release`. For a [headless build](../README.md#udp-networking-study), add `--build build/udp` and omit the live runs. Give each invocation a new output path.

```sh
python3 tools/dispatch_sweep.py --players 320 368 400 432 433 480 --out build/headless-sweep.jsonl
python3 tools/dispatch_sweep.py --players 400 --ticks 3600 --repeats 1 --out build/minute400.jsonl
python3 tools/dispatch_sweep.py --players 320 --ticks 3600 --repeats 1 --out build/minute320.jsonl
python3 tools/dispatch_sweep.py --players 352 --ticks 3600 --repeats 1 --out build/minute352.jsonl
python3 tools/dispatch_sweep.py --players 336 --ticks 3600 --repeats 1 --out build/minute336.jsonl
python3 tools/dispatch_sweep.py --players 336 --out build/repeat336.jsonl
python3 tools/dispatch_sweep.py --live --players 336 --ticks 210 --warmup 0 --out build/live336.jsonl
python3 tools/dispatch_sweep.py --live --players 320 --ticks 210 --warmup 0 --out build/live320.jsonl
```

### Local results

The [headless sweep](results/dispatch/headless.jsonl) ran on an Apple M5 with 10 CPU cores and 16 GiB of memory, macOS 26.6, AppleClang 21, Release `-O3 -DNDEBUG`. The working tree was based on `42359e6` with the UDP and live client changes. The archives identify each executable by its SHA-256 digest.

| Clients | Valid runs below budget | Dispatch p99 per run (ms) | Observations |
| ---: | ---: | --- | --- |
| 320 | 3/3 | 6.229, 6.047, 6.080 | Every input and ACK arrived |
| [336](results/dispatch/repeat336.jsonl) | 2/3 | 6.547, 22.685, 6.487 | Second run missed 3,419 inputs |
| 368 | 2/3 | 6.311, 6.271, 16.898 | Third run missed 3,312 inputs |
| 400 | 3/3 | 6.374, 6.436, 6.404 | 264,000 ACKs per run |
| 432 | 0/3 | 13.362, 10.100, 6.496 | All three missed inputs and ACKs |
| 433 | 1/3 | Send error, 7.457, 38.874 | One UDP buffer error and one over-budget run with missed inputs |
| 480 | 0/3 | No complete traces | Server timed out in all three runs |

**Dispatch alone** stayed under 25 ms in all three 432-client trials. None kept up with the full input and acknowledgement workload. The separate 336-client repeats narrowed the range between 320 and 368. At 433, the single successful run was interleaved with two failures.

At 400 players the server schedules 1,200 initial datagrams per tick. The three runs averaged 636 Mbit/s of UDP payload including repairs, excluding UDP and IP headers. The receiver's whole-tick p99 ranged from 30.579 to 30.706 ms. Dispatch and delivery measure different parts of the workload.

### One-minute checks

Each row is a single run with 3,600 measured ticks after 60 warm-up ticks. All times are in milliseconds. Input counts include warm-up. Click a count for its raw samples.

| Clients | Dispatch p50 | p95 | p99 | Ticks ≥25 ms | Missed inputs | Result |
| ---: | ---: | ---: | ---: | ---: | ---: | --- |
| [320](results/dispatch/minute320.jsonl) | 5.302 | 6.053 | 6.289 | 0 | 0 | Pass |
| [336](results/dispatch/minute336.jsonl) | 5.540 | 6.140 | 6.306 | 0 | 0 | Pass |
| [352](results/dispatch/minute352.jsonl) | 5.356 | 6.180 | 6.645 | 2 | 8,142 | Diverged |
| [400](results/dispatch/minute400.jsonl) | 5.598 | 6.283 | 6.585 | 6 | 4,400 | Diverged |

**A longer test exposed a failure at 400.** Ticks 3,483–3,488 took 26.508–40.425 ms. Six slow ticks among 3,600 fit within the p99 budget, but the session missed 4,400 inputs and diverged from the reference. All snapshots arrived, which illustrates why the sweep verifies the contents as well as counting packets.

The clean minute at 336 illustrates why repetitions matter. All 1,229,760 snapshots verified including warm-up, and dispatch peaked at 9.971 ms. Shorter repeats exposed missed inputs. At 320 the workload represents 6,124,800 logical remote updates per second and averaged 409 Mbit/s of UDP payload during the minute. The slowest receiver per tick had a p99 of 29.990 ms across the full session, including the 281 injected drops.

### Live checks

Each run displayed player 12 with the Vulkan viewer for 210 ticks, matching the length of the earlier live experiment. Count these separately from the longer headless runs when comparing timings.

| Clients | Valid runs below budget | Dispatch p99 per run (ms) | Observations |
| ---: | ---: | --- | --- |
| [320](results/dispatch/live320.jsonl) | 3/3 | 6.196, 6.266, 6.072 | All inputs and updates verified |
| [336](results/dispatch/live336.jsonl) | 2/3 | 6.647, 7.057, 14.404 | Third run missed 2,016 inputs |

At 432 players each full snapshot still fits in three fragments. At 433 it requires four, increasing the scheduled first pass from 1,296 to 1,732 datagrams per tick. The failed runs at 368 and 432 occurred before that increase. The two processes share the same host, so these results alone cannot isolate the server, the load generator or the local UDP stack as the limiting resource.

## Verification

```sh
ctest --test-dir build/headless -R 'protocol_test|delivery_test|live_feed_test|udp_loopback|udp_groups|udp_baseline|udp_hosts' --output-on-failure
ctest --test-dir build -R battlefield_live_test --output-on-failure
python3 tools/network_study.py --build build/headless --out build/split-test \
  --players 145 --ticks 30 --seed 2026 --drop-every 5
```

The [codec tests](../tests/protocol.cpp) cover malformed messages, tick deadlines, duplicate inputs, fragmented states through 8,192 players and delayed repairs. The [scoring test](../tests/delivery.cpp) covers late, overtaken and missing ticks. The [loopback test](../tests/network.py) runs both policies, checks the CSV observations against the reported percentiles and checks that a second port cannot move another player's character.

The [headless client tests](../tests/live_feed.cpp) cover blocked moves, corrections and replay, stale repairs, buffer exhaustion, camera controls, focus loss and steering over UDP. The [desktop test](../tests/live_view.py) captures the battlefield under loss and checks that the displayed confirmations advance without using dropped states. It verifies that an eight-tick presentation buffer reaches the final snapshot.

The 145-player case crosses the fragment boundary. In the local verification run, six injected drops led to twelve repair datagrams in strict mode. All 626,400 remote updates arrived. Eventual mode repaired the last tick and skipped five earlier exact snapshots on one client, leaving 625,680 exact remote updates. Both ended at checksum `756051705959455071`. Extra loss or scheduling delays can change these outcomes.

## Follow-up decisions

- Keep full integer snapshots as the correctness reference. Compare lossless bit packing, lossy quantization with explicit error limits, and deltas in separate experiments. A delta requires a verified, retained baseline and a full-state recovery path. Compare common-baseline fanout with per-client encoding at equal workload.
- Keep client movement reconciliation separate from historical hit checks and full simulation rollback. A positional snapshot alone cannot restore all game logic.
- Validate separate physical machines and measure drift during longer sessions. Compare a single load process against split generators with the same offered load before attributing saturation to the server.
