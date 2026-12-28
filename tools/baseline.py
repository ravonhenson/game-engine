"""Compare paced simulation, UDP replication and the full authoritative server on one recording."""
import argparse
from contextlib import ExitStack
import hashlib
import json
import os
from pathlib import Path
import platform
import select
import subprocess
import sys
import tempfile
import time

from network_study import fields, rows
from verify_match import (BUDGET_US, DROP_EVERY, measure, percentile, send_failure,
                          verify_server_samples, verify_summaries)

SEED, HZ, LEAD = 2026, 60, 2
DELAY_US, JITTER_US = 3000, 4000
WORKER_SAMPLES = ("send_us", "queued", "overdue_us", "whole_us")
SNAPSHOT_FORMATS = ("full32", "grid16-fixed", "grid16")
WIRE_FORMATS = (*SNAPSHOT_FORMATS, "delta8")
DRAIN_SAMPLES = ("drain_gaps", "drain_packets", "drain_inputs", "drain_full",
                 "initial_drain_us", "repair_drain_us")


def profiles(head, repeat=0):
    """Keep formats adjacent and rotate which goes first on each repeat."""
    if "receive_requests" in head:
        requests, limits = head["receive_requests"], head.get("drain_limits")
        if (not isinstance(requests, list) or len(requests) not in (1, 2) or
                any(type(size) is not int for size in requests) or
                not 0 < requests[0] <= requests[-1] < 2**31 or
                len(set(requests)) != len(requests) or "request" in head or
                not isinstance(limits, list) or len(limits) != 1 or
                type(limits[0]) is not int or not 0 <= limits[0] <= 256 or
                not isinstance(head.get("send_batches"), list) or len(head["send_batches"]) != 1):
            raise ValueError("expected one or two receive requests with fixed send and read sizes")
    elif "drain_limits" in head:
        limits = head["drain_limits"]
        if (not isinstance(limits, list) or len(limits) != 2 or any(type(d) is not int for d in limits)
                or limits[0] != 0 or not 1 <= limits[1] <= 256 or "send_batches" not in head):
            raise ValueError("unexpected drain comparison")
    if "send_batches" in head:
        batches = head["send_batches"]
        if (not isinstance(batches, list) or any(type(b) is not int or not 1 <= b <= 64 for b in batches) or
                not ((len(batches) == 1 and "drain_limits" in head) or
                     (len(batches) == 2 and batches[0] == 1 and batches[1] > 1)) or
                head["snapshot_format"] not in WIRE_FORMATS or "snapshot_formats" in head):
            raise ValueError("unexpected send batch comparison")
        return [("integrated", w, head["snapshot_format"]) for w in head["workers"]]
    if "snapshot_formats" in head:
        if head["snapshot_formats"] != list(SNAPSHOT_FORMATS):
            raise ValueError("unexpected snapshot comparison")
        start = repeat % len(SNAPSHOT_FORMATS)
        order = SNAPSHOT_FORMATS[start:] + SNAPSHOT_FORMATS[:start]
        return [("integrated", w, fmt) for w in head["workers"] for fmt in order]
    if "hosts" in head:
        return [("integrated", w, None) for w in head["workers"]]
    modes = [("simulation", 0, None)] + [(m, w, None) for w in head["workers"]
                                       for m in ("replication", "integrated")]
    return modes[::-1] if repeat % 2 else modes


def verify_bridge_buffers(run, request, observed):
    """Use kernel-reported sizes, since two requests can hit the same cap."""
    server = run["server"]
    # Extra workers run as several processes on each host.
    if (type(request) is not int or int(server["source_ips"]) != run.get("worker_hosts", min(run["workers"], 2)) or
            int(server["requested_rcvbuf_bytes"]) != request):
        raise ValueError("unexpected bridge setup")
    receive = int(server["rcvbuf_bytes"])
    workers = tuple(int(g["client"]["rcvbuf_bytes"]) for g in run["groups"])
    controls = (int(server["sndbuf_bytes"]), *workers)
    if min(receive, *controls) <= 0:
        raise ValueError("invalid socket buffer size")
    for other, (size, fixed) in observed.items():
        if controls != fixed or (request == other and size != receive):
            raise ValueError("socket buffers changed during comparison")
        if (request > other and receive <= size) or (request < other and receive >= size):
            raise ValueError("larger request did not increase the effective server receive buffer")
    observed[request] = receive, controls


