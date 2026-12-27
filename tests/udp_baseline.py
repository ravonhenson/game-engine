"""Check all baseline controls, accounting boundaries and a false-positive replay."""
import json
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from baseline import score, stages
from baseline_report import read_matrix
from dispatch_sweep import percentile
from network_study import fields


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
        check(server["acked"] == "70/70" and server["injected_drops"] == "1", "wrong delivery")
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
        wrong_input(Path(sys.argv[1]), Path(folder))
