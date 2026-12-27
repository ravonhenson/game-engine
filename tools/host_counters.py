"""Host-wide UDP and interface counters for a dedicated Siege test machine."""
import os
from pathlib import Path
import platform
import re
import subprocess
import time


def command(*args):
    return subprocess.check_output(args, text=True, timeout=5, env={**os.environ, "LC_ALL": "C"})


def hardware():
    info = dict(platform=platform.platform(), cpus=os.cpu_count(),
                memory_bytes=os.sysconf("SC_PHYS_PAGES") * os.sysconf("SC_PAGE_SIZE"))
    if platform.system() == "Darwin":
        info["cpu"] = command("sysctl", "-n", "machdep.cpu.brand_string").strip()
    else:
        names = [s.split(":", 1)[1].strip() for s in Path("/proc/cpuinfo").read_text().splitlines()
                 if s.startswith("model name") and ":" in s]
        info["cpu"] = names[0] if names else platform.machine()
    return info


def darwin_stats(iface, udp, link):
    counters = {}
    for key, name in (("udp_in", "datagrams received"), ("udp_out", "datagrams output"),
                      ("udp_buffer_drops", "dropped due to full socket buffers"),
                      ("udp_no_port", "dropped due to no socket")):
        match = re.search(r"^\s*(\d+) " + name + r"\s*$", udp, re.MULTILINE)
        if not match:
            raise ValueError(f"missing UDP counter {key}")
        counters[key] = int(match[1])
    for line in link.splitlines():
        row = line.split()
        if len(row) >= 10 and row[0] == iface and row[2].startswith("<Link#"):
            keys = ("rx_packets", "rx_errors", "rx_bytes", "tx_packets", "tx_errors", "tx_bytes")
            counters.update(zip(keys, map(int, row[-7:-1])))
            return counters
    raise ValueError(f"missing link counters for {iface}")


def linux_udp(snmp):
    header, values = [s.split()[1:] for s in snmp.splitlines() if s.startswith("Udp:")]
    udp = dict(zip(header, map(int, values)))
    return dict(udp_in=udp["InDatagrams"], udp_out=udp["OutDatagrams"],
                udp_buffer_drops=udp["RcvbufErrors"], udp_no_port=udp["NoPorts"],
                udp_send_errors=udp["SndbufErrors"])


def linux_stats(snmp, link):
    counters = linux_udp(snmp)
    for key in ("rx_packets", "rx_bytes", "rx_errors", "rx_dropped",
                "tx_packets", "tx_bytes", "tx_errors", "tx_dropped"):
        counters[key] = int((link / key).read_text())
    return counters


def snapshot(iface):
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", iface):
        raise ValueError("expected one interface name")
    if platform.system() == "Darwin":
        stats = darwin_stats(iface, command("netstat", "-s", "-p", "udp"),
                             command("netstat", "-ibn", "-I", iface))
    else:
        stats = linux_stats(Path("/proc/net/snmp").read_text(),
                            Path("/sys/class/net") / iface / "statistics")
    stats["elapsed_us"] = time.monotonic_ns() // 1000
    return stats


def difference(before, after):
    delta = {key: after[key] - value for key, value in before.items()}
    if min(delta.values()) < 0 or not delta["elapsed_us"]:
        raise ValueError("host counters reset during trial")
    return delta
