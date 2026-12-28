"""Record a strict 60 Hz series on each host, then merge the results on one machine."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import ipaddress
import json
from pathlib import Path
import platform
import subprocess
import tempfile
import threading
import time

from baseline import (BUDGET_US, DELAY_US, DROP_EVERY, HZ, JITTER_US, LEAD, SEED, WIRE_FORMATS,
                      profiles, read_trial, revision, sha256, verify_bridge_buffers)
from host_counters import difference, hardware, snapshot
from network_study import fields


def schedule(plan):
    for r in range(plan["repeats"]):
        players = plan["players"]
        for n in (players[::-1] if r % 2 else players):
            yield n, r + 1, f"{n}-{r+1}"


def fixed_settings(args):
    """One server configuration for the whole series, in the buffer study's archive format."""
    if not args.receive_bytes:
        return {}
    fixed = dict(send_batches=[args.send_batch], drain_limits=[args.drain_limit],
                 snapshot_format=args.snapshot_format, receive_requests=[args.receive_bytes])
    fixed.update(fanout_threads=args.fanout_threads, early_repairs=args.early_repairs)
    if args.repair_limit is not None:
        fixed["repair_limit"] = args.repair_limit
    if args.worker_hosts or args.server == "127.0.0.1":
        fixed["worker_hosts"] = args.worker_hosts or 1
    return fixed


def capture(args, role, folder, barrier=None):
    folder.mkdir(parents=True)
    build, count = args.build, args.workers
    binary = build / ("siege_client" if role else "siege_server")
    host = dict(role=role, interface=args.interface, link_mbps=args.link_mbps,
                revision=revision(), program=sha256(binary), **hardware())
    loopback = args.server == "127.0.0.1"
    plan = dict(players=args.players, ticks=args.ticks, warmup=args.warmup,
                repeats=args.repeats, workers=[count], seed=SEED, hz=HZ, lead_ticks=LEAD,
                delay_us=DELAY_US, jitter_us=JITTER_US, drop_every=DROP_EVERY,
                budget_us=BUDGET_US, recordings={},
                transport="IPv4 UDP loopback" if loopback else "Private IPv4 UDP",
                **fixed_settings(args))
    profiles(plan)
    total = args.warmup + args.ticks
    for n in args.players:
        path = folder / f"{n}.trace"
        cmd = [build / "breach", "--players", str(n), "--ticks", str(total),
               "--seed", str(SEED), "--record", path]
        checksum = fields(subprocess.check_output(cmd, text=True))["checksum"]
        plan["recordings"][str(n)] = dict(checksum=checksum, sha256=sha256(path),
                                          drop_player=min(n, 12))
    (folder / "plan.json").write_text(json.dumps(dict(plan=plan, host=host), indent=2))
    passed = True
    for n, r, name in schedule(plan):
        csv = folder / f"{name}.csv"
        cmd = [binary, "--replay", folder / f"{n}.trace", "--port", str(args.port),
               "--check-clock", "1"]
        if role:
            first, end = n * (role - 1) // count, n * role // count
            cmd += ["--server", args.server, "--player", str(first + 1), "--count", str(end - first),
                    "--lead-ticks", str(LEAD), "--delay-us", str(DELAY_US),
                    "--jitter-us", str(JITTER_US), "--batch-trace", csv]
        else:
            cmd += ["--bind", args.server, "--mode", "integrated", "--trace", csv,
                    "--drop-every", str(DROP_EVERY), "--drop-player", str(min(12, n))]
            if args.receive_bytes:
                cmd += ["--receive-bytes", str(args.receive_bytes),
                        "--send-batch", str(args.send_batch),
                        "--drain-limit", str(args.drain_limit),
                        "--snapshot-format", args.snapshot_format,
                        "--fanout-threads", str(args.fanout_threads),
                        "--early-repairs", str(args.early_repairs)]
                if args.repair_limit is not None:
                    cmd += ["--repair-limit", str(args.repair_limit)]
        # Count shared loopback traffic just once. A remote interface is
        # sampled separately on each participating machine.
        if barrier:
            barrier.wait(timeout=45)
            if role:
                # Give the server time to bind before starting local joins.
                time.sleep(0.1)
        before = snapshot(args.interface) if not loopback or not role else None
        print(f"role={role} N={n} run={r}", flush=True)
        try:
            p = subprocess.run(cmd, text=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               timeout=40 + total / HZ)
            record = dict(exit=p.returncode, log=p.stdout)
        except subprocess.TimeoutExpired:
            record = dict(exit=124, log="trial timeout")
        if before:
            record["counters"] = difference(before, snapshot(args.interface))
        (folder / f"{name}.json").write_text(json.dumps(record, indent=2))
        passed &= record["exit"] == 0
    return passed


