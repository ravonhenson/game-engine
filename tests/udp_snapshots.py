"""One controlled comparison across the first fragmentation boundary."""
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from baseline import profiles
from baseline_report import read_matrix


def check(condition, message):
    if not condition:
        raise AssertionError(message)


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
    result = subprocess.run([sys.executable, "-B", tools / "baseline.py", "--compare-snapshots",
                             "--build", build, "--out", path, "--players", "145", "--workers", "2",
                             "--ticks", "13", "--warmup", "1", "--repeats", "1"], timeout=15)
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


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        compare(Path(sys.argv[1]), Path(folder))