def snapshot_layout(fmt, n, tick):
    # Recompute the wire contract from the session tick, independent of the server.
    delta = fmt == "delta8" and tick > 3 and (tick - 1) % 10 != 0
    capacity = 576 if delta else 288 if fmt in ("grid16", "delta8") else 144
    stride = 2 if delta else 8 if fmt == "full32" else 4
    count = (n + capacity - 1) // capacity
    return count, 34 * count + stride * n, 34 + stride * min(capacity, n), delta


def repair_totals(trial, layouts):
    """Check both retry ages, including absolute/delta transitions and final drain."""
    server, data = trial["server"], trial["samples"]
    packets = int(server["repair_packets"])
    per_tick = data["repair_packets"]
    count, size, _, _ = layouts[0]
    if "repair_snapshots" not in server:
        if (trial["snapshot_format"] == "delta8" or trial.get("early_repairs") or
                packets < sum(per_tick) or packets % count or any(p % count for p in per_tick)):
            raise ValueError("inconsistent repair packet counts")
        return packets // count * size, [p // count for p in per_tick]

    required = ("repair_snapshots", "repair_fresh", "early_snapshots", "early_us")
    cap = trial.get("early_repairs", 0)
    if (any(key not in data for key in required) or type(cap) is not int or not 0 <= cap <= 32 or
            int(server["early_repairs"]) != cap):
        raise ValueError("inconsistent early repair settings")
    if "early_injected" in server:
        eligible = sum(data["early_snapshots"][i] > 0
                       for i in range(DROP_EVERY, len(layouts), DROP_EVERY))
        if not 0 <= int(server["early_injected"]) <= eligible:
            raise ValueError("impossible injected loss coverage")
    n, delta = trial["n"], 0
    for i, sent in enumerate(data["repair_snapshots"]):
        fresh, early = data["repair_fresh"][i], data["early_snapshots"][i]
        older = sent - fresh
        reads = data["initial_drain_us"][i] if "initial_drain_us" in data else 0
        # A one-tick session has neither a previous nor a penultimate frame.
        previous = layouts[i-1] if i else (0, 0, 0, False)
        penultimate = layouts[i-2] if i >= 2 else (0, 0, 0, False)
        if (not 0 <= older <= (n if i >= 2 else 0) or fresh > (n if i else 0) or
                early > min(cap, fresh) or (not cap and data["early_us"][i]) or
                data["early_us"][i] + reads > data["fanout_us"][i] or
                per_tick[i] != fresh * previous[0] + older * penultimate[0]):
            raise ValueError("inconsistent repair ages or early pass")
        delta += fresh * previous[3] + older * penultimate[3]
    total, compressed = int(server["repair_snapshots"]), int(server["delta_repairs"])
    drain = total - sum(data["repair_snapshots"])
    # The last snapshot has two retry opportunities left, its predecessor one.
    available = [layouts[-1][3]] + [layout[3] for layout in layouts[-2:]]
    if any(not 0 <= pending <= n * available.count(kind) for kind, pending in
           [(True, compressed - delta), (False, drain - (compressed - delta))]):
        raise ValueError("inconsistent final repair drain")
    short, small, _, _ = snapshot_layout("delta8", n, 4)
    if packets != (total - compressed) * count + compressed * short:
        raise ValueError("repair packet count disagrees with snapshot types")
    return (total - compressed) * size + compressed * small, data["repair_snapshots"]