def diagnostics(trial):
    server = trial["server"]
    margins = []
    for group in trial["groups"]:
        c = group["client"]
        # Endpoint observations exclude unmeasured wander between probes.
        uncertainty = max(int(c["clock_uncertainty_us"]),
                          abs(int(c["clock_shift_us"])) + int(c["closing_uncertainty_us"]))
        margins.append(LEAD * 1_000_000 // HZ - max(group["samples"]["send_us"]) - uncertainty)
    samples = trial["samples"]
    # The first receive interval includes registration lead. Later windows
    # shrink when the previous send and repair passes run long.
    windows = samples["receive_window_us"][1:]
    return dict(min_send_margin_us=min(margins), closed_windows=windows.count(0),
                missing_after_closed=sum(m for m, w in zip(samples["missing_inputs"][1:], windows)
                                         if not w),
                source_ips=int(server["source_ips"]))


def merge(folders, out):
    manifests = [json.loads((folder / "plan.json").read_text()) for folder in folders]
    plan = manifests[0]["plan"]
    workers, = plan["workers"]
    if any(doc["plan"] != plan for doc in manifests):
        raise ValueError("recordings or trial settings disagree")
    order = sorted(zip(manifests, folders), key=lambda item: item[0]["host"]["role"])
    hosts = [doc["host"] for doc, _ in order]
    if [h["role"] for h in hosts] != list(range(workers + 1)):
        raise ValueError("expected one server and every worker exactly once")
    folders = [folder for _, folder in order]
    out.parent.mkdir(parents=True, exist_ok=True)
    ok = True
    observed = {}
    with out.open("x") as archive:
        print(json.dumps(dict(plan, hosts=hosts)), file=archive)
        for n, r, name in schedule(plan):
            trial = dict(n=n, run=r, mode="integrated", workers=workers,
                         expected=plan["recordings"][str(n)]["checksum"])
            if "receive_requests" in plan:
                trial.update(send_batch=plan["send_batches"][0], drain_limit=plan["drain_limits"][0],
                             snapshot_format=plan["snapshot_format"],
                             receive_request=plan["receive_requests"][0],
                             **{k: plan[k] for k in ("repair_limit", "worker_hosts",
                                                     "fanout_threads", "early_repairs") if k in plan})
            try:
                logs = [json.loads((folder / f"{name}.json").read_text()) for folder in folders]
                trial["exit_codes"] = [item["exit"] for item in logs]
                trial["counters"] = [item.get("counters") for item in logs]
                trace, *groups = [folder / f"{name}.csv" for folder in folders]
                read_trial(trial, plan["warmup"], plan["ticks"], trace,
                           [item["log"] for item in logs], groups)
                trial["diagnostics"] = diagnostics(trial)
                if "receive_requests" in plan:
                    verify_bridge_buffers(trial, trial["receive_request"], observed)
            except (KeyError, ValueError, OSError, RuntimeError) as exc:
                trial.pop("timings_us", None)
                trial.update(valid=False, passed=False, error=str(exc))
            print(json.dumps(trial, separators=(",", ":")), file=archive, flush=True)
            print(f"N={n} run={r}", "PASS" if trial["passed"] else "FAIL",
                  trial.get("diagnostics", {}), trial.get("error", ""))
            ok &= trial["passed"]
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    collect = modes.add_parser("merge", help="combine the capture folders in any order")
    collect.add_argument("folders", nargs="+", type=Path)
    collect.add_argument("--out", required=True, type=Path, help="new JSON Lines archive")
    for mode in ("local", "capture"):
        p = modes.add_parser(mode)
        p.add_argument("--build", type=Path, default=Path("build/release"))
        p.add_argument("--players", nargs="+", type=int, required=True)
        p.add_argument("--workers", type=int, choices=(1, 2, 4, 6), required=True)
        p.add_argument("--ticks", type=int, default=600)
        p.add_argument("--warmup", type=int, default=60)
        p.add_argument("--repeats", type=int, default=3)
        p.add_argument("--port", type=int, default=4040)
        p.add_argument("--receive-bytes", type=int, default=0,
                       help="server receive buffer request, enables the options below")
        p.add_argument("--send-batch", type=int, default=1)
        p.add_argument("--drain-limit", type=int, default=0)
        p.add_argument("--fanout-threads", type=int, default=1, choices=range(1, 9))
        p.add_argument("--early-repairs", type=int, default=0, metavar="N")
        p.add_argument("--repair-limit", type=int, help="snapshots resent per tick, 0 for no limit")
        p.add_argument("--worker-hosts", type=int, help="distinct worker addresses to expect")
        p.add_argument("--snapshot-format", choices=WIRE_FORMATS, default="full32")
        if mode == "capture":
            p.add_argument("--role", type=int, choices=range(7), required=True,
                           help="0 for the server, 1 to 6 for a worker")
            p.add_argument("--server", required=True, help="server private IPv4")
            p.add_argument("--interface", required=True)
            p.add_argument("--link-mbps", type=int, help="negotiated interface speed")
            p.add_argument("--out", type=Path, required=True, help="new folder for this role")
        else:
            p.set_defaults(server="127.0.0.1", role=0, link_mbps=None,
                           interface="lo0" if platform.system() == "Darwin" else "lo")
            p.add_argument("--out", type=Path, required=True, help="new JSON Lines archive")
    args = parser.parse_args()
    if args.out.exists():
        parser.error("choose a new output path")
    try:
        if args.mode == "merge":
            return merge(args.folders, args.out)
        if not args.receive_bytes and (args.send_batch != 1 or args.drain_limit or
                                       args.early_repairs or args.fanout_threads != 1 or
                                       args.snapshot_format != "full32" or args.worker_hosts or
                                       args.repair_limit is not None):
            parser.error("server options require --receive-bytes")
        ip = ipaddress.IPv4Address(args.server)
        if args.mode == "capture" and not any(ip in ipaddress.ip_network(block)
                for block in ("10.0.0.0/8", "172.16.0.0/12", "192.168.0.0/16")):
            parser.error("capture requires a private server address, use local for loopback")
        if (args.role > args.workers or not 1 <= args.port <= 65535 or
                min(args.players) < max(args.workers, args.fanout_threads) or max(args.players) > 8192 or
                not 0 <= args.early_repairs <= 32 or
                len(set(args.players)) != len(args.players) or args.warmup < 0 or
                min(args.repeats, args.ticks) < 1 or (args.link_mbps is not None and args.link_mbps <= 0)):
            parser.error("invalid roster, role, port, link speed or duration")
        if args.mode == "capture":
            return capture(args, args.role, args.out)
        with tempfile.TemporaryDirectory() as tmp:
            folders = [Path(tmp) / str(i) for i in range(args.workers + 1)]
            barrier = threading.Barrier(len(folders))
            with ThreadPoolExecutor(max_workers=len(folders)) as pool:
                list(pool.map(lambda i: capture(args, i, folders[i], barrier), range(len(folders))))
            return merge(folders, args.out)
    except (OSError, subprocess.SubprocessError, KeyError, ValueError, threading.BrokenBarrierError) as exc:
        parser.error(str(exc))


if __name__ == "__main__":
    raise SystemExit(0 if main() else 1)
