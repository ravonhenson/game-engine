"""Run the existing host study over SSH on the instances in infra/aws."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from datetime import datetime, timezone
import hashlib
import ipaddress
import json
from pathlib import Path
import re
import secrets
import shlex
import subprocess
import sys
import time

from baseline import WIRE_FORMATS
from host_study import merge

ROOT = Path(__file__).resolve().parents[1]
INFRA = ROOT / "infra" / "aws"
STUDY = dict(players=[288, 320, 336, 432], workers=[1, 2], ticks=600, warmup=60, repeats=3)
SMOKE = dict(players=[8], workers=[1, 2], ticks=60, warmup=5, repeats=1)
REMOTE_TOOLS = ("baseline", "host_study", "host_counters", "network_study", "dispatch_sweep",
                "verify_match")


def trial_flags(workload):
    return ["--players", *map(str, workload["players"]), "--ticks", str(workload["ticks"]),
            "--warmup", str(workload["warmup"]), "--repeats", str(workload["repeats"])]


def time_limit(workload):
    """Worst case for one series. host_study allows each trial 40 s beyond its schedule."""
    trials = len(workload["players"]) * workload["repeats"]
    return 60 + trials * (41 + (workload["ticks"] + workload["warmup"]) // 60)


def bundle(revision="HEAD"):
    # Use one immutable revision for all hosts. Exclude local files, infrastructure,
    # history, assets and the renderer. CMake also needs sources for sibling targets.
    paths = ["CMakeLists.txt", "engine/CMakeLists.txt", "apps/benchmark/ecs.cpp",
             "apps/battlefield/CMakeLists.txt", "apps/battlefield/playback.cpp",
             "apps/battlefield/live_feed.cpp"]
    for folder in ("apps/network", "games/siege", "networking"):
        paths.append(f"{folder}/CMakeLists.txt")
    for folder in ("engine/ecs", "engine/simulation", "games/siege", "networking",
                   "apps/headless", "apps/network"):
        paths.extend([f"{folder}/*.cpp", f"{folder}/*.h"])
    paths.extend(f"tools/{name}.py" for name in REMOTE_TOOLS)
    head = subprocess.check_output(["git", "rev-parse", "--verify", f"{revision}^{{commit}}"],
                                   cwd=ROOT, text=True).strip()
    # The controller scores with local Python. Both sides must run the same code.
    scoring = [f"tools/{name}.py" for name in (*REMOTE_TOOLS, "baseline_report")]
    changed = subprocess.check_output(["git", "diff", "--name-only", head, "--", *scoring,
                                       "tools/baseline_view.html"], cwd=ROOT, text=True).split()
    if changed:
        raise ValueError(f"local scoring tools differ from {head}: {', '.join(changed)}")
    return head, subprocess.check_output(["git", "archive", "--format=tar", head, *paths], cwd=ROOT)


def inventory():
    lab = json.loads(subprocess.check_output(
        ["terraform", f"-chdir={INFRA}", "output", "-json", "lab"]))
    hosts = lab["hosts"]
    if len(hosts) not in (3, 4) or any(len({h[field] for h in hosts}) != len(hosts)
                             for field in ("id", "public_ip", "private_ip")):
        raise ValueError("expected three or four distinct EC2 instances")
    for host in hosts:
        ipaddress.IPv4Address(host["public_ip"])
        if ipaddress.IPv4Address(host["private_ip"]) not in ipaddress.ip_network("10.77.0.0/24"):
            raise ValueError("unexpected lab subnet")

    # A stale local state file or three different IPs cannot prove host separation.
    def describe(*args):
        return json.loads(subprocess.check_output(
            ["aws", "--region", lab["region"], "ec2", *args, "--output", "json", "--no-cli-pager"],
            timeout=40))

    placement = describe("describe-placement-groups", "--group-names", lab["placement_group"],
                         "--query", "PlacementGroups[0].{strategy:Strategy,level:SpreadLevel,state:State}")
    if placement != dict(strategy="spread", level="rack", state="available"):
        raise ValueError("lab requires an available rack-level spread placement group")
    actual = describe("describe-instances", "--instance-ids", *[h["id"] for h in hosts], "--query",
                      "Reservations[].Instances[].[InstanceId,PrivateIpAddress,PublicIpAddress,"
                      "Placement.GroupName,Placement.AvailabilityZone,InstanceType,ImageId,State.Name]")
    expected = [[h["id"], h["private_ip"], h["public_ip"], lab["placement_group"], lab["zone"],
                 lab["instance_type"], lab["ami"], "running"] for h in hosts]
    if sorted(actual) != sorted(expected):
        raise ValueError("live EC2 instances or placement disagree with Terraform")
    lab["placement"] = dict(**placement, verified_at=datetime.now(timezone.utc).isoformat())
    return lab


def wait_for_host(region, host):
    # The boot script publishes the public host key through the signed AWS API.
    deadline = time.monotonic() + 600
    while time.monotonic() < deadline:
        console = subprocess.check_output([
            "aws", "--region", region, "ec2", "get-console-output", "--instance-id", host["id"],
            "--latest", "--query", "Output", "--output", "text", "--no-cli-pager"],
            text=True, timeout=40)
        if "SIEGE_BOOT_FAILED" in console:
            raise RuntimeError(f"{host['id']} failed to bootstrap, inspect its EC2 console")
        match = re.search(r"SIEGE_READY (ssh-ed25519 [A-Za-z0-9+/=]+)", console)
        if match:
            return f"{host['public_ip']} {match[1]}\n"
        time.sleep(10)
    raise TimeoutError(f"{host['id']} did not publish a host key within ten minutes")


class Host:
    def __init__(self, address, key, known_hosts, work):
        self.target = f"ubuntu@{address}"
        self.options = ["-F", "/dev/null", "-i", str(key), "-o", "BatchMode=yes",
                        "-o", "IdentitiesOnly=yes", "-o", "StrictHostKeyChecking=yes",
                        "-o", f'UserKnownHostsFile="{known_hosts.resolve()}"',
                        "-o", "HostKeyAlgorithms=ssh-ed25519", "-o", "GlobalKnownHostsFile=/dev/null",
                        "-o", "ConnectTimeout=15", "-o", "ServerAliveInterval=15"]
        self.work = work

    def build(self, archive):
        # The directory name identifies the bundle, so later invocations reuse the
        # same executables. An interrupted build has no marker and starts over.
        cmd = f"""set -e
