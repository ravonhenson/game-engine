"""Check all baseline controls, accounting boundaries and a false-positive replay."""
from copy import deepcopy
import json
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
from types import SimpleNamespace
from unittest.mock import patch

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from baseline import score, stages
from baseline_report import read_matrix
import dispatch_sweep
from dispatch_sweep import percentile
from network_study import fields, rows
from udp_clock import clocked_build, match_clock


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def boundaries():
    trace = [dict(tick=1, cutoff_us=1000, sealed_us=1010, published_us=1020, encoded_us=1030,
                  dispatched_us=26000, finished_us=29000, repair_packets=3,
                  missing_inputs=0, different_batch=0)]
    data = stages(trace, 0, 1, False)
    check(data["dispatch_us"] == [25000] and data["repair_us"] == [3000] and
          data["fanout_us"] == [24970], "repairs leaked into first send pass")
    for key in ("encoded_us", "finished_us"):
        try:
            stages([dict(trace[0], **{key: 1010})], 0, 1, False)
        except ValueError:
            continue
        raise AssertionError("accepted an unordered stage")


def contradictory_archives(header, runs, folder):
    index = next(i for i, run in enumerate(runs) if run["workers"] == 1)
    invalid = folder / "invalid.jsonl"

    def reject(change):
        altered = deepcopy(runs)
        run = altered[index]
        change(run, run["groups"][0])
        invalid.write_text("\n".join(map(json.dumps, [header, *altered])))
        try:
            read_matrix(invalid)
        except ValueError:
            return
        raise AssertionError("accepted contradictory worker evidence")

    def corrupt_sample(key, tick, value):
        def change(run, worker):
            worker["samples"][key][tick] = value
        reject(change)

    corrupt_sample("whole_us", 1, -1)
    corrupt_sample("send_us", 0, 1_000_000)
    corrupt_sample("overdue_us", 0, -1)
    reject(lambda r, w: w["client"].update(late_send_batches="99"))
    reject(lambda r, w: w["samples"].pop("queued"))
    reject(lambda r, w: w["client"].update(workload="interactive"))
    reject(lambda r, w: r["server"].update(replay_checked="0"))
    reject(lambda r, w: r.update(budget_met=not r["budget_met"]))
    reject(lambda r, w: r.update(partial_trace=[]))
    reject(lambda r, w: r.update(exit_codes=[]))


def matrix(build, folder):
    path = folder / "short.jsonl"
    cmd = [sys.executable, "-B", tools / "baseline.py", "--build", build, "--out", path,
           "--players", "5", "--warmup", "1", "--ticks", "13", "--repeats", "1"]
    proc = subprocess.run(cmd, timeout=12)
    header, runs = read_matrix(path)
    check(len(runs) == 5 and all(r["valid"] for r in runs), "incomplete control matrix")
    check((proc.returncode == 0) == all(r["passed"] for r in runs), "wrong matrix verdict")
    check({(r["mode"], r["workers"]) for r in runs} == {
        ("simulation", 0), ("replication", 1), ("integrated", 1),
        ("replication", 2), ("integrated", 2)}, "missing workload")
    html = folder / "report.html"
    subprocess.run([sys.executable, "-B", tools / "baseline_report.py", path, "--html", html],
                   timeout=3, check=True)
    embedded = html.read_text().split('id="results">')[1].split('</script>')[0]
    check(json.loads(embedded)["runs"] == runs, "report lost trial samples")
    contradictory_archives(header, runs, folder)
    truncated = folder / "truncated.jsonl"
    truncated.write_text("\n".join(path.read_text().splitlines()[:-1]))
    try:
        read_matrix(truncated)
    except ValueError:
        pass
    else:
        raise AssertionError("accepted an incomplete matrix")
    for r in runs:
        samples, server = r["samples"], r["server"]
        check(all(len(values) == 14 for values in samples.values()), "lost warm-up")
        check(server["checksum"] == header["recordings"]["5"]["checksum"], "wrong recording")
        check(int(server["wall_us"]) > 0, "missing process accounting")
        if not r["workers"]:
            check("dispatch" not in r["timings_us"] and not r["groups"], "synthetic dispatch")
            continue
        check(server["acked"] == "70/70" and server["injected_drops"] == "1" and
              server["replay_checked"] == "1", "wrong delivery or missing replay comparison")
        check(sum(int(w["client"]["clients"]) for w in r["groups"]) == 5, "wrong roster")
        check(all(len(w["samples"]["send_us"]) == 14 for w in r["groups"]), "lost batch")
        dispatch = samples["dispatch_us"]
        for i, delay in enumerate(dispatch):
            check(delay == sum(samples[k][i] for k in ("seal_us", "update_us", "encode_us", "fanout_us")),
                  "stages do not partition dispatch")
        check(r["timings_us"]["dispatch"]["p99"] == percentile(dispatch[1:], 99), "wrong p99")
        check(r["passed"] == (percentile(dispatch[1:], 99) < 25000), "wrong budget")
        # The control must fail even when its emitted state and ACKs were perfect.
        samples["different_batch"][0] = 1
        server["different_batches"] = "1"
        score(r, 1)
        check(not r["valid"] and not r["passed"], "wrong warm-up commands accepted")


