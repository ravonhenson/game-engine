"""Run the headless server and two client groups on an isolated Docker bridge."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from baseline import SNAPSHOT_FORMATS, read_trial, revision, sha256, verify_bridge_buffers
from host_counters import difference, linux_udp
from host_study import diagnostics, schedule
from verify_match import report, verify


def docker(*args, timeout=60):
    return subprocess.check_output(["docker", *args], text=True, timeout=timeout).strip()


# The lightweight C++ image does not need Python. Sample only this process's
# network namespace, before opening and after closing its sockets.
WRAPPER = """
udp_counts() {
    read -r uptime rest < /proc/uptime
    stats=/sys/class/net/eth0/statistics
    read -r rx < "$stats/rx_bytes"
    read -r tx < "$stats/tx_bytes"
    read -r rxerr < "$stats/rx_errors"
    read -r txerr < "$stats/tx_errors"
    echo "Link: $uptime $rx $tx $rxerr $txerr"
    while read -r proto fields; do
        if [ "$proto" = Udp: ]; then echo "Udp: $fields"; fi
    done < /proc/net/snmp
}
udp_counts
"$@"
code=$?
udp_counts
if [ -f /data/trace.csv ]; then
    echo SAMPLES
    cat /data/trace.csv
fi
exit "$code"
"""


def with_counters(log):
    lines = [line for line in log.splitlines() if line.startswith("Udp:")]
    if len(lines) != 4:
        raise RuntimeError("missing Linux UDP counters")
    before, after = (linux_udp("\n".join(lines[i:i+2])) for i in (0, 2))
    links = [line.split()[1:] for line in log.splitlines() if line.startswith("Link:")]
    if links and len(links) != 2:
        raise RuntimeError("missing bridge interface counters")
    for stats, (uptime, rx, tx, rxerr, txerr) in zip((before, after), links):
        stats.update(elapsed_us=round(float(uptime)*1e6), rx_bytes=int(rx), tx_bytes=int(tx),
                     rx_errors=int(rxerr), tx_errors=int(txerr))
    # The original receive-buffer study captured UDP counters alone.
    delta = difference(before, after) if links else {k: v - before[k] for k, v in after.items()}
    summary = "namespace " + " ".join(f"{k}={v}" for k, v in delta.items())
    return "\n".join([s for s in log.splitlines() if not s.startswith(("Udp:", "Link:"))] + [summary])


def build(image, folder, players, ticks):
    # Build once with the repository read-only. Only the executables and the
    # verified recording are visible to the three isolated runtime containers.
    root = Path(__file__).resolve().parents[1]
    subprocess.run(["docker", "run", "--pull=never", "--rm", "--network", "none",
                    "-v", f"{root}:/src:ro", "-v", f"{folder}:/out", image, "sh", "-ec", """
        cmake -S /src -B /tmp/b -DENGINE_BUILD_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release \
              -DENGINE_BUILD_ANIMATION=OFF -DENGINE_BUILD_PHYSICS=OFF -DENGINE_BUILD_TERRAIN=OFF -DENGINE_BUILD_ASSETS=OFF \
              -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"
        cmake --build /tmp/b --parallel 4
        ctest --test-dir /tmp/b --output-on-failure --no-tests=error
        cp /tmp/b/siege_server /tmp/b/siege_client /out/
        ticks=$1
        shift
        for n do
            /tmp/b/breach --players "$n" --ticks "$ticks" --seed 2026 --record "/out/$n.trace"
        done
    """, "build", str(ticks), *map(str, players)], check=True)


def exercise(image, folder, out, players, ticks, receive_bytes=0, batch=1, fmt="full32", drain=0):
    bridge = docker("network", "create", "--internal", f"siege-{folder.name}")
    containers = {}

    def launch(name, *cmd):
        cid = docker("run", "--pull=never", "-d", "--read-only", "--network", bridge,
                     "--tmpfs", "/data:rw,noexec,nosuid",
                     "-v", f"{folder}:/match:ro", image, "sh", "-c", WRAPPER, "match", *cmd)
        containers[name] = cid
        address = docker("inspect", "-f", "{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}", cid)
        print(name, address, flush=True)
        return address

    try:
        split = players // 2
        recording = f"/match/{players}.trace"
        server = launch("server", "sh", "-ec",
                        'exec /match/siege_server --bind "$(hostname -i)" '
                        '--check-clock 1 --policy strict --drop-every 13 --trace /data/trace.csv "$@"',
                        "server", "--replay", recording, "--drop-player", str(split + 1),
                        "--send-batch", str(batch), "--snapshot-format", fmt,
                        "--drain-limit", str(drain),
                        *(["--receive-bytes", str(receive_bytes)] if receive_bytes else []))
        for name, first, count in [("left", 1, split), ("right", split + 1, players - split)]:
            launch(name, "/match/siege_client", "--replay", recording,
                   "--server", server, "--player", str(first), "--count", str(count),
                   "--check-clock", "1", "--lead-ticks", "2", "--delay-us", "3000",
                   "--jitter-us", "4000", "--batch-trace", "/data/trace.csv")
        exits = []
        for name, cid in containers.items():
            exits.append(int(docker("wait", cid, timeout=60 + ticks / 60)))
            output, _, samples = docker("logs", cid).partition("\nSAMPLES\n")
            log = with_counters(output)
            (out / f"{name}.txt").write_text(log + "\n")
            if samples:
                (out / f"{name}.csv").write_text(samples + "\n")
            print(log)
        return exits
    finally:
        for cid in containers.values():
            subprocess.run(["docker", "rm", "-f", cid], stdout=subprocess.DEVNULL)
        docker("network", "rm", bridge)


def verify_bridge(out, exits):
    if any(exits):
        raise RuntimeError(f"failed processes {exits}")
    clients = [out / "left.txt", out / "right.txt"]
    if int(report(out / "server.txt", "server")["source_ips"]) != 2:
        raise RuntimeError("expected workers at separate source addresses")
    if any(int(report(path, "client")["closing_uncertainty_us"]) < 1 for path in clients):
        raise RuntimeError("missing closing clock checks")
    return verify(out / "server.txt", clients)


def compare(args, folder):
    # Build and record once. Alternate which setting runs first in each pair.
    roles = ("server", "left", "right")
    recordings = {}
    for n in args.players:
        source = folder / f"{n}.trace"
        checksum = source.read_text().splitlines()[-1].split()[-1]
        recordings[str(n)] = dict(sha256=sha256(source), checksum=checksum, drop_player=n//2 + 1)
    header = dict(players=args.players, ticks=args.ticks, warmup=args.warmup, repeats=3, workers=[2],
                  hz=60, seed=2026, lead_ticks=2, delay_us=3000, jitter_us=4000, drop_every=13,
                  budget_us=25000, transport="Linux VM · isolated bridge", revision=revision(),
                  recordings=recordings,
                  binaries={p: sha256(folder / p) for p in ("siege_server", "siege_client")},
                  hosts=[dict(interface="eth0", role=i) for i in range(3)])
    compare_buffers = args.compare_receive_bytes and args.receive_bytes
    paired = compare_buffers or args.compare_batch or args.compare_drain
    if compare_buffers:
        requests = [args.receive_bytes, args.compare_receive_bytes]
        batch = args.send_batch or 1
        header.update(send_batches=[batch], drain_limits=[args.drain_limit],
                      snapshot_format=args.snapshot_format, receive_requests=requests)
        settings = [(f"receive-{size}", size, batch, args.drain_limit) for size in requests]
        archive_name = "buffers.jsonl"
    elif paired:
        batches = [1, args.compare_batch] if args.compare_batch else [args.send_batch or 1]
        header.update(send_batches=batches, snapshot_format=args.snapshot_format,
                      request=args.receive_bytes)
        if args.compare_drain:
            header["drain_limits"] = [0, args.compare_drain]
        settings = [(f"batch-{b}" + (f"-drain-{d}" if args.compare_drain else ""),
                     args.receive_bytes, b, d)
                    for b in batches for d in header.get("drain_limits", [0])]
        archive_name = "drains.jsonl" if args.compare_drain else "batches.jsonl"
    else:
        settings = [("default", 0, 1, 0), ("requested", args.compare_receive_bytes, 1, 0)]
        for label, size, _, _ in settings:
            (args.out / f"{label}.jsonl").write_text(json.dumps(dict(header, request=size)) + "\n")
    if paired:
        (args.out / archive_name).write_text(json.dumps(header) + "\n")
    observed = {}
    passed = True
    for n, repeat, name in schedule(header):
        for label, size, batch, drain in (settings if repeat % 2 else settings[::-1]):
            out = args.out / (f"{label}-{name}" if paired else f"{label}-{repeat}")
            out.mkdir()
            exits = exercise(args.image, folder, out, n, args.ticks + args.warmup, size, batch,
                             args.snapshot_format, drain)
            run = dict(n=n, run=repeat, mode="integrated", workers=2,
                       expected=recordings[str(n)]["checksum"], exit_codes=exits)
            if paired:
                run.update(send_batch=batch, snapshot_format=args.snapshot_format)
                if args.compare_drain or compare_buffers:
                    run["drain_limit"] = drain
                if compare_buffers:
                    run["receive_request"] = size
            else:
                archive_name = f"{label}.jsonl"
            logs = [out / f"{role}.txt" for role in roles]
            run["counters"] = [{k: int(v) for k, v in report(p, "namespace").items()} for p in logs]
            try:
                read_trial(run, args.warmup, args.ticks, out / "server.csv",
                           [p.read_text() for p in logs], [p.with_suffix(".csv") for p in logs[1:]])
                run["diagnostics"] = diagnostics(run)
                verify_bridge_buffers(run, size, observed if paired else {})
            except (ValueError, RuntimeError, KeyError, OSError) as exc:
                run.pop("timings_us", None)
                run.update(valid=False, passed=False, error=str(exc))
            with (args.out / archive_name).open("a") as archive:
                print(json.dumps(run, separators=(",", ":")), file=archive)
            print(f"N={n} {label} run {repeat}", "PASS" if run["passed"] else "FAIL",
                  run.get("error", ""), flush=True)
            passed &= run["passed"]
    return passed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, help="existing Linux C++20 and CMake image")
    parser.add_argument("--out", type=Path, required=True, help="new directory for logs and traces")
    parser.add_argument("--players", type=int, nargs="+", default=[145])
    parser.add_argument("--ticks", type=int, default=120)
    comparison = parser.add_mutually_exclusive_group()
    comparison.add_argument("--compare-receive-bytes", type=int,
                            help="compare --receive-bytes or the kernel default with this larger request")
    comparison.add_argument("--compare-batch", type=int, help="pair sendto with a Linux sendmmsg size")
    parser.add_argument("--send-batch", type=int, help="fixed send size for a read or buffer comparison")
    parser.add_argument("--drain-limit", type=int, default=0, help="fixed read limit for a buffer comparison")
    parser.add_argument("--compare-drain", type=int,
                        help="compare zero and this many nonblocking reads between send groups")
    parser.add_argument("--snapshot-format", choices=SNAPSHOT_FORMATS, default="full32")
    parser.add_argument("--receive-bytes", type=int, default=0, help="server receive buffer request in bytes")
    parser.add_argument("--warmup", type=int, default=0, help="additional ticks for paired runs")
    args = parser.parse_args()
    if any(not 2 <= n <= 8192 for n in args.players) or args.ticks < 1:
        parser.error("expected 2..8192 players and a positive tick count")
    if len(set(args.players)) != len(args.players):
        parser.error("expected distinct roster sizes")
    if args.compare_batch is not None and not 2 <= args.compare_batch <= 64:
        parser.error("expected a batch size from 2 to 64")
    compare_buffers = args.compare_receive_bytes and args.receive_bytes
    if compare_buffers and args.receive_bytes >= args.compare_receive_bytes:
        parser.error("expected two increasing receive buffer requests")
    if args.send_batch is not None and (args.compare_batch or not (args.compare_drain or compare_buffers)
                                        or not 1 <= args.send_batch <= 64):
        parser.error("a fixed send size from 1 to 64 requires a read or paired buffer comparison")
    if args.drain_limit and (not compare_buffers or not 1 <= args.drain_limit <= 256):
        parser.error("a fixed read limit from 1 to 256 requires two receive buffer requests")
    if args.compare_drain is not None and (not 1 <= args.compare_drain <= 256 or
                                           args.compare_receive_bytes is not None):
        parser.error("expected a drain limit from 1 to 256 and a fixed receive buffer")
    paired = compare_buffers or args.compare_batch or args.compare_drain
    if not paired and (len(args.players) > 1 or args.receive_bytes or args.snapshot_format != "full32"):
        parser.error("multiple rosters, fixed buffers and formats require a paired comparison")
    if not 0 <= args.receive_bytes < 2**31:
        parser.error("expected a receive buffer size within signed int range")
    if args.compare_receive_bytes is not None and not 1 <= args.compare_receive_bytes < 2**31:
        parser.error("expected a positive receive buffer size within signed int range")
    if args.warmup < 0 or (args.warmup and not (args.compare_receive_bytes or paired)):
        parser.error("warm-up applies to paired runs")
    args.out.mkdir(parents=True)
    with tempfile.TemporaryDirectory(dir=args.out.resolve()) as path:
        folder = Path(path)
        build(args.image, folder, args.players, args.ticks + args.warmup)
        if args.compare_receive_bytes or paired:
            return 0 if compare(args, folder) else 1
        exits = exercise(args.image, folder, args.out, args.players[0], args.ticks)
        result = verify_bridge(args.out, exits)
    print("match", *(f"{key}={value}" for key, value in result.items()))
    return 0 if result["budget_met"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
