"""Exercise independent UDP workers, clock translation and strict match accounting."""
from contextlib import ExitStack
from pathlib import Path
import socket
import struct
import subprocess
import sys
import tempfile
import time

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from network_study import fields, rows
from verify_match import report, verify


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def start(cleanup, command):
    proc = cleanup.enter_context(subprocess.Popen(command, stdout=subprocess.PIPE, text=True))
    cleanup.callback(lambda: proc.kill() if proc.poll() is None else None)
    return proc


def groups(build, folder):
    trace = folder / "input.trace"
    roster = ["--players", "5", "--ticks", "12"]
    subprocess.run([build / "breach", *roster, "--record", trace], check=True)
    cmd = [build / "siege_client", "--replay", trace, "--server", "127.0.0.1"]
    for invalid in (["--player", "5", "--count", "2"], ["--count", "1"],
                    ["--server", "0.0.0.0"]):
        check(subprocess.run(cmd + invalid, timeout=3).returncode != 0, "invalid group accepted")

    server_log = folder / "server.txt"
    logs = [folder / "left.txt", folder / "right.txt"]
    with ExitStack() as cleanup:
        server = start(cleanup, [build / "siege_server", *roster, "--port", "0",
                                 "--receive-bytes", "65536", "--drop-every",
                                 "4", "--drop-player", "3", "--trace", folder / "server.csv"])
        port = fields(server.stdout.readline())["port"]
        workers = [start(cleanup, [*cmd, "--port", port, "--player", str(first),
                                   "--count", str(count), "--trace", log.with_suffix(".csv"),
                                   "--batch-trace", log.with_suffix(".batches")])
                   for (first, count), log in zip([(1, 2), (3, 3)], logs)]
        for proc, file in zip([server, *workers], [server_log, *logs]):
            file.write_text(proc.communicate(timeout=5)[0])
            check(proc.returncode == 0, file.read_text())

    result = verify(server_log, logs[::-1])
    check(result["remote_updates"] == 240, "incomplete match")
    check(result["max_clock_uncertainty_us"] >= 1, "clock was not sampled")
    summary = report(server_log, "server")
    check(int(summary["injected_drops"]) == 3, "loss fixture")
    check(summary["requested_rcvbuf_bytes"] == "65536" and int(summary["rcvbuf_bytes"]) > 0,
          "kernel receive-buffer request or observation missing")
    server_rows = list(rows(folder / "server.csv"))
    observed = set()
    for log in logs:
        slowest = [0] * len(server_rows)
        for item in rows(log.with_suffix(".csv")):
            cutoff = server_rows[item["tick"] - 1]["cutoff_us"]
            check(cutoff == item["cutoff_us"] <= item["verified_us"], "mixed time domains")
            observed.add((item["tick"], item["player"]))
            i = item["tick"] - 1
            slowest[i] = max(slowest[i], item["verified_us"] - cutoff)
        check([b["whole_us"] for b in rows(log.with_suffix(".batches"))] == slowest,
              "worker maxima do not match per-player receipts in tick order")
    check(len(observed) == 60, "incorrect group membership")
    stale = folder / "stale.txt"
    stale.write_text(logs[0].read_text().replace("session=", "session=9"))
    for invalid in (logs[:1], [*logs, logs[1]], [stale, logs[1]]):
        try:
            verify(server_log, invalid)
        except ValueError:
            continue
        raise AssertionError("accepted missing, duplicate or stale worker")


def shifted_clock(build, folder):
    # The test server's clock starts 9,000 seconds ahead of the client.
    trace = folder / "one.trace"
    subprocess.run([build / "breach", "--players", "1", "--ticks", "1", "--seed", "37",
                    "--record", trace], check=True)
    move, _, checksum = trace.read_text().splitlines()[1].split()
    check(move == "8", "unexpected reference movement")
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock, ExitStack() as cleanup:
        sock.bind(("127.0.0.1", 0))
        sock.settimeout(3)
        client = start(cleanup, [build / "siege_client", "--port", str(sock.getsockname()[1]),
                                 "--server", "127.0.0.1", "--replay", trace,
                                 "--trace", folder / "shift.csv"])
        data, addr = sock.recvfrom(1200)
        _, nonce, player, _, _ = struct.unpack("!4sQIII", data)
        base = time.monotonic_ns() // 1000
        epoch = nonce + 9_000_000_000

        def now():
            return epoch - 250_000 + time.monotonic_ns() // 1000 - base

        sock.sendto(struct.pack("!4sQIQB", b"SG\x01\x02", nonce, player, epoch, 0), addr)
        probes = 0
        while True:
            packet = sock.recv(1200)
            if packet[3] == 3:
                break
            check(packet[3] == 6, "missing clock request")
            probes += 1
            # Lose the first probe. A later one must still establish the timeline.
            if probes > 1:
                sock.sendto(b"SG\x01\x07" + packet[4:] + struct.pack("!QQ", now(), now()), addr)
        check(probes > 1 and struct.unpack("!QQIB", packet[4:]) == (epoch, 1, 1, 8),
              "input was not scheduled in the negotiated session")
        time.sleep(max(0, epoch - now()) / 1_000_000)
        sock.sendto(struct.pack("!4sQQQIHii", b"SG\x01\x05", epoch, 1, int(checksum),
                                1, 0, 410, -2465), addr)
        check(sock.recv(1200) == struct.pack("!4sQQI", b"SG\x01\x04", epoch, 1, 1),
              "ACK used the wrong session")
        output, _ = client.communicate(timeout=3)
        check(client.returncode == 0, output)
        sample = next(rows(folder / "shift.csv"))
        check(sample["cutoff_us"] == epoch <= sample["verified_us"] < epoch + 1_000_000,
              "verification time was not translated")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        groups(Path(sys.argv[1]), Path(folder))
        shifted_clock(Path(sys.argv[1]), Path(folder))
