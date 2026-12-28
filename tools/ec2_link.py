"""Measure the lab's outbound allowance with private, reverse TCP transfers."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
import inspect
import json
from pathlib import Path
import select
import shlex
import subprocess
import tempfile
import time

from run_distributed_benchmark import Host, inventory, wait_for_host


def guest(server, workers, index, seconds):
    """Sent over authenticated SSH. Stop on control-channel EOF or the local deadline."""
    import json
    from pathlib import Path
    import re
    import select
    import subprocess
    import sys
    import time

    iface = subprocess.check_output(["ip", "-4", "route", "show", "default"], text=True).split()[4]
    stats = Path("/sys/class/net") / iface / "statistics"

    def sample():
        ena = subprocess.check_output(["sudo", "-n", "ethtool", "-S", iface], text=True, timeout=5)
        counters = {k: int(v) for k, v in re.findall(r"(\w+)_allowance_exceeded: (\d+)", ena)}
        if not {"bw_out", "bw_in", "pps"} <= counters.keys():
            raise RuntimeError("missing ENA allowance counters")
        for key in ("rx_bytes", "tx_bytes"):
            counters[key] = int((stats / key).read_text())
        counters["us"] = time.monotonic_ns() // 1000
        return counters

    processes = []
    deadline = time.monotonic() + seconds + 45
    try:
        for role in ([index] if index else range(1, workers + 1)):
            # One listener for each reverse TCP test, bound only to the private IP.
            flags = (["-c", server, "-R", "-P", "3", "-t", str(seconds + 40)] if index else
                     ["-s", "-1", "-B", server])
            cmd = ["timeout", "-k", "3", str(seconds + 45), "iperf3", "-p", str(5200 + role)]
            processes.append(subprocess.Popen(cmd + flags, stdin=subprocess.DEVNULL,
                                               stdout=subprocess.DEVNULL))
        time.sleep(0.5)
        if any(p.poll() is not None for p in processes):
            raise RuntimeError("iperf3 startup failed")
        print("ready", flush=True)
        previous = None
        while time.monotonic() < deadline:
            if not select.select([sys.stdin], [], [], 20)[0] or not sys.stdin.readline():
                break
            if any(p.poll() is not None for p in processes):
                raise RuntimeError("private transfer stopped early")
            now = sample()
            diff = {k: v - previous[k] for k, v in now.items()} if previous else {}
            print(json.dumps(diff), flush=True)
            previous = now
    finally:
        for p in processes:
            if p.poll() is None:
                p.terminate()
        for p in processes:
            p.wait(timeout=6)


def plateau(samples, baseline):
    """Require 90 continuous seconds near baseline with server bandwidth pressure."""
    duration = 0
    for item in reversed(samples):
        if not (0.85 * baseline <= item["worker_rx_mbps"] <= 1.15 * baseline and
                item["hosts"][0]["bw_out"] > 0 and
                all(not h["pps"] and not h["bw_in"] for h in item["hosts"])):
            break
        duration += item["hosts"][0]["us"]
        if duration >= 90_000_000:
            return True
    return False


def receive(process):
    if not select.select([process.stdout], [], [], 15)[0]:
        raise RuntimeError("timed out waiting for calibration host")
    line = process.stdout.readline()
    if not line:
        raise RuntimeError("lost a calibration host")
    return line.strip()


def monitor(hosts, address, seconds, baseline, out):
    processes = []
    samples = []
    with ExitStack() as stack:
        for role, host in enumerate(hosts):
            source = inspect.getsource(guest) + f"\nguest({address!r}, {len(hosts)-1}, {role}, {seconds})"
            cmd = ["ssh", *host.options, host.target, shlex.join(["python3", "-u", "-c", source])]
            proc = stack.enter_context(subprocess.Popen(cmd, stdin=subprocess.PIPE,
                                                        stdout=subprocess.PIPE, text=True))
            processes.append(proc)
            if receive(proc) != "ready":
                raise RuntimeError("unexpected calibration greeting")

        def read():
            for proc in processes:
                proc.stdin.write("sample\n")
                proc.stdin.flush()
            return [json.loads(receive(p)) for p in processes]

        read()
        start = time.monotonic()
        while time.monotonic() - start + 4.5 < seconds:
            time.sleep(5)
            counters = read()
            if any(min(host.values()) < 0 or not host["us"] for host in counters):
                raise ValueError("invalid interface counters")
            server, *workers = counters
            row = dict(elapsed_s=round(time.monotonic() - start, 2), hosts=counters,
                       server_tx_mbps=round(server["tx_bytes"] * 8 / server["us"], 1),
                       worker_rx_mbps=round(sum(h["rx_bytes"] * 8 / h["us"] for h in workers), 1))
            samples.append(row)
            print(json.dumps(row, separators=(",", ":")), file=out, flush=True)
            if len(samples) % 12 == 1 or server["bw_out"]:
                print(row["elapsed_s"], "s, worker RX", row["worker_rx_mbps"],
                      "Mbit/s, server bw_out +", server["bw_out"], flush=True)
            if plateau(samples, baseline):
                break
        # Signal all hosts together, including the one-shot listeners.
        for proc in processes:
            proc.stdin.close()
        if any(p.wait(timeout=10) for p in processes):
            raise RuntimeError("a calibration process failed")
    return plateau(samples, baseline)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--key", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True, help="new JSON Lines file")
    parser.add_argument("--seconds", type=int, default=3600, help="maximum transfer time")
    args = parser.parse_args()
    if not args.key.is_file() or args.out.exists() or not 5 <= args.seconds <= 3900:
        parser.error("provide an SSH key, a new path and a duration of 5 to 3900 seconds")
    lab = inventory()
    if not lab.get("link_test") or lab["instance_type"] != "c7i.xlarge":
        parser.error("requires the private link_test option on a c7i.xlarge lab")
    rate = subprocess.check_output([
        "aws", "--region", lab["region"], "ec2", "describe-instance-types", "--instance-types",
        lab["instance_type"], "--query",
        "InstanceTypes[0].NetworkInfo.NetworkCards[0].BaselineBandwidthInGbps",
        "--output", "text", "--no-cli-pager"], text=True, timeout=30)
    baseline = float(rate) * 1000
    with tempfile.TemporaryDirectory() as tmp, ThreadPoolExecutor(max_workers=4) as pool:
        known = Path(tmp) / "known_hosts"
        known.write_text("".join(pool.map(lambda h: wait_for_host(lab["region"], h), lab["hosts"])))
        hosts = [Host(h["public_ip"], args.key, known, "") for h in lab["hosts"]]
        if min(pool.map(lambda h: h.remaining(), hosts)) < args.seconds + 120:
            parser.error("insufficient time before the guest shutdown")
        with args.out.open("x") as out:
            print(json.dumps(dict(instance_type=lab["instance_type"], workers=len(hosts) - 1,
                                  baseline_mbps=baseline, limit_s=args.seconds)), file=out, flush=True)
            reached = monitor(hosts, lab["hosts"][0]["private_ip"], args.seconds, baseline, out)
            print(json.dumps(dict(plateau=reached)), file=out)
            return 0 if reached else 1


if __name__ == "__main__":
    raise SystemExit(main())
