"""Run the headless server and two client groups on an isolated Docker bridge."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile

from baseline import read_trial, revision, sha256
from host_counters import linux_udp
from host_study import diagnostics
from verify_match import report, verify


def docker(*args, timeout=60):
    return subprocess.check_output(["docker", *args], text=True, timeout=timeout).strip()


# The lightweight C++ image does not need Python. Sample only this process's
# network namespace, before opening and after closing its sockets.
WRAPPER = """
udp_counts() {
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
    summary = "namespace " + " ".join(f"{k}={v-before[k]}" for k, v in after.items())
    return "\n".join([line for line in log.splitlines() if not line.startswith("Udp:")] + [summary])


def build(image, folder, players, ticks):
    # Build once with the repository read-only. Only the executables and the
    # verified recording are visible to the three isolated runtime containers.
    root = Path(__file__).resolve().parents[1]
    subprocess.run(["docker", "run", "--pull=never", "--rm", "--network", "none",
                    "-v", f"{root}:/src:ro", "-v", f"{folder}:/out", image, "sh", "-ec", """
        cmake -S /src -B /tmp/b -DENGINE_BUILD_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release \
              -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"
        cmake --build /tmp/b --parallel 4
        ctest --test-dir /tmp/b --output-on-failure --no-tests=error
        cp /tmp/b/siege_server /tmp/b/siege_client /out/
        /tmp/b/breach --players "$1" --ticks "$2" --seed 2026 --record /out/match.trace
    """, "build", str(players), str(ticks)], check=True)


def exercise(image, folder, out, players, ticks, receive_bytes=0):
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
        server = launch("server", "sh", "-ec",
                        'exec /match/siege_server --bind "$(hostname -i)" --replay /match/match.trace '
                        '--check-clock 1 --policy strict --drop-every 13 --trace /data/trace.csv "$@"',
                        "server", "--drop-player", str(split + 1),
                        *(["--receive-bytes", str(receive_bytes)] if receive_bytes else []))
        for name, first, count in [("left", 1, split), ("right", split + 1, players - split)]:
            launch(name, "/match/siege_client", "--replay", "/match/match.trace",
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
    n = args.players
    source = folder / "match.trace"
    checksum = source.read_text().splitlines()[-1].split()[-1]
    roles = ("server", "left", "right")
    header = dict(players=[n], ticks=args.ticks, warmup=args.warmup, repeats=3, workers=[2],
                  hz=60, seed=2026, lead_ticks=2, delay_us=3000, jitter_us=4000, drop_every=13,
                  budget_us=25000, transport="Linux VM · isolated bridge", revision=revision(),
                  recordings={str(n): dict(sha256=sha256(source), checksum=checksum, drop_player=n//2+1)},
                  binaries={p: sha256(folder / p) for p in ("siege_server", "siege_client")},
                  hosts=[dict(interface="eth0", role=i) for i in range(3)])
    settings = [("default", 0), ("requested", args.compare_receive_bytes)]
    for label, size in settings:
        (args.out / f"{label}.jsonl").write_text(json.dumps(dict(header, request=size)) + "\n")
    passed = True
    for i in range(3):
        for label, size in (settings if i % 2 == 0 else settings[::-1]):
            out = args.out / f"{label}-{i+1}"
            out.mkdir()
            exits = exercise(args.image, folder, out, n, args.ticks + args.warmup, size)
            run = dict(n=n, run=i+1, mode="integrated", workers=2, expected=checksum, exit_codes=exits)
            logs = [out / f"{role}.txt" for role in roles]
            run["counters"] = [{k: int(v) for k, v in report(p, "namespace").items()} for p in logs]
            try:
                read_trial(run, args.warmup, args.ticks, out / "server.csv",
                           [p.read_text() for p in logs], [p.with_suffix(".csv") for p in logs[1:]])
                run["diagnostics"] = diagnostics(run)
                if (run["diagnostics"]["source_ips"] != 2 or
                        int(run["server"]["requested_rcvbuf_bytes"]) != size):
                    raise ValueError("unexpected server setup")
            except (ValueError, RuntimeError, KeyError, OSError) as exc:
                run.pop("timings_us", None)
                run.update(valid=False, passed=False, error=str(exc))
            with (args.out / f"{label}.jsonl").open("a") as archive:
                print(json.dumps(run, separators=(",", ":")), file=archive)
            print(f"{label} run {i+1}", "PASS" if run["passed"] else "FAIL", flush=True)
            passed &= run["passed"]
    return passed


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, help="existing Linux C++20 and CMake image")
    parser.add_argument("--out", type=Path, required=True, help="new directory for logs and traces")
    parser.add_argument("--players", type=int, default=145)
    parser.add_argument("--ticks", type=int, default=120)
    parser.add_argument("--compare-receive-bytes", type=int, help="pair the default with this request")
    parser.add_argument("--warmup", type=int, default=0, help="additional ticks for paired runs")
    args = parser.parse_args()
    if not 2 <= args.players <= 8192 or args.ticks < 1:
        parser.error("expected 2..8192 players and a positive tick count")
    if args.compare_receive_bytes is not None and not 1 <= args.compare_receive_bytes < 2**31:
        parser.error("expected a positive receive buffer size within signed int range")
    if args.warmup < 0 or (args.warmup and not args.compare_receive_bytes):
        parser.error("warm-up applies to paired runs")
    args.out.mkdir(parents=True)
    with tempfile.TemporaryDirectory(dir=args.out.resolve()) as path:
        folder = Path(path)
        build(args.image, folder, args.players, args.ticks + args.warmup)
        if args.compare_receive_bytes:
            return 0 if compare(args, folder) else 1
        exits = exercise(args.image, folder, args.out, args.players, args.ticks)
        result = verify_bridge(args.out, exits)
    print("match", *(f"{key}={value}" for key, value in result.items()))
    return 0 if result["budget_met"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
