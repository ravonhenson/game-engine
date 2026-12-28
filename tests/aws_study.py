"""Exercise the AWS study offline with the real headless programs on loopback."""
import json
from pathlib import Path
import shutil
import socket
import subprocess
import sys
import tempfile
import threading
from types import SimpleNamespace
from unittest import TestCase
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import ec2_summary
from ec2_link import plateau
import run_distributed_benchmark as study
from baseline_report import read_matrix
from host_study import capture


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def planning():
    def sample(rate=1560, allowance=10, pps=0):
        return dict(worker_rx_mbps=rate,
                    hosts=[dict(us=5_000_000, bw_out=allowance, bw_in=0, pps=pps)])

    history = [sample(12000, 0)] * 5 + [sample()] * 17
    check(not plateau(history, 1562), "classified a short slowdown as sustained")
    check(plateau(history + [sample()], 1562), "missed sustained server bandwidth pressure")
    for invalid in (sample(12000), sample(allowance=0), sample(pps=1), sample(700)):
        check(not plateau(history + [invalid], 1562), "ambiguous link bottleneck")
    check(not plateau([sample()] * 9 + [sample(12000)] + [sample()] * 9, 1562),
          "combined nonconsecutive samples")
    trials = list(study.schedule(study.STUDY, False))
    check([t[1] for t in trials] == [1, 2] and all(t[2] == study.STUDY for t in trials), "sweep")
    check(study.trial_flags(study.STUDY) == "--players 288 320 336 432 --ticks 600 --warmup 60 "
          "--repeats 3".split(), "changed the default workload")
    long = dict(study.STUDY, players=[320, 336], ticks=18000, repeats=2)
    trials = list(study.schedule(long, True))
    check(len({t[0] for t in trials}) == 8 and [t[1] for t in trials] == [1, 2, 1, 2, 2, 1, 2, 1] and
          all(len(t[2]["players"]) == t[2]["repeats"] == 1 for t in trials), "isolated trials")
    check(study.time_limit(trials[0][2]) > 18060 / 60 + 40, "limit shorter than a trial")


