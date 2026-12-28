"""Check wire formats and recovery over loopback, independently of runner scheduling."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import ExitStack
from copy import deepcopy
import json
import os
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from baseline import profiles, repair_totals, score, snapshot_layout
from baseline_report import read_matrix


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def drive_clock(listener, matches):
    # All three processes must have drained their ready sockets before time
    # advances. A worker that finishes its final ACK interval retires on EOF.
    for _ in range(matches):
        with ExitStack() as stack:
            peers = []
            for _ in range(3):
                peer = stack.enter_context(listener.accept()[0])
                peer.settimeout(5)
                peers.append(peer)
            while peers:
                requests = {peer: step for peer in peers if (step := peer.recv(1))}
                if not requests:
                    break
                earliest = min(requests.values())
                peers = list(requests)
                for peer in peers:
                    peer.sendall(earliest)


def run_matches(build, output, matches, *args):
    # Use the unmodified research runners and scorer. Timings from these
    # temporary test binaries are virtual and must never be used for capacity.
    with socket.socket(socket.AF_UNIX) as listener, ThreadPoolExecutor(1) as pool:
        path = str(output.with_suffix(".sock"))
        listener.bind(path)
        listener.listen(3)
        listener.settimeout(5)
        clock = pool.submit(drive_clock, listener, matches)
        cmd = [sys.executable, "-B", *args, "--build", build, "--out", output,
               "--workers", "2", "--warmup", "1", "--repeats", "1"]
        result = subprocess.run(cmd, env=dict(os.environ, SNAPSHOT_TEST_CLOCK=path), timeout=15)
        clock.result()
        return result


def compare(build, root):
    bad = subprocess.run([build / "siege_server", "--drain-limit", "257"],
                         capture_output=True, text=True, timeout=3)
    check(bad.returncode == 1 and "listening" not in bad.stdout, "accepted excessive read limit")
    for size in ([0, 65] if sys.platform.startswith("linux") else [0, 2, 65]):
        bad = subprocess.run([build / "siege_server", "--send-batch", str(size)],
                             capture_output=True, text=True, timeout=3)
        check(bad.returncode == 1 and "listening" not in bad.stdout, "accepted invalid batch")
        if size == 2:
            check("requires Linux sendmmsg" in bad.stderr, "unsupported method silently ignored")
    path = root / "comparison.jsonl"
    result = run_matches(build, path, 3, tools / "baseline.py", "--compare-snapshots",
                         "--players", "145", "--ticks", "13")
    head, trials = read_matrix(path)
    check(len(trials) == 3 and all(t["valid"] for t in trials), "incomplete delivery")
    check((result.returncode == 0) == all(t["passed"] for t in trials), "incorrect verdict")
    check(len({profiles(head, r)[0][2] for r in range(3)}) == 3, "unbalanced order")
    check(len({t["server"]["checksum"] for t in trials}) == 1, "different final states")
    # Exact sizes including the 34-byte application headers, before injection.
    fragments = {"full32": [1186, 42], "grid16-fixed": [610, 38], "grid16": [614]}
    for trial in trials:
        sizes = fragments[trial["snapshot_format"]]
        server = trial["server"]
        check(server["acked"] == "2030/2030" and int(server["repair_packets"]) >= len(sizes),
              "lost repair")
        check(int(server["initial_packets"]) == 2030 * len(sizes) - 1, "wrong packet count")
        check(int(server["initial_bytes"]) == 2030 * sum(sizes) - sizes[0], "wrong payload")

    def reject(change):
        edited = deepcopy(trials)
        change(edited[-1])
        bad = root / "invalid.jsonl"
        bad.write_text("\n".join(map(json.dumps, [head, *edited])))
        try:
            read_matrix(bad)
        except ValueError:
            return
        raise AssertionError("inconsistent comparison accepted")

    reject(lambda t: t.update(snapshot_format="full32"))
    reject(lambda t: t["groups"][1]["client"].update(snapshot_format="full32"))
    reject(lambda t: t["server"].update(snapshot_format="full32"))
    reject(lambda t: t["server"].update(initial_packets="1"))
    reject(lambda t: t["server"].update(payload_bytes="1"))
    reject(lambda t: t["server"].update(sndbuf_bytes="1"))

    # Use one real grid16 session as a fixture for paired archive validation.
    scalar = deepcopy(trials[-1])
    scalar.update(send_batch=1)
    scalar["server"]["source_ips"] = "2"
    batched = deepcopy(scalar)
    batched.update(send_batch=16)
    # 13 normal ticks of 145 datagrams plus one tick of 144.
    batched["server"].update(send_batch="16", send_api="sendmmsg", initial_calls="139",
                             drain_interval="16")
    head.pop("snapshot_formats")
    head.update(send_batches=[1, 16], snapshot_format="grid16", request=0)
    trials = [scalar, batched]
    path.write_text("\n".join(map(json.dumps, [head, *trials])))
    read_matrix(path)
    reject(lambda t: t.update(send_batch=1))
    reject(lambda t: t["server"].update(send_api="sendto"))
    reject(lambda t: t["server"].update(initial_calls="140"))
    reject(lambda t: t["server"].update(initial_partial="1"))
    reject(lambda t: t["server"].update(repair_calls="0"))
    reject(lambda t: t["samples"].update(repair_packets=[999999] * 14))
    reject(lambda t: t["server"].update(rcvbuf_bytes="1"))

    head.update(send_batches=[1], drain_limits=[0, 64])
    scalar.update(drain_limit=0)
    drained = deepcopy(scalar)
    drained.update(drain_limit=64)
    drained["server"].update(drain_limit="64")
    drained["samples"].update(drain_gaps=[4] * 14)
    trials = [scalar, drained]
    path.write_text("\n".join(map(json.dumps, [head, *trials])))
    read_matrix(path)
    reject(lambda t: t.update(drain_limit=0))
    reject(lambda t: t["server"].update(drain_limit="1"))
    reject(lambda t: t["server"].update(drain_inputs="3"))
    reject(lambda t: t["samples"].update(drain_gaps=[0] * 14))
    reject(lambda t: t["samples"].update(drain_full=[1] * 14))
    reject(lambda t: t["samples"].update(initial_drain_us=[1000000] * 14))

    # Keep both send and receive scheduling fixed. The actual receive buffer
    # must increase even when the smaller request ran second.
    head.pop("request")
    head.update(drain_limits=[64], receive_requests=[212992, 1048576])
    small = deepcopy(drained)
    small.update(receive_request=212992)
    small["server"].update(requested_rcvbuf_bytes="212992", rcvbuf_bytes="425984")
    large = deepcopy(drained)
    large.update(receive_request=1048576)
    large["server"].update(requested_rcvbuf_bytes="1048576", rcvbuf_bytes="2097152")
    for trials in ([small, large], [large, small]):
        path.write_text("\n".join(map(json.dumps, [head, *trials])))
        read_matrix(path)
        reject(lambda t: t["server"].update(rcvbuf_bytes=trials[0]["server"]["rcvbuf_bytes"]))
        reject(lambda t: t["server"].update(requested_rcvbuf_bytes="1"))
        reject(lambda t: t["server"].update(sndbuf_bytes="1"))
        reject(lambda t: t["groups"][0]["client"].update(rcvbuf_bytes="1"))
        reject(lambda t: t.update(receive_request=trials[0]["receive_request"]))
        reject(lambda t: t.update(drain_limit=0))
    reject(lambda t: t["server"].update(rcvbuf_bytes="4194304"))


def scoring_boundaries(trial):
    # With 92 measured ticks the slowest dispatch is p99. Test the budget
    # directly instead of using the speed of the machine running this test.
    for delay in (24_999, 25_000):
        slow = deepcopy(trial)
        slow["samples"]["dispatch_us"][-1] = slow["samples"]["fanout_us"][-1] = delay
        slow["server"]["dispatch_p99_us"] = str(delay)
        score(slow, 1)
        check(slow["valid"] and slow["passed"] == (delay < 25_000), "incorrect dispatch budget")

    missed = deepcopy(trial)
    missed["samples"]["missing_inputs"][1] = 1
    missed["server"]["missing_inputs"] = "1"
    score(missed, 1)
    check(not missed["valid"] and not missed["passed"], "missed input accepted")


def delta(build, root):
    # A one-tick recording permits only final drain retries.
    single = dict(n=3, server=dict(repair_packets=1, repair_snapshots=1, early_repairs=0,
                                   early_injected=0, delta_repairs=0),
                  samples=dict(repair_packets=[0], repair_snapshots=[0], repair_fresh=[0],
                               early_snapshots=[0], early_us=[0], fanout_us=[0]))
    check(repair_totals(single, [snapshot_layout("delta8", 3, 1)]) == (46, [0]), "one-tick drain")
    path = root / "parallel.jsonl"
    batch = 16 if sys.platform.startswith("linux") else 1
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    result = run_matches(build, path, 1, tools / "host_study.py", "local", "--players", "31",
                         "--port", str(port), "--ticks", "92", "--receive-bytes", "65536",
                         "--send-batch", str(batch), "--drain-limit", "64", "--fanout-threads", "3",
                         "--early-repairs", "4", "--snapshot-format", "delta8")
    result.check_returncode()
    head, (trial,) = read_matrix(path)
    check(head["worker_hosts"] == trial["worker_hosts"] == 1, "loopback host count")
    check(trial["passed"] and trial["server"]["acked"] == "2883/2883", "incomplete delta run")
    # The seventh loss hits anchor 91. Six earlier drops affect offsets.
    check(int(trial["server"]["initial_bytes"]) == 31 * (12 * 158 + 81 * 96) - 6 * 96 - 158,
          "wrong delta wire bytes")
    check(trial["server"]["early_injected"] == "7" and trial["server"]["delta_repairs"] == "6",
          "expected six delta repairs and the lost anchor at tick 91")
    scoring_boundaries(trial)
    for mutate in (lambda t: t["server"].update(fanout_threads="2"),
                   lambda t: t["server"].update(delta_repairs="999"),
                   lambda t: t["server"].update(early_injected="8"),
                   lambda t: t["samples"]["early_snapshots"].__setitem__(1, 5),
                   lambda t: t["samples"]["repair_fresh"].__setitem__(0, 1),
                   lambda t: t.update(early_repairs=3)):
        bad = deepcopy(trial)
        mutate(bad)
        path.write_text(json.dumps(head) + "\n" + json.dumps(bad))
        try:
            read_matrix(path)
        except ValueError:
            continue
        raise AssertionError("accepted inconsistent delta or parallel accounting")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        root = Path(folder)
        build = Path(sys.argv[1]).resolve()
        fixture = root / "bin"
        fixture.mkdir()
        (fixture / "breach").symlink_to(build / "breach")
        for role in ("server", "client"):
            (fixture / f"siege_{role}").symlink_to(build / f"snapshot_{role}")
        compare(fixture, root)
        delta(fixture, root)
