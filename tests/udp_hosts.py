"""Exercise per-role capture, clock checks, counters and strict cross-role scoring."""
import json
from pathlib import Path
import socket
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from baseline_report import read_matrix
from host_counters import darwin_stats, difference, linux_stats
from host_study import diagnostics, merge
from udp_bridge import with_counters


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def rejects(call):
    try:
        call()
    except ValueError:
        return
    raise AssertionError("invalid input accepted")


def counters(folder):
    stats = darwin_stats("lo0", """udp:
        100 datagrams received
        3 dropped due to full socket buffers
        2 dropped due to no socket
        120 datagrams output""", "lo0 16384 <Link#1> 102 0 1000 122 1 2000 0")
    check(stats["udp_buffer_drops"] == 3 and stats["tx_bytes"] == 2000, "Darwin counters")
    for key in ("rx_packets", "rx_bytes", "rx_errors", "rx_dropped",
                "tx_packets", "tx_bytes", "tx_errors", "tx_dropped"):
        (folder / key).write_text("17\n")
    snmp = "Udp: InDatagrams NoPorts OutDatagrams RcvbufErrors SndbufErrors\nUdp: 70 2 90 8 1\n"
    stats = linux_stats(snmp, folder)
    check(stats["udp_buffer_drops"] == 8 and stats["tx_bytes"] == 17, "Linux counters")
    old = with_counters(snmp + "server data\n" + snmp.replace("90 8", "90 11"))
    check("udp_buffer_drops=3" in old and "elapsed_us" not in old, "legacy bridge counters")
    log = with_counters("Link: 10.10 110 200 0 0\n" + snmp + "server data\n" +
                        "Link: 11.20 210 450 0 1\n" + snmp.replace("90 8", "90 11"))
    check(log.startswith("server data\nnamespace ") and "udp_buffer_drops=3" in log and
          "elapsed_us=1100000" in log and "tx_bytes=250" in log and "tx_errors=1" in log,
          "isolated bridge counters")
    rejects(lambda: difference(dict(elapsed_us=10, rx_bytes=50), dict(elapsed_us=20, rx_bytes=40)))
    trial = dict(server={"source_ips": "1"},
                 samples=dict(receive_window_us=[500, 0, 80], missing_inputs=[1, 3, 5]),
                 groups=[dict(client=dict(clock_uncertainty_us=10, clock_shift_us=-20,
                                          closing_uncertainty_us=3),
                              samples=dict(send_us=[200, 350, 100]))])
    d = diagnostics(trial)
    check(d["min_send_margin_us"] == 32960 and d["missing_after_closed"] == 3 and
          d["closed_windows"] == 1, "incorrect headroom calculation")


def local(build, folder):
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
        sock.bind(("127.0.0.1", 0))
        port = sock.getsockname()[1]
    archive = folder / "study.jsonl"
    proc = subprocess.run([sys.executable, "-B", tools / "host_study.py", "local",
                           "--build", build, "--players", "7", "--workers", "2", "--ticks", "13",
                           "--warmup", "1", "--repeats", "1", "--port", str(port),
                           "--out", archive], timeout=15)
    fixed = folder / "fixed.jsonl"
    # One fixed server configuration, as used by the AWS runner. macOS has no send batches.
    flags = ["--receive-bytes", "65536", "--drain-limit", "64", "--snapshot-format", "grid16",
             "--worker-hosts", "2"]
    subprocess.run([sys.executable, "-B", tools / "host_study.py", "local", "--build", build,
                    "--players", "7", "--workers", "2", "--ticks", "13", "--warmup", "1",
                    "--repeats", "1", "--port", str(port), "--out", fixed, *flags], timeout=15)
    # Loopback workers share one address, which the separate-host check must reject.
    run, = read_matrix(fixed)[1]
    check(run["server"]["snapshot_format"] == "grid16" and run["server"]["drain_limit"] == "64" and
          run["server"]["requested_rcvbuf_bytes"] == "65536" and
          run["error"] == "unexpected bridge setup", "server options not applied")
    head, runs = read_matrix(archive)
    run, = runs
    check(run["valid"] and (proc.returncode == 0) == run["passed"], "wrong score")
    check(run["counters"][0]["tx_bytes"] > 0 and run["counters"][1:] == [None, None],
          "shared counters duplicated or missing")
    check(run["diagnostics"]["source_ips"] == 1, "loopback reported multiple source IPs")
    check(run["server"]["acked"] == "98/98" and int(run["server"]["rcvbuf_bytes"]) > 0 and
          int(run["server"]["sndbuf_bytes"]) > 0 and
          run["server"]["requested_rcvbuf_bytes"] == "0",
          "incomplete server report")
    check(len(run["samples"]["receive_window_us"]) == 14, "wrong receive window count")
    for group in run["groups"]:
        c = group["client"]
        check(int(c["closing_uncertainty_us"]) > 0 and "clock_shift_us" in c, "clock sample")
    hosts = head.pop("hosts")
    folders = [folder / str(i) for i in range(3)]
    for root, host in zip(folders, hosts):
        root.mkdir()
        (root / "plan.json").write_text(json.dumps(dict(plan=head, host=host)))
    rejects(lambda: merge(folders[:-1], folder / "incomplete.jsonl"))
    rejects(lambda: merge([folders[0], folders[1], folders[1]], folder / "duplicate.jsonl"))
    missing = folder / "missing.jsonl"
    check(not merge(folders[::-1], missing) and not read_matrix(missing)[1][0]["passed"],
          "missing process output accepted")
    head["seed"] += 1
    (folders[0] / "plan.json").write_text(json.dumps(dict(plan=head, host=hosts[0])))
    rejects(lambda: merge(folders, folder / "mixed.jsonl"))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        counters(Path(tmp))
        local(Path(sys.argv[1]), Path(tmp))