def sweep_wrong_input(build, folder):
    build = clocked_build(build, folder)
    launch = subprocess.Popen

    def start(cmd, *args, **kwargs):
        if cmd[0] == build / "siege_server":
            # Reserve space for a burst from all 32 players on small host queues.
            cmd = [*cmd, "--receive-bytes", "65536"]
        elif cmd[0] == build / "siege_client":
            # Only the worker switches player 25 from blocked movement to neutral.
            # Every state checksum still matches. Tick 51 is in warm-up.
            idx = cmd.index("--replay") + 1
            lines = cmd[idx].read_text().splitlines(keepends=True)
            check(lines[51][24] == "6", "unexpected workload")
            lines[51] = lines[51][:24] + "4" + lines[51][25:]
            cmd = list(cmd)
            cmd[idx] = folder / "alternate.trace"
            cmd[idx].write_text("".join(lines))
        return launch(cmd, *args, **kwargs)

    options = SimpleNamespace(build=build, ticks=9, warmup=51, live=False)
    with match_clock(folder / "sweep.sock", workers=1), patch.object(subprocess, "Popen", start):
        result = dispatch_sweep.run(options, 32, folder)

    check(result.get("server") and result.get("client"), f"missing sweep summaries {result}")
    server, client = result["server"], result["client"]
    check(server["missing_inputs"] == "0" and server["acked"] == "1920/1920",
          f"incomplete sweep delivery {server}")
    check(client["mismatches"] == "0" and server["checksum"] == client["checksum"] == result["expected"],
          f"sweep state diverged from {result['expected']} with server {server['checksum']} and {client}")
    changed = [row["tick"] for row in rows(folder / "server.csv") if row["different_batch"]]
    check(server["different_batches"] == "1" and changed == [51],
          f"expected only tick 51 to differ, got {changed}")
    check(not result["valid"] and not result["passed"], f"sweep accepted wrong input {result}")
    check("differing" in result.get("error", ""), f"wrong sweep rejection {result.get('error')}")


def wrong_input(build, folder):
    trace = folder / "one.trace"
    subprocess.run([build / "breach", "--players", "1", "--ticks", "1", "--seed", "37",
                    "--record", trace], check=True)
    move, _, checksum = trace.read_text().splitlines()[1].split()
    check(move == "8", "unexpected input fixture")
    cmd = [build / "siege_server", "--mode", "replication", "--replay", trace]
    with subprocess.Popen([*cmd, "--port", "0"], stdout=subprocess.PIPE, text=True) as server:
        try:
            address = ("127.0.0.1", int(fields(server.stdout.readline())["port"]))
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client:
                client.settimeout(3)
                client.sendto(struct.pack("!4sQIII", b"SG\x01\x01", 123, 1, 1, 1), address)
                epoch = struct.unpack("!4sQIQB", client.recv(1200))[3]
                client.sendto(struct.pack("!4sQQIB", b"SG\x01\x03", epoch, 1, 1, 4), address)
                check(struct.unpack_from("!Q", client.recv(1200), 20)[0] == int(checksum),
                      "replication used live inputs")
                client.sendto(struct.pack("!4sQQI", b"SG\x01\x04", epoch, 1, 1), address)
            summary = fields(server.communicate(timeout=3)[0])
            check(server.returncode == 1 and summary["different_batches"] == "1" and
                  summary["missing_inputs"] == "0" and summary["acked"] == "1/1",
                  "precomputed snapshot masked incorrect command")
        finally:
            if server.poll() is None:
                server.kill()
    trace.write_text(trace.read_text().replace(checksum, "0"))
    for mode in ("simulation", "replication", "integrated"):
        proc = subprocess.run([build / "siege_server", "--mode", mode, "--replay", trace],
                              timeout=2, capture_output=True, text=True)
        check(proc.returncode != 0 and "checksum mismatch" in proc.stderr, "bad recording accepted")


if __name__ == "__main__":
    boundaries()
    with tempfile.TemporaryDirectory() as folder:
        matrix(Path(sys.argv[1]), Path(folder))
        sweep_wrong_input(Path(sys.argv[1]), Path(folder))
        wrong_input(Path(sys.argv[1]), Path(folder))