def verify_snapshot_traffic(trial):
    """Reconstruct successful UDP payload totals independently from the fixed roster."""
    server = trial["server"]
    fmt = trial["snapshot_format"]
    if (fmt not in WIRE_FORMATS or server["snapshot_format"] != fmt or
            any(g["client"]["snapshot_format"] != fmt for g in trial["groups"])):
        raise ValueError("snapshot format differs from plan")
    n, ticks = trial["n"], int(server["ticks"])
    lanes = trial.get("fanout_threads", 1)
    if (type(lanes) is not int or not 1 <= lanes <= min(n, 8) or
            int(server.get("fanout_threads", 1)) != lanes):
        raise ValueError("unexpected fanout thread count")
    layouts = [snapshot_layout(fmt, n, t) for t in range(1, ticks + 1)]
    drops = int(server["injected_drops"])
    if drops != ticks // DROP_EVERY:
        raise ValueError("unexpected loss injection")
    first = n * sum(layout[1] for layout in layouts) - sum(
        layout[2] for layout in layouts[DROP_EVERY-1::DROP_EVERY])
    packets = n * sum(layout[0] for layout in layouts) - drops
    repairs = int(server["repair_packets"])
    repair_bytes, sent = repair_totals(trial, layouts)
    if (int(server["initial_packets"]) != packets or int(server["initial_bytes"]) != first or
            int(server["payload_bytes"]) != first + repair_bytes):
        raise ValueError("snapshot payload accounting disagrees with server")
    if "repair_limit" in server:
        verify_repair_limit(trial, sent, ticks)
    if "send_batch" in trial:
        batch = trial["send_batch"]
        api = "sendto" if batch == 1 else "sendmmsg"
        if (type(batch) is not int or not 1 <= batch <= 64 or
                int(server["send_batch"]) != batch or server["send_api"] != api):
            raise ValueError("unexpected UDP send method")

        def submissions(packets):
            return (packets + batch - 1) // batch

        # Each sender flushes its own tail. Only the range containing the
        # designated recipient suppresses fragment zero on a loss tick.
        starts = [n * i // lanes for i in range(lanes + 1)]
        expected, main = 0, []
        for t, (fragments, _, _, _) in enumerate(layouts, 1):
            for i, (a, b) in enumerate(zip(starts, starts[1:])):
                dropped = t % DROP_EVERY == 0 and a < min(12, n) <= b
                lane = (b - a) * fragments - dropped
                expected += submissions(lane)
                if not i:
                    main.append(lane)
        per_tick = trial["samples"]["repair_packets"]
        drain = repairs - sum(per_tick)
        minimum_repairs = sum(map(submissions, per_tick)) + submissions(drain)
        for phase, count in (("initial", packets), ("repair", repairs)):
            calls = int(server[phase + "_calls"])
            partial = int(server[phase + "_partial"])
            batches = calls - partial
            if (not 0 <= partial <= calls <= count or
                    (phase == "repair" and batches < minimum_repairs) or
                    (phase == "initial" and batches != expected)):
                raise ValueError(f"inconsistent {phase} UDP submissions")
        if "drain_limit" in trial or "drain_limit" in server:
            verify_drains(trial, main, batch)


def verify_repair_limit(trial, snapshots, ticks):
    """Deferral is allowed only after the tick used its whole allowance."""
    server, data = trial["server"], trial["samples"]
    limit, deferred = int(server["repair_limit"]), data.get("repair_deferred")
    if (trial.get("repair_limit", limit) != limit or deferred is None or len(deferred) != ticks or
            sum(deferred) != int(server["repair_deferred"]) or
            any(limit and sent > limit or
                skipped and (not limit or sent != limit)
                for sent, skipped in zip(snapshots, deferred))):
        raise ValueError("resends disagree with the repair limit")


def verify_drains(trial, full, batch):
    server, data = trial["server"], trial["samples"]
    limit = trial.get("drain_limit", 0)
    interval = batch if batch > 1 else 32
    if (type(limit) is not int or not 0 <= limit <= 256 or
            int(server["drain_limit"]) != limit or int(server["drain_interval"]) != interval or
            any(key not in data for key in DRAIN_SAMPLES) or
            any(sum(data[k]) != int(server[k]) for k in ("drain_packets", "drain_inputs"))):
        raise ValueError("inconsistent send-time read settings or totals")
    for i, repairs in enumerate(data["repair_packets"]):
        # Each frame has a gap only if another packet follows a complete group.
        # Repair packets may be split across two older frames.
        packets = full[i]
        initial = (packets - 1) // interval if limit and packets else 0
        extra = max(0, (repairs - 1) // interval) if limit else 0
        gaps, read, inputs, capped, first_us, repair_us = (data[k][i] for k in DRAIN_SAMPLES)
        if (not initial <= gaps <= initial + extra or not inputs <= read <= gaps * limit or
                capped > gaps or read < capped * limit or read > gaps * (limit - 1) + capped or
                first_us > data["fanout_us"][i] or repair_us > data["repair_us"][i] or
                (not initial and first_us) or (gaps == initial and repair_us)):
            raise ValueError("impossible send-time read sample")


def distribution(values):
    return {f"p{p}": percentile(values, p) for p in (50, 95, 99)}


def stages(timeline, warmup, ticks, simulation):
    """Store durations in tick order. Preserve every sample, including warm-up."""
    if simulation:
        if len(timeline) != warmup + ticks:
            raise ValueError("incomplete simulation trace")
        start = timeline[0]["cutoff_us"]
        for i, row in enumerate(timeline):
            if (row["tick"] != i + 1 or row["cutoff_us"] != start + i * 1_000_000 // HZ or
                    not row["cutoff_us"] <= row["started_us"] <= row["published_us"]):
                raise ValueError("invalid simulation timeline")
        return dict(wake_us=[r["started_us"] - r["cutoff_us"] for r in timeline],
                    update_us=[r["published_us"] - r["started_us"] for r in timeline])

    samples = dict(dispatch_us=measure(timeline, warmup, ticks)["dispatch_us"])
    boundaries = ["cutoff_us", "sealed_us", "published_us", "encoded_us", "dispatched_us",
                  "finished_us"]
    names = ["seal_us", "update_us", "encode_us", "fanout_us", "repair_us"]
    for name, a, b in zip(names, boundaries, boundaries[1:]):
        samples[name] = [row[b] - row[a] for row in timeline]
        if min(samples[name]) < 0:
            raise ValueError(f"invalid {name} interval")
    for key in ("repair_packets", "missing_inputs", "different_batch"):
        samples[key] = [row[key] for row in timeline]
    for key in ("repair_deferred", "repair_snapshots", "repair_fresh", "early_snapshots", "early_us"):
        if key in timeline[0]:
            samples[key] = [row[key] for row in timeline]
    if "drain_gaps" in timeline[0]:
        for key in DRAIN_SAMPLES:
            samples[key] = [row[key] for row in timeline]
    if "receive_start_us" in timeline[0]:
        samples["receive_window_us"] = []
        samples["datagrams_read"] = []
        for i, row in enumerate(timeline):
            start = row["receive_start_us"]
            window = max(0, row["cutoff_us"] - start)
            if (start > row["sealed_us"] or (i and start < timeline[i-1]["finished_us"]) or
                    row["datagrams_read"] < 0 or (not window and row["datagrams_read"])):
                raise ValueError("invalid receive window")
            samples["receive_window_us"].append(window)
            samples["datagrams_read"].append(row["datagrams_read"])
    return samples


def read_batches(path, timeline):
    batches = list(rows(path))
    if len(batches) != len(timeline) or any(
            b["tick"] != s["tick"] or b["cutoff_us"] != s["cutoff_us"]
            for b, s in zip(batches, timeline)):
        raise ValueError("worker and server timelines disagree")
    return {k: [b[k] for b in batches] for k in WORKER_SAMPLES}


def verify_worker_samples(data, client, exact, ticks):
    """Check the same full-session evidence on capture and archive import."""
    for key in WORKER_SAMPLES:
        values = data.get(key)
        minimum = -1 if key == "whole_us" else 0
        if (not isinstance(values, list) or len(values) != ticks or
                any(type(v) is not int or v < minimum for v in values)):
            raise ValueError(f"invalid worker samples for {key}")
    whole = percentile([v if v >= 0 else float("inf") for v in data["whole_us"]], 99)
    # A missing whole-tick maximum identifies at least one missing recipient.
    # Per-recipient counts cannot be reconstructed from these maxima alone.
    absent = data["whole_us"].count(-1)
    lead_us = LEAD * 1_000_000 // HZ
    if (percentile(data["send_us"], 99) != int(client["send_p99_us"]) or
            sum(t >= lead_us for t in data["send_us"]) != int(client["late_send_batches"]) or
            not absent <= int(exact["missing"]) <= absent * int(client["clients"]) or
            ("missing" if whole == float("inf") else str(whole)) != exact["whole_p99_us"]):
        raise ValueError("worker samples disagree with report")


def score(trial, warmup):
    """Only a complete integrated trial can support a capacity claim."""
    if "server_failure" in trial or "partial_trace" in trial:
        raise ValueError("interrupted server dispatch")
    server = trial["server"]
    samples = trial["samples"]
    if (len(trial["exit_codes"]) != trial["workers"] + 1 or
            any(type(code) is not int for code in trial["exit_codes"]) or
            len(trial["groups"]) != trial["workers"]):
        raise ValueError("incomplete process set")
    length = int(server["ticks"])
    if (int(server["players"]) != trial["n"] or not 0 <= warmup < length or
            any(not isinstance(values, list) or len(values) != length or
                any(type(v) is not int or v < 0 for v in values) for values in samples.values())):
        raise ValueError("invalid server samples")
    timings = {key[:-3]: distribution(values[warmup:])
               for key, values in samples.items() if key.endswith("_us")}
    errors = []
    if any(trial["exit_codes"]):
        errors.append("nonzero process exit")
    if server["checksum"] != trial["expected"]:
        errors.append("wrong final state")
    if trial["mode"] != "simulation":
        verify_server_samples(server, samples, trial["n"], trial["mode"])
        if "snapshot_format" in trial:
            verify_snapshot_traffic(trial)
        for group in trial["groups"]:
            verify_worker_samples(group["samples"], group["client"], group["exact"],
                                  len(samples["dispatch_us"]))
        try:
            verify_summaries(server, [(i, w["client"], w["exact"])
                                      for i, w in enumerate(trial["groups"], 1)])
        except ValueError as exc:
            errors.append(str(exc))
        trial["budget_met"] = timings["dispatch"]["p99"] < BUDGET_US
    trial["timings_us"] = timings
    trial["valid"] = not errors
    trial["passed"] = not errors and trial.get("budget_met", True)
    if errors:
        trial["error"] = ", ".join(errors)


def launch(stack, cmd):
    proc = stack.enter_context(subprocess.Popen(cmd, stdout=subprocess.PIPE,
                                                stderr=subprocess.STDOUT, text=True))
    stack.callback(lambda: proc.kill() if proc.poll() is None else None)
    return proc


def run(args, trial, recording, folder):
    n, mode, count = trial["n"], trial["mode"], trial["workers"]
    total = args.warmup + args.ticks
    simulation = mode == "simulation"
    trace = folder / "server.csv"
    cmd = [args.build / "siege_server", "--mode", mode, "--replay", recording, "--trace", trace]
    if not simulation:
        cmd += ["--port", "0", "--drop-every", str(DROP_EVERY), "--drop-player", str(min(12, n))]
        if "snapshot_format" in trial:
            cmd += ["--snapshot-format", trial["snapshot_format"]]
    with ExitStack() as stack:
        deadline = time.monotonic() + 40 + total / HZ
        server = launch(stack, cmd)
        workers = []
        if not simulation:
            if not select.select([server.stdout], [], [], 40)[0]:
                raise RuntimeError("server startup timed out")
            line = server.stdout.readline()
            ready = fields(line)
            if "port" not in ready:
                raise RuntimeError(line.strip() or "server did not start")
            for i in range(count):
                first, end = n * i // count, n * (i + 1) // count
                cmd = [args.build / "siege_client", "--port", ready["port"], "--replay", recording,
                       "--player", str(first + 1), "--count", str(end - first),
                       "--lead-ticks", str(LEAD), "--delay-us", str(DELAY_US),
                       "--jitter-us", str(JITTER_US), "--batch-trace", folder / f"worker{i}.csv"]
                workers.append(launch(stack, cmd))
        processes = [server, *workers]
        logs = [p.communicate(timeout=max(0.1, deadline - time.monotonic()))[0] for p in processes]
        trial["exit_codes"] = [p.returncode for p in processes]
    read_trial(trial, args.warmup, args.ticks, trace, logs,
               [folder / f"worker{i}.csv" for i in range(count)])


def read_trial(trial, warmup, ticks, trace, logs, batch_traces):
    n, mode = trial["n"], trial["mode"]
    total = warmup + ticks
    simulation = mode == "simulation"
    if len(logs) != trial["workers"] + 1 or len(batch_traces) != trial["workers"]:
        raise ValueError("incomplete worker set")
    if any(trial["exit_codes"]):
        trial["logs"] = logs
    if failure := send_failure(logs[0], trace):
        trial.update(failure)
        raise RuntimeError(failure["error"])
    if not trace.is_file():
        raise RuntimeError(logs[0].strip() or "no server trace")
    summary = trial["server"] = fields(logs[0])
    timeline = list(rows(trace))
    if (not timeline or int(summary["players"]) != n or int(summary["ticks"]) != total or
            (not simulation and int(summary["session"]) != timeline[0]["cutoff_us"])):
        raise ValueError("wrong workload")
    trial["samples"] = stages(timeline, warmup, ticks, simulation)
    trial["groups"] = []
    for i, log in enumerate(logs[1:]):
        reports = {line.split()[0]: fields(line) for line in log.splitlines() if line.strip()}
        client = reports["client"]
        batches = read_batches(batch_traces[i], timeline)
        trial["groups"].append(dict(client=client, exact=reports["exact"], samples=batches))
    score(trial, warmup)


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def revision():
    try:
        def git(*args):
            return subprocess.check_output(["git", *args], cwd=Path(__file__).resolve().parent,
                                           text=True, stderr=subprocess.DEVNULL).strip()
        return dict(head=git("rev-parse", "HEAD"), dirty=bool(git("status", "--porcelain")))
    except (OSError, subprocess.CalledProcessError):
        return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--players", nargs="+", type=int, required=True)
    parser.add_argument("--workers", nargs="+", type=int, default=[1, 2])
    parser.add_argument("--compare-snapshots", action="store_true",
                        help="run integrated trials of full32, grid16-fixed and grid16")
    parser.add_argument("--ticks", type=int, default=600, help="timed ticks after warm-up")
    parser.add_argument("--warmup", type=int, default=60)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--out", type=Path, required=True, help="new JSON Lines file")
    args = parser.parse_args()
    if (min(args.players) < 1 or max(args.players) > 8192 or args.warmup < 0 or
            min(args.workers) < 1 or max(args.workers) > min(args.players) or
            min(args.repeats, args.ticks) < 1 or len(set(args.players)) != len(args.players) or
            len(set(args.workers)) != len(args.workers)):
        parser.error("expected unique rosters in 1..8192, valid worker counts and positive lengths")
    if args.out.exists():
        parser.error("choose a new output file")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    binaries = {name: sha256(args.build / name) for name in ("breach", "siege_server", "siege_client")}
    header = dict(players=args.players, workers=args.workers, ticks=args.ticks, warmup=args.warmup,
                  repeats=args.repeats, seed=SEED, hz=HZ, budget_us=BUDGET_US, lead_ticks=LEAD,
                  delay_us=DELAY_US, jitter_us=JITTER_US, drop_every=DROP_EVERY, transport="IPv4 UDP loopback",
                  platform=platform.platform(), cpus=os.cpu_count(), revision=revision(),
                  binaries=binaries, recordings={})
    if args.compare_snapshots:
        header["snapshot_formats"] = list(SNAPSHOT_FORMATS)
    passed = True
    with tempfile.TemporaryDirectory() as tmp, args.out.open("x") as out:
        recordings = {}
        for n in args.players:
            path = recordings[n] = Path(tmp) / f"{n}.trace"
            cmd = [args.build / "breach", "--players", str(n), "--ticks", str(args.ticks + args.warmup),
                   "--seed", str(SEED), "--record", path]
            checksum = fields(subprocess.check_output(cmd, text=True))["checksum"]
            header["recordings"][n] = dict(sha256=sha256(path), checksum=checksum, drop_player=min(n, 12))
        print(json.dumps(header), file=out, flush=True)
        for r in range(args.repeats):
            for n in (args.players[::-1] if r % 2 else args.players):
                for mode, count, fmt in profiles(header, r):
                    trial = dict(n=n, run=r + 1, mode=mode, workers=count,
                                 expected=header["recordings"][n]["checksum"])
                    if fmt:
                        trial["snapshot_format"] = fmt
                    with tempfile.TemporaryDirectory() as work:
                        try:
                            run(args, trial, recordings[n], Path(work))
                        except (OSError, RuntimeError, ValueError, KeyError, subprocess.TimeoutExpired) as exc:
                            trial.update(passed=False, valid=False, error=str(exc))
                    print(json.dumps(trial, separators=(",", ":")), file=out, flush=True)
                    key = "update" if not count else "dispatch"
                    p99 = trial.get("timings_us", {}).get(key, {}).get("p99")
                    print(f"{r+1}/{args.repeats} N={n} {fmt or mode} workers={count}",
                          "PASS" if trial["passed"] else "FAIL", f"{key}_p99_us={p99}",
                          trial.get("error", ""), flush=True)
                    passed &= trial["passed"]
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
