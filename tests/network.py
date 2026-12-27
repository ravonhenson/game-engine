"""Launch independent binaries. Verify delivery accounting without asserting host speed."""
import json
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from dispatch_sweep import measure
from network_study import fields


def check(condition, reason):
    if not condition:
        raise AssertionError(reason)


def percentile(values):
    result = sorted(values)[len(values) - 1 - len(values) // 100]
    return "missing" if result == float("inf") else str(result)


def dispatch(build, folder):
    # Exclude the warm-up only from timing. Nearest rank allows one slow
    # sample in a hundred. A p99 of exactly 25 ms misses the target.
    timeline = []
    for i, delay in enumerate([40000] + [3000] * 98 + [24999, 25000]):
        due = 1_000_000 + i * 1_000_000 // 60
        timeline.append(dict(tick=i + 1, cutoff_us=due, sealed_us=due + 1000,
                             published_us=due + 2000, dispatched_us=due + delay))
    good = measure(timeline, 1, 100)
    check(good["p99_us"] == 24999 and good["late"] == 1, "incorrect warm-up or percentile")
    timeline[-2]["dispatched_us"] += 1
    slow = measure(timeline, 1, 100)
    check(slow["p99_us"] == 25000 and slow["late"] == 2, "incorrect dispatch threshold")

    output = folder / "dispatch.jsonl"
    proc = subprocess.run([sys.executable, "-B", tools / "dispatch_sweep.py", "--build", build,
                           "--players", "4", "--ticks", "12", "--warmup", "2",
                           "--repeats", "1", "--out", output])
    header, run = map(json.loads, output.read_text().splitlines())
    check(run["valid"] and run["server"]["injected_drops"] == "1", "invalid strict run")
    samples = run["dispatch_us"][header["warmup"]:]
    check(len(samples) == 12 and int(percentile(samples)) == run["p99_us"], "wrong samples")
    check((proc.returncode == 0) == run["passed"] == (run["p99_us"] < 25000), "wrong verdict")


def policies(build, folder):
    subprocess.run([sys.executable, "-B", tools / "network_study.py", "--build", build,
                    "--out", folder, "--players", "4", "--ticks", "12", "--seed", "42",
                    "--drop-every", "3", "--delay-us", "500", "--jitter-us", "1000"], check=True)
    html = (folder / "index.html").read_text()
    data = json.loads(html.split('<script id="results" type="application/json">')[1].split("</script>")[0])
    strict, eventual = data["runs"]
    check(strict["stats"]["checksum"] == eventual["stats"]["checksum"], "state divergence")
    for run in data["runs"]:
        check(run["valid"] and run["stats"]["injected_drops"] == "4", "invalid trial")
        observed = run["arrivals"]
        holes = [(t, p) for t, row in enumerate(observed, 1)
                 for p, value in enumerate(row, 1) if value is None]
        expected = [] if run["policy"] == "strict" else [(3, 1), (6, 1), (9, 1)]
        check(holes == expected, f"unexpected missing deliveries {holes}")
        for mode, score in enumerate(run["scores"]):
            whole, recipients = [], []
            for t, server in enumerate(run["server"]):
                due = server["cutoff_us"]
                check(server["first_input_us"] < due <= server["sealed_us"] <=
                      server["published_us"] <= server["dispatched_us"], "timestamp order")
                row = []
                for p in range(4):
                    candidates = observed[t:] if mode else observed[t:t+1]
                    at = min((r[p] for r in candidates if r[p]), default=float("inf"))
                    row.append(at - due)
                whole.append(max(row))
                recipients.extend(row)
            check(score["whole_p99_us"] == percentile(whole), "incorrect whole-tick latency")
            check(score["recipient_p99_us"] == percentile(recipients), "incorrect recipient latency")


def authority(build):
    with subprocess.Popen([build / "siege_server", "--port", "0", "--players", "1", "--ticks", "1"],
                          text=True, stdout=subprocess.PIPE) as server:
        try:
            address = ("127.0.0.1", int(fields(server.stdout.readline())["port"]))
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as client, \
                    socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as other:
                client.settimeout(3)
                client.sendto(struct.pack("!4sQIII", b"SG\x01\x01", 123, 1, 1, 1), address)
                tag, nonce, player, epoch, policy = struct.unpack("!4sQIQB", client.recv(1200))
                check((tag, nonce, player, policy) == (b"SG\x01\x02", 123, 1, 0), "join")
                # Correct command on the wrong socket and invalid movement on the right socket.
                other.sendto(struct.pack("!4sQQIB", b"SG\x01\x03", epoch, 1, 1, 8), address)
                client.sendto(struct.pack("!4sQQIB", b"SG\x01\x03", epoch, 1, 1, 9), address)
                frame = client.recv(1200)
                check(struct.unpack("!ii", frame[34:]) == (375, -2500), "missing input moved player")
                other.sendto(struct.pack("!4sQQI", b"SG\x01\x04", epoch, 1, 1), address)
                client.sendto(struct.pack("!4sQQI", b"SG\x01\x04", epoch, 1, 1), address)
            summary = fields(server.communicate(timeout=3)[0])
            check(server.returncode == 1 and summary["missing_inputs"] == "1" and
                  summary["rejected"] == "3" and summary["acked"] == "1/1",
                  "bad endpoint or missing input accepted")
        finally:
            if server.poll() is None:
                server.kill()


def manual(build, folder, split=False):
    path = folder / "manual.trace"
    subprocess.run([build / "breach", "--players", "2", "--ticks", "12", "--record", path],
                   check=True)
    args = [build / "siege_server", "--port", "0", "--players", "2", "--ticks", "12"]
    with subprocess.Popen(args, stdout=subprocess.PIPE, text=True) as server:
        try:
            port = fields(server.stdout.readline())["port"]
            if split:
                bot = [build / "siege_client", "--bots", "--replay", path, "--player", "2",
                       "--port", port]
                with subprocess.Popen(bot, stdout=subprocess.PIPE, text=True) as worker:
                    try:
                        player = subprocess.check_output([build / "live_feed_test", "--single", port],
                                                         text=True, timeout=5)
                        bots, _ = worker.communicate(timeout=3)
                        check(worker.returncode == 0 and bots.startswith("bots first=2 clients=1")
                              and player.startswith("player id=1 "), "incorrect player ownership")
                    finally:
                        if worker.poll() is None:
                            worker.kill()
            else:
                log = subprocess.check_output([build / "live_feed_test", path, port],
                                              text=True, timeout=5)
                check(fields(log)["workload"] == "interactive", "unlabelled manual override")
            output, _ = server.communicate(timeout=3)
            check(server.returncode == 0 and fields(output)["missing_inputs"] == "0" and
                  fields(output)["replay_checked"] == "0",
                  "manual inputs missed the server")
            if split:
                check(fields(output)["acked"] == "24/24" and fields(bots)["checksum"] ==
                      fields(player)["checksum"] == fields(output)["checksum"],
                      "independent player and bot did not receive the same final state")
        finally:
            if server.poll() is None:
                server.kill()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as path:
        dispatch(Path(sys.argv[1]), Path(path))
        policies(Path(sys.argv[1]), Path(path))
        manual(Path(sys.argv[1]), Path(path))
        manual(Path(sys.argv[1]), Path(path), split=True)
    authority(Path(sys.argv[1]))