umask 077
if [ -e {self.work}/.built ]; then cat >/dev/null; exit 0; fi
rm -rf {self.work}
mkdir {self.work}
cd {self.work}
tar -xf -
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DENGINE_BUILD_GRAPHICS=OFF -DBUILD_TESTING=OFF -DENGINE_BUILD_PROJECTS=OFF -DENGINE_BUILD_ANIMATION=OFF -DENGINE_BUILD_PHYSICS=OFF -DENGINE_BUILD_TERRAIN=OFF -DENGINE_BUILD_ASSETS=OFF
cmake --build build --parallel 4 --target breach siege_server siege_client
touch .built
"""
        subprocess.run(["ssh", *self.options, self.target, cmd], input=archive,
                       check=True, timeout=360)

    def remaining(self):
        """Seconds until the fallback shutdown scheduled by bootstrap.sh."""
        cmd = "awk 'NR == FNR {end = $1; next} {print int(end - $1)}' /run/siege-deadline /proc/uptime"
        return int(subprocess.check_output(["ssh", *self.options, self.target, cmd],
                                           text=True, timeout=40))

    def capture(self, server, role, workers, workload, label, tuning=None, options=()):
        limit = time_limit(workload)
        # Write straight into the series folder so a killed run leaves its evidence.
        # timeout signals the whole process group, including the running trial.
        args = shlex.join(["timeout", "-k", "10", str(limit),
                           "python3", "-B", "tools/host_study.py", "capture", "--build", "build",
                           "--server", server, "--role", str(role), "--workers", str(workers),
                           "--out", f"{label}/data", *trial_flags(workload), *options])
        # Socket buffer settings apply to this host and only for this series.
        tune = "" if not tuning else f"""
previous=$(sysctl {' '.join(tuning)} | tr -d ' ')
trap 'sudo -n sysctl -qw $previous' EXIT
""" + "\n".join(f"sudo -n sysctl -qw {key}={value}" for key, value in tuning.items())
        cmd = f"""set -e
