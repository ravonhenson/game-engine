"""Compare two recovery policies on the same verified Siege recording, using real loopback UDP."""
import argparse
import csv
import json
from pathlib import Path
import subprocess
import sys


def fields(line):
    return dict(token.split("=", 1) for token in line.split() if "=" in token)


def rows(path):
    with path.open(newline="") as file:
        for row in csv.DictReader(file):
            yield {key: int(value) for key, value in row.items()}


def read_trial(server_path, clients_path, players, ticks):
    # Include every scheduled observation. Missing entries are explicit zeroes in the CSV.
    server = list(rows(server_path))
    if len(server) != ticks or any(s["tick"] != i for i, s in enumerate(server, 1)):
        raise ValueError("incomplete server timeline")
    arrivals = []
    records = rows(clients_path)
    for s in server:
        at = []
        for player in range(1, players + 1):
            line = next(records, None)
            if not line or (line["tick"], line["player"], line["cutoff_us"]) != (
                    s["tick"], player, s["cutoff_us"]):
                raise ValueError("client and server timelines do not match")
            at.append(line["verified_us"] or None)
        arrivals.append(at)
    if next(records, None) is not None:
        raise ValueError("extra receiver records")
    return dict(server=server, arrivals=arrivals)


def trial(args, folder, source, policy, checksum):
    server_csv = folder / (policy + "-server.csv")
    clients_csv = folder / (policy + "-clients.csv")
    server_cmd = [str(args.build / "siege_server"), "--players", str(args.players),
                  "--ticks", str(args.ticks), "--policy", policy, "--port", "0",
                  "--drop-every", str(args.drop_every), "--trace", str(server_csv)]
    with subprocess.Popen(server_cmd, stdout=subprocess.PIPE, text=True) as server:
        try:
            ready = fields(server.stdout.readline())
            if "port" not in ready:
                raise RuntimeError("server failed to bind a loopback port")
            client_cmd = [str(args.build / "siege_client"), "--port", ready["port"],
                          "--replay", str(source), "--trace", str(clients_csv),
                          "--lead-ticks", str(args.lead_ticks),
                          "--delay-us", str(args.delay_us), "--jitter-us", str(args.jitter_us)]
            client = subprocess.run(client_cmd, stdout=subprocess.PIPE, text=True,
                                    timeout=40 + args.ticks / 60)
            output, _ = server.communicate(timeout=35)
        finally:
            if server.poll() is None:
                server.kill()
    print(output + client.stdout, end="", flush=True)
    if not output or not client.stdout:
        raise RuntimeError("incomplete UDP trial")
    summary, *scores = client.stdout.splitlines()
    stats = fields(output)
    valid = (server.returncode == client.returncode == 0 and stats["checksum"] == checksum
             and fields(summary)["mismatches"] == "0" and stats["missing_inputs"] == "0")
    return dict(policy=policy, valid=valid, stats=stats, client=fields(summary),
                scores=[fields(s) for s in scores],
                **read_trial(server_csv, clients_csv, args.players, args.ticks))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/headless"))
    parser.add_argument("--out", type=Path)
    parser.add_argument("--players", type=int, default=8)
    parser.add_argument("--ticks", type=int, default=120)
    parser.add_argument("--seed", type=int, default=2026)
    parser.add_argument("--drop-every", type=int, default=7)
    parser.add_argument("--lead-ticks", type=int, choices=(1, 2, 3), default=2)
    parser.add_argument("--delay-us", type=int, default=0)
    parser.add_argument("--jitter-us", type=int, default=0)
    args = parser.parse_args()
    if min(args.delay_us, args.jitter_us, args.drop_every) < 0 or args.delay_us + args.jitter_us > 30000:
        parser.error("nonnegative fault settings required, combined delay at most 30000 us")
    folder = args.out or args.build / "network-study"
    folder.mkdir(parents=True, exist_ok=True)
    source = folder / "inputs.trace"
    cmd = [str(args.build / "breach"), "--players", str(args.players), "--ticks", str(args.ticks),
           "--seed", str(args.seed), "--record", str(source)]
    checksum = fields(subprocess.check_output(cmd, text=True))["checksum"]
    runs = [trial(args, folder, source, p, checksum) for p in ("strict", "eventual")]
    data = dict(players=args.players, ticks=args.ticks, seed=args.seed, drop=args.drop_every,
                delay=args.delay_us, jitter=args.jitter_us, lead=args.lead_ticks, runs=runs)
    # Offline report, no service or network dependency.
    template = Path(__file__).with_name("network_view.html").read_text()
    view = folder / "index.html"
    view.write_text(template.replace("/*RESULTS*/", json.dumps(data, separators=(",", ":"))))
    print(view.resolve())
    return 0 if all(r["valid"] for r in runs) else 1


if __name__ == "__main__":
    sys.exit(main())