def pinned(root):
    """The bundle comes from the requested commit and matches the local scoring tools."""
    def git(*args):
        return subprocess.check_output(["git", "-c", "user.name=t", "-c", "user.email=t@t", *args],
                                       cwd=root, text=True)
    source = study.ROOT
    names = subprocess.check_output(["git", "ls-files", "CMakeLists.txt", "engine", "apps", "games",
                                     "networking", "tools"], cwd=source, text=True).split()
    for name in names:
        if (source / name).is_file():
            (root / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(source / name, root / name)
    git("init", "-q")
    git("add", ".")
    git("commit", "-qm", "baseline")
    with patch.object(study, "ROOT", root):
        head, archive = study.bundle()
        (root / "networking/udp.cpp").write_text("changed")
        git("commit", "-qam", "engine work")
        check(study.bundle(head) == (head, archive) and study.bundle()[0] != head, "moving baseline")
        (root / "tools/baseline.py").write_text("changed")
        TestCase().assertRaisesRegex(ValueError, "baseline.py", study.bundle, head)


def exercise(build, root):
    lab = dict(region="us-east-2", zone="us-east-2a", placement_group="lab",
               instance_type="c7i.xlarge", ami="ami-test", hosts=[
        dict(id=f"i-{i}", public_ip=f"192.0.2.{i}", private_ip=f"10.77.0.{i}")
        for i in (10, 11, 12)])
    instances = [[h["id"], h["private_ip"], h["public_ip"], "lab", "us-east-2a",
                  "c7i.xlarge", "ami-test", "running"] for h in reversed(lab["hosts"])]
    group = dict(strategy="spread", level="rack", state="available")

    def inventory():
        output = [json.dumps(item) for item in (lab, group, instances)]
        with patch.object(study.subprocess, "check_output", side_effect=output):
            return study.inventory()

    check(inventory()["hosts"] == lab["hosts"], "wrong host order")
    group["strategy"] = "cluster"
    TestCase().assertRaisesRegex(ValueError, "rack-level", inventory)
    group["strategy"] = "spread"
    instances[0][3] = "unrelated"
    TestCase().assertRaisesRegex(ValueError, "disagree", inventory)
    lab["hosts"][1]["id"] = "i-10"
    TestCase().assertRaisesRegex(ValueError, "distinct", inventory)
    lab["hosts"][1]["id"] = "i-11"
    with patch.object(study.subprocess, "check_output", return_value="SIEGE_READY ssh-ed25519 AAAA\r\n"):
        check(study.wait_for_host(lab["region"], lab["hosts"][0]) == "192.0.2.10 ssh-ed25519 AAAA\n",
              "wrong SSH key pin")

    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    barriers = {n: threading.Barrier(n + 1) for n in (1, 2)}

    class LocalHost:
        def __init__(self, address, key, known, work):
            self.home = root / address

        def build(self, archive):
            self.home.mkdir()

        def remaining(self):
            return left

        def capture(self, server, role, workers, workload, label, tuning, options):
            check(server == "10.77.0.10" and workload == study.SMOKE and
                  not tuning and not options and label.endswith(f"-series-{workers}"), "wrong workload")
            args = SimpleNamespace(build=build, server="127.0.0.1", port=port, workers=workers,
                                   interface="lo0" if sys.platform == "darwin" else "lo",
                                   link_mbps=None, players=[8], ticks=13, warmup=1, repeats=1,
                                   receive_bytes=0, send_batch=1, drain_limit=0,
                                   snapshot_format="full32")
            folder = self.home / label / "data"
            passed = capture(args, role, folder, barriers[workers])
            if lost_role == (workers, role):
                return 255
            if workers == 1 and role == 1:
                (folder / "8-1.csv").unlink()
                return 1
            return int(not passed)

        def collect(self, label, dest):
            shutil.copytree(self.home / label, dest)

    left, lost_role = 3600, None
    lab["placement"] = dict(group, verified_at="now")
    args = SimpleNamespace(out=root / "study", key=None, smoke=True, revision="HEAD",
                           isolate=False, server_receive_default=None, server_send_default=None,
                           worker_receive_default=None, receive_bytes=0, repair_limit=None)
    with patch.object(study, "inventory", return_value=lab), \
         patch.object(study, "wait_for_host", return_value=""), \
         patch.object(study, "bundle", return_value=("test", b"")), \
         patch.object(study, "Host", LocalHost):
        check(not study.run(args), "accepted incomplete study")
        # A lost SSH session keeps its evidence and stops before the next series.
        shutil.rmtree(root / "192.0.2.10"), shutil.rmtree(root / "192.0.2.11")
        shutil.rmtree(root / "192.0.2.12")
        lost_role, args.out = (1, 1), root / "lost"
        TestCase().assertRaisesRegex(RuntimeError, "role exits", study.run, args)
        check((args.out / "series-1/results.jsonl").exists() and
              not (args.out / "series-2").exists(), "lost partial evidence or kept going")
        for host in ("10", "11", "12"):
            shutil.rmtree(root / f"192.0.2.{host}")
        left, args.out = 60, root / "late"
        TestCase().assertRaisesRegex(RuntimeError, "until instance shutdown", study.run, args)
    args.out = root / "study"
    for n in (1, 2):
        path = args.out / f"series-{n}"
        head, runs = read_matrix(path / "results.jsonl")
        check(len(head["hosts"]) == n + 1 and (path / "report.html").exists(), "missing report")
        check(runs[0]["valid"] == (n == 2), "lost failure or skipped second series")

    # Reduce the same evidence and keep identifying metadata out of it.
    host = """System time     : 0.000001 seconds fast of NTP time
     bw_out_allowance_exceeded: {}
net.core.rmem_default = 212992
cpu0 10 0 {} 100 0 0 5 0 0 0
"""
    for name, values in (("before", (3, 10)), ("after", (7, 110))):
        (args.out / f"series-2/role-0/{name}.txt").write_text(host.format(*values))
    summary = ec2_summary.read_study(args.out)
    failed, passed = [entry["trials"][0] for entry in summary["series"]]
    server = summary["series"][1]["hosts"][0]
    check(not failed["passed"] and failed["error"] and passed["passed"] and
          passed["timed_ticks"] == 13 and passed["first_missed_tick"] is None and
          len(passed["roles"]) == 3, "wrong reduction")
    check(server["allowance_exceeded"] == {"bw_out": 4} and server["cores"]["cpu0"]["busy"] == 100 and
          server["sysctl"] == {"rmem_default": 212992}, "wrong host counters")
    ec2_summary.sanitized(json.dumps(passed), "trial")
    ec2_summary.sanitized("ac6e266196855959b96d", "hash")
    ec2_summary.sanitized('"tx_bytes":102200577082,"payload_bytes":"102200577082" initial_bytes=154216304646', "counters")
    for secret in ("10.77.0.10", "i-0123456789abcdef0", "123456789012",
                   '"account":"123456789012"'):
        TestCase().assertRaisesRegex(ValueError, "identifying", ec2_summary.sanitized, secret, "x")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        planning()
        (Path(tmp) / "repo").mkdir()
        pinned(Path(tmp) / "repo")
        exercise(Path(sys.argv[1]), Path(tmp))
