"""Measure strict 60 Hz Siege dispatch under the live demo's loopback faults."""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from network_study import fields, rows


BUDGET_US = 25_000


def percentile(samples, percent):
    return sorted(samples)[(len(samples) * percent - 1) // 100]


def measure(timeline, warmup, ticks):
    if len(timeline) != warmup + ticks:
        raise ValueError("incomplete dispatch trace")
    start = timeline[0]["cutoff_us"]
    delays = []
    for i, row in enumerate(timeline):
        cutoff = row["cutoff_us"]
        if (row["tick"] != i + 1 or cutoff != start + i * 1_000_000 // 60 or
                not cutoff <= row["sealed_us"] <= row["published_us"] <= row["dispatched_us"]):
            raise ValueError("invalid dispatch trace")
        delays.append(row["dispatched_us"] - cutoff)
    window = delays[warmup:]
    return dict(p50_us=percentile(window, 50), p95_us=percentile(window, 95),
                p99_us=percentile(window, 99), late=sum(d >= BUDGET_US for d in window),
                dispatch_us=delays)


def run(args, n, folder):
    total = args.ticks + args.warmup
    roster = ["--players", str(n), "--ticks", str(total)]
    source = folder / "inputs.trace"
    trace = folder / "server.csv"
    cmd = [args.build / "breach", *roster, "--seed", "2026", "--record", source]
    expected = fields(subprocess.check_output(cmd, text=True))["checksum"]
    target = str(min(n, 12))
    host = [args.build / "siege_server", *roster, "--port", "0", "--policy", "strict",
            "--drop-every", "13", "--drop-player", target, "--trace", trace]
    with subprocess.Popen(host, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True) as server:
        try:
            ready = fields(server.stdout.readline())
            if "port" not in ready:
                raise RuntimeError(server.communicate(timeout=3)[1] or "server failed to bind")
            view = ([args.build / "battlefield", "--live", "--player", target]
                    if args.live else [args.build / "siege_client"])
            cmd = [*view, "--port", ready["port"], "--replay", source,
                   "--lead-ticks", "2", "--delay-us", "3000", "--jitter-us", "4000"]
            client = subprocess.run(cmd, capture_output=True, text=True, timeout=total / 60 + 40)
            try:
                output, error = server.communicate(timeout=5)
            except subprocess.TimeoutExpired:
                return dict(passed=False, error="Server did not finish within 5 s of client exit",
                            client_error=client.stderr.strip())
        finally:
            if server.poll() is None:
                server.kill()
    if not trace.exists() or not output:
        return dict(passed=False, error=(error or client.stderr or "no server trace").strip())
    summary = fields(output)
    reports = {line.split()[0]: fields(line) for line in client.stdout.splitlines() if line.strip()}
    receiver = reports.get("client", {})
    exact = reports.get("exact", {})
    timeline = list(rows(trace))
    stats = measure(timeline, args.warmup, args.ticks)
    if percentile(stats["dispatch_us"], 99) != int(summary["dispatch_p99_us"]):
        raise ValueError("server percentile disagrees with trace")
    # Check correctness over the entire session, even during timing warm-up.
    receipts = n * total
    updates = receipts * (n - 1)
    valid = (server.returncode == client.returncode == 0 and summary["checksum"] == expected
             and summary["missing_inputs"] == "0" and summary["acked"] == f"{receipts}/{receipts}"
             and receiver.get("mismatches") == exact.get("missing") == "0"
             and receiver.get("remote_updates") == f"{updates}/{updates}"
             and (not args.live or (reports.get("live", {}).get("confirmed") == str(total)
                                    and reports["live"].get("cancelled") == "0")))
    return dict(passed=valid and stats["p99_us"] < BUDGET_US, valid=valid, expected=expected,
                server=summary, client=receiver, exact=exact, live=reports.get("live"), **stats)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--players", nargs="+", type=int, required=True)
    parser.add_argument("--ticks", type=int, default=600, help="measured ticks per run")
    parser.add_argument("--warmup", type=int, default=60)
    parser.add_argument("--repeats", type=int, default=3)
    parser.add_argument("--live", action="store_true", help="open the Vulkan viewer for each run")
    parser.add_argument("--out", type=Path, required=True, help="new JSON Lines file")
    args = parser.parse_args()
    if (min(args.players) < 1 or max(args.players) > 8192 or args.warmup < 0 or
            min(args.repeats, args.ticks) < 1 or len(set(args.players)) != len(args.players)):
        parser.error("expected unique player counts in 1..8192 and positive ticks and repeats")
    if args.out.exists():
        parser.error("choose a new --out file to keep previous measurements")
    binaries = ("breach", "siege_server", "battlefield" if args.live else "siege_client")
    hashes = {name: hashlib.sha256((args.build / name).read_bytes()).hexdigest() for name in binaries}
    args.out.parent.mkdir(parents=True, exist_ok=True)
    passed = {n: 0 for n in args.players}
    with args.out.open("x") as out:
        print(json.dumps(dict(ticks=args.ticks, warmup=args.warmup, repeats=args.repeats,
                              players=args.players, live=args.live, budget_us=BUDGET_US,
                              binaries=hashes)), file=out, flush=True)
        for index in range(args.repeats):
            order = args.players if index % 2 == 0 else reversed(args.players)
            for n in order:
                with tempfile.TemporaryDirectory() as tmp:
                    try:
                        result = run(args, n, Path(tmp))
                    except subprocess.TimeoutExpired as exc:
                        name = Path(exc.cmd[0]).name
                        result = dict(passed=False, error=f"{name} timed out after {exc.timeout:g} s")
                    except RuntimeError as exc:
                        result = dict(passed=False, error=str(exc))
                passed[n] += result["passed"]
                print(json.dumps(dict(n=n, run=index + 1, **result), separators=(",", ":")),
                      file=out, flush=True)
                s = result.get("server", {})
                print(f"{index+1}/{args.repeats} N={n} {'PASS' if result['passed'] else 'FAIL'}",
                      f"p99_us={result.get('p99_us')} missing_inputs={s.get('missing_inputs')}",
                      f"acks={s.get('acked')}", result.get("error", ""), flush=True)
    print("Pass counts", passed)
    clean = [n for n, count in passed.items() if count == args.repeats]
    print("Largest tested count passing every run", max(clean, default="none"))
    return 0 if clean else 1


if __name__ == "__main__":
    sys.exit(main())