cd {self.work}
mkdir {label}
iface=$(ip -4 route show default | awk 'NR == 1 {{print $5}}')
observe() {{
    chronyc tracking
    sudo -n ethtool -S "$iface"
    sysctl net.core.rmem_default net.core.rmem_max net.core.wmem_default
    grep '^cpu' /proc/stat
    sed 's/^/softnet /' /proc/net/softnet_stat
}}{tune}
observe >{label}/before.txt
code=0
{args} --interface "$iface" || code=$?
observe >{label}/after.txt
exit "$code"
"""
        try:
            return subprocess.run(["ssh", *self.options, self.target, cmd],
                                  timeout=limit + 60).returncode
        except subprocess.TimeoutExpired:
            return 124

    def collect(self, label, dest):
        subprocess.run(["scp", "-qr", *self.options,
                        f"{self.target}:{self.work}/{label}", str(dest)],
                       check=True, timeout=300)


def series(hosts, server, workers, workload, out, name, run_id, tuning=None, options=(),
           worker_tuning=None):
    roles = range(workers + 1)
    # Extra workers share the worker machines evenly. Interface and host counters
    # then cover every process on a machine, so do not add them up.
    machines = len(hosts) - 1
    place = [hosts[0 if not i else 1 + (i - 1) % machines] for i in roles]
    if options:
        options = [*options, "--worker-hosts", str(min(workers, machines))]
    # A guest shutdown in the middle of a series would look like a game failure.
    needed = time_limit(workload) + 120
    left = min(host.remaining() for host in hosts)
    if left < needed:
        raise RuntimeError(f"{left} s until instance shutdown, {name} may need {needed} s")
    folder = out / name
    folder.mkdir()
    label = f"{run_id}-{name}"
    labels = [label if i <= machines else f"{label}-p{i}" for i in roles]
    print(f"Starting {name}", flush=True)
    with ThreadPoolExecutor(max_workers=len(roles)) as pool:
        # Keep management transfers outside every machine's measurement interval.
        runs = [pool.submit(place[i].capture, server, i, workers, workload, labels[i],
                            worker_tuning if i else tuning,
                            options)
                for i in roles]
        codes = [run.result() for run in runs]
        (folder / "exits.json").write_text(json.dumps(codes))
        dirs = [folder / f"role-{i}" for i in roles]
        list(pool.map(lambda i: place[i].collect(labels[i], dirs[i]), roles))
    # A failed trial still has useful traces. Score it and render the report.
    archive = folder / "results.jsonl"
    passed = merge([d / "data" for d in dirs], archive)
    subprocess.run([sys.executable, "-B", ROOT / "tools/baseline_report.py", archive,
                    "--html", folder / "report.html"], check=True)
    # Codes 0 and 1 are measurements. SSH loss, timeouts and setup errors are not,
    # and a stranded role could contaminate the next series.
    if any(code not in (0, 1) for code in codes):
        raise RuntimeError(f"{name} stopped on role exits {codes}, evidence kept in {folder}")
    return passed and not any(codes)


def schedule(workload, isolate):
    """Yield (name, workers, workload). Isolated trials cannot desynchronize later ones and
    get their own host counters, which matters once a trial outlasts the 30 s join window."""
    if not isolate:
        for workers in workload["workers"]:
            yield f"series-{workers}", workers, workload
        return
    for r in range(workload["repeats"]):
        for n in workload["players"]:
            for workers in workload["workers"][::-1 if r % 2 else 1]:
                yield (f"series-{workers}-n{n}-r{r + 1}", workers,
                       dict(workload, players=[n], repeats=1))


def run(args):
    workload = dict(SMOKE) if args.smoke else {key: getattr(args, key) for key in STUDY}
    # Reject a mismatched checkout before touching the lab.
    head, archive = bundle(args.revision)
    lab = inventory()
    args.out.mkdir(mode=0o700, parents=True)
    digest = hashlib.sha256(archive).hexdigest()
    work, run_id = f"study-{digest[:16]}", secrets.token_hex(4)
    tuning = {f"net.core.{key}_default": value for key, value in (
        ("rmem", args.server_receive_default), ("wmem", args.server_send_default)) if value}
    worker_tuning = ({"net.core.rmem_default": args.worker_receive_default}
                     if args.worker_receive_default else {})
    options = []
    if args.receive_bytes:
        # Linux caps the request at rmem_max. Raise it on the server for each series.
        tuning["net.core.rmem_max"] = args.receive_bytes
        options = ["--receive-bytes", str(args.receive_bytes), "--send-batch", str(args.send_batch),
                   "--drain-limit", str(args.drain_limit), "--snapshot-format", args.snapshot_format,
                   "--fanout-threads", str(args.fanout_threads), "--early-repairs", str(args.early_repairs)]
        if args.repair_limit is not None:
            options += ["--repair-limit", str(args.repair_limit)]
    manifest = dict(lab=lab, head=head, sha256=digest, work=work, run_id=run_id,
                    workload=workload, isolate=args.isolate,
                    server_tuning=tuning, server_options=options,
                    worker_tuning=worker_tuning)
    (args.out / "lab.json").write_text(json.dumps(manifest, indent=2))
    known = args.out / "known_hosts"
    print(f"Waiting for EC2 bootstrap before sending headless sources at {head}", flush=True)
    with ThreadPoolExecutor(max_workers=len(lab["hosts"])) as pool:
        keys = pool.map(lambda h: wait_for_host(lab["region"], h), lab["hosts"])
        known.write_text("".join(keys))
        hosts = [Host(h["public_ip"], args.key, known, work) for h in lab["hosts"]]
        list(pool.map(lambda h: h.build(archive), hosts))
    server = lab["hosts"][0]["private_ip"]
    results = [series(hosts, server, workers, trials, args.out, name, run_id, tuning,
                      options, worker_tuning)
               for name, workers, trials in schedule(workload, args.isolate)]
    return all(results)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--key", type=Path, required=True, help="local Ed25519 identity file")
    parser.add_argument("--out", type=Path, required=True, help="new local results directory")
    parser.add_argument("--revision", default="HEAD", help="commit to build and score with")
    parser.add_argument("--smoke", action="store_true",
                        help="short 8-player connectivity check, ignores the workload options")
    parser.add_argument("--players", nargs="+", type=int, default=STUDY["players"])
    parser.add_argument("--workers", nargs="+", type=int, choices=(1, 2, 4, 6), default=STUDY["workers"],
                        help="client processes, spread evenly over the worker machines")
    parser.add_argument("--ticks", type=int, default=STUDY["ticks"], help="measured ticks")
    parser.add_argument("--warmup", type=int, default=STUDY["warmup"])
    parser.add_argument("--repeats", type=int, default=STUDY["repeats"])
    parser.add_argument("--isolate", action="store_true",
                        help="capture each trial as its own series, for long confirmation runs")
    parser.add_argument("--server-receive-default", type=int, metavar="BYTES",
                        help="separate experiment: net.core.rmem_default on the server only")
    parser.add_argument("--server-send-default", type=int, metavar="BYTES",
                        help="separate experiment: net.core.wmem_default on the server only")
    parser.add_argument("--worker-receive-default", type=int, metavar="BYTES",
                        help="separate experiment: net.core.rmem_default on the workers only")
    parser.add_argument("--receive-bytes", type=int, default=0,
                        help="server receive buffer request, enables the options below")
    parser.add_argument("--send-batch", type=int, default=1)
    parser.add_argument("--drain-limit", type=int, default=0)
    parser.add_argument("--fanout-threads", type=int, default=1, choices=range(1, 9))
    parser.add_argument("--early-repairs", type=int, default=0, metavar="N")
    parser.add_argument("--repair-limit", type=int, help="snapshots resent per tick, 0 for no limit")
    parser.add_argument("--snapshot-format", choices=WIRE_FORMATS, default="full32")
    args = parser.parse_args()
    if ((args.receive_bytes and args.receive_bytes < 4096) or not 1 <= args.send_batch <= 64 or
            not 0 <= args.drain_limit <= 256 or (not args.receive_bytes and (
                args.send_batch != 1 or args.drain_limit or args.early_repairs or
                args.fanout_threads != 1 or args.repair_limit is not None or args.snapshot_format != "full32"))):
        parser.error("server options require --receive-bytes, sends of 1 to 64 and 0 to 256 reads")
    if not args.key.is_file() or args.out.exists():
        parser.error("provide an existing key and a new output directory")
    if (min(args.players) < max(2, args.fanout_threads) or not 0 <= args.early_repairs <= 32 or
            max(args.players) > 8192 or args.warmup < 0 or
            min(args.ticks, args.repeats) < 1 or len(set(args.players)) != len(args.players) or
            len(set(args.workers)) != len(args.workers) or
            any(size is not None and size < 4096
                for size in (args.server_receive_default, args.server_send_default,
                             args.worker_receive_default))):
        parser.error("invalid roster, worker list, duration or buffer size")
    if args.worker_receive_default and max(args.workers) > 2:
        parser.error("processes sharing a machine cannot tune and restore its buffers separately")
    try:
        return 0 if run(args) else 1
    except (OSError, ValueError, KeyError, RuntimeError, subprocess.SubprocessError) as exc:
        parser.error(str(exc))
    finally:
        print("When finished, clean up the lab with terraform -chdir=infra/aws destroy",
              file=sys.stderr)


if __name__ == "__main__":
    raise SystemExit(main())
