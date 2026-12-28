"""Reduce EC2 study folders to sanitized per-trial evidence and Markdown tables."""
import argparse
from collections import defaultdict
import gzip
import json
from pathlib import Path
import re
import shutil
import sys

from baseline import distribution
from baseline_report import read_matrix

FRAME_US = 1_000_000 / 60
ALLOWANCES = ("bw_in", "bw_out", "pps", "conntrack", "linklocal")
# IPv4 addresses, EC2 and VPC resource IDs, ARNs, account numbers and SSH keys.
# Twelve digits inside a longer hexadecimal hash or in a byte counter are not an account number.
PRIVATE = re.compile(r"(?<![\d.])(?:\d{1,3}\.){3}\d{1,3}(?![\d.])|\b(?:i|vpc|subnet|sg|eni|ami|igw|pg)-"
                     r"[0-9a-f]{8,17}\b|arn:aws|(?<![0-9a-f])(?<!_bytes=)(?<!_bytes\":)(?<!_bytes\":\")\d{12}(?![0-9a-f])|ssh-ed25519")


def thirds(values):
    """Compare the first and last third of a run. Growth indicates an unstable queue."""
    size = max(1, len(values) // 3)
    return [round(sum(part) / size, 1) for part in (values[:size], values[-size:])]


def role_load(run, role):
    usage = run["server"] if not role else run["groups"][role - 1]["client"]
    load = dict(cpu_percent=round(100 * (int(usage["user_us"]) + int(usage["system_us"])) /
                                  int(usage["wall_us"]), 1),
                peak_rss_kib=int(usage["peak_rss_kib"]), rcvbuf_bytes=int(usage["rcvbuf_bytes"]))
    c = run["counters"][role]
    if c:
        load.update({key: c[key] for key in ("udp_buffer_drops", "udp_send_errors", "rx_dropped",
                                             "tx_dropped", "rx_errors", "tx_errors") if key in c})
        for way in ("rx", "tx"):
            load[f"{way}_mbps"] = round(8 * c[f"{way}_bytes"] / c["elapsed_us"], 1)
            load[f"{way}_kpps"] = round(1000 * c[f"{way}_packets"] / c["elapsed_us"], 1)
    return load


def reduce_trial(head, run):
    out = {key: run[key] for key in ("n", "run", "workers", "passed", "valid", "error",
                                     "exit_codes") if key in run}
    if "timings_us" not in run:
        # Keep the last words of a process that died before writing its trace.
        out["logs"] = [log.strip().splitlines()[-1:] for log in run.get("logs", [])]
        out["server_counters"] = (run.get("counters") or [None])[0]
        if "server_failure" in run:
            failure = run["server_failure"]
            out["send_failure"] = {key: failure[key] for key in (
                "phase", "dispatch_tick", "failed_tick", "last_complete_tick", "player",
                "fragment", "errno", "temporary", "sndbuf_bytes") if key in failure}
            out["partial_missing_inputs"] = sum(r["missing_inputs"] for r in run["partial_trace"])
        return out
    warmup, samples, server = head["warmup"], run["samples"], run["server"]
    dispatch = samples["dispatch_us"][warmup:]
    missing = samples["missing_inputs"]
    peak = max(range(len(dispatch)), key=dispatch.__getitem__)
    clients = [g["client"] for g in run["groups"]]
    queues = [g["samples"] for g in run["groups"]]
    out.update(
        timed_ticks=len(dispatch), dispatch_us=dict(run["timings_us"]["dispatch"], max=dispatch[peak]),
        stage_p99_us={k: v["p99"] for k, v in run["timings_us"].items() if k != "dispatch"},
        stage_mean_us={k[:-3]: round(sum(v[warmup:]) / len(dispatch), 1)
                       for k, v in samples.items() if k.endswith("_us")},
        slowest_tick=warmup + peak + 1, over_frame=sum(v > FRAME_US for v in dispatch),
        dispatch_thirds_us=thirds(dispatch),
        missing_inputs=sum(missing), missed_ticks=sum(map(bool, missing)),
        first_missed_tick=next((i + 1 for i, v in enumerate(missing) if v), None),
        late_inputs=int(server["late_inputs"]), acked=server["acked"],
        remote_updates=[c["remote_updates"] for c in clients],
        injected_drops=int(server["injected_drops"]), repair_packets=int(server["repair_packets"]),
        initial_packets=int(server["initial_packets"]), initial_bytes=int(server["initial_bytes"]),
        snapshot_format=server["snapshot_format"], fanout_threads=int(server.get("fanout_threads", 1)),
        early_limit=int(server.get("early_repairs", 0)),
        early_snapshots=sum(samples.get("early_snapshots", [])),
        early_injected=int(server["early_injected"]) if "early_injected" in server else None,
        repair_snapshots=int(server["repair_snapshots"]) if "repair_snapshots" in server else None,
        delta_repairs=int(server.get("delta_repairs", 0)),
        repair_limit=int(server.get("repair_limit", 0)),
        repair_deferred=int(server.get("repair_deferred", 0)),
        payload_bytes=int(server["payload_bytes"]),
        min_receive_window_us=min(samples["receive_window_us"][1:]),
        max_datagrams_read=max(samples["datagrams_read"]),
        queued_max=[max(q["queued"]) for q in queues],
        queued_thirds=[thirds(q["queued"][warmup:]) for q in queues],
        overdue_max_us=[max(q["overdue_us"]) for q in queues],
        whole_us=[distribution([v if v >= 0 else 10**9 for v in q["whole_us"][warmup:]])
                  for q in queues],
        clock=[dict(uncertainty_us=int(c["clock_uncertainty_us"]), shift_us=int(c["clock_shift_us"]),
                    closing_uncertainty_us=int(c["closing_uncertainty_us"]),
                    drift_ppm=round(1e6 * int(c["clock_shift_us"]) / int(c["wall_us"]), 2))
               for c in clients if "clock_shift_us" in c],
        roles=[role_load(run, i) for i in range(run["workers"] + 1)], **run.get("diagnostics", {}))
    return out


def host_state(path):
    """Parse the runner's before.txt or after.txt."""
    text = path.read_text()
    state = {key: int(match[1]) for key in ALLOWANCES
             if (match := re.search(rf"{key}_allowance_exceeded: (\d+)", text))}
    state.update({name.rsplit(".", 1)[1]: int(value) for name, value in
                  re.findall(r"^(net\.core\.\w+) = (\d+)$", text, re.MULTILINE)})
    cpu = {name: list(map(int, values.split())) for name, values in
           re.findall(r"^(cpu\d+) ([\d ]+)$", text, re.MULTILINE)}
    clock = {name: match[1] for name, pattern in (
        ("frequency", r"Frequency\s*: (.+)"), ("skew", r"Skew\s*: (.+)"),
        ("system_time", r"System time\s*: (.+)")) if (match := re.search(pattern, text))}
    return state, cpu, clock


def host_change(folder):
    try:
        (before, cpu0, _), (after, cpu1, clock) = (host_state(folder / f"{name}.txt")
                                                   for name in ("before", "after"))
    except OSError:
        return None
    cores = {}
    for name in cpu0.keys() & cpu1.keys():
        spent = [b - a for a, b in zip(cpu0[name], cpu1[name])]
        total = sum(spent[:8]) or 1
        cores[name] = dict(busy=round(100 * (1 - (spent[3] + spent[4]) / total), 1),
                           softirq=round(100 * spent[6] / total, 1), steal=round(100 * spent[7] / total, 1))
    return dict(allowance_exceeded={k: after[k] - before[k] for k in ALLOWANCES
                                    if k in before and k in after},
                sysctl={k: v for k, v in before.items() if k not in ALLOWANCES},
                cores=dict(sorted(cores.items())), clock=clock)


def read_study(folder):
    manifest = json.loads((folder / "lab.json").read_text())
    study = dict(study=folder.name, head=manifest["head"], bundle_sha256=manifest["sha256"],
                 workload=manifest["workload"], isolate=manifest["isolate"],
                 # The first three studies predate send tuning and recorded one optional field.
                 server_tuning=manifest.get("server_tuning", {}),
                 server_options=manifest.get("server_options", []),
                 worker_tuning=manifest.get("worker_tuning", {}),
                 region=manifest["lab"]["region"], instance_type=manifest["lab"]["instance_type"],
                 placement={k: manifest["lab"]["placement"][k] for k in ("strategy", "level")}, series=[])
    for path in sorted(folder.glob("series-*")):
        entry = dict(name=path.name)
        study["series"].append(entry)
        if (path / "exits.json").exists():
            entry["role_exits"] = json.loads((path / "exits.json").read_text())
        entry["hosts"] = [host_change(role) for role in sorted(path.glob("role-*"))]
        if not (path / "results.jsonl").exists():
            entry["error"] = "no merged archive, treat as an infrastructure failure"
            continue
        head, runs = read_matrix(path / "results.jsonl")
        entry.update(platforms=head["hosts"], recordings=head["recordings"],
                     trials=[reduce_trial(head, run) for run in runs])
    return study


def tables(studies, file=sys.stdout):
    for study in studies:
        print(f"\n### {study['study']}\n", file=file)
        print("| Players | Workers | Pass | Dispatch p50 / p95 / p99 / max ms by run | Missed inputs | "
              "Server UDP drops | Min send margin ms | Server tx Mbit/s |", file=file)
        print("| ---: | ---: | ---: | --- | --- | --- | --- | --- |", file=file)
        grouped = defaultdict(list)
        for entry in study["series"]:
            for t in entry.get("trials", []):
                grouped[t["n"], t["workers"]].append(t)
        for (n, workers), trials in sorted(grouped.items()):
            def cell(read):
                return ", ".join(str(read(t)) if "dispatch_us" in t else "–" for t in trials)
            timing = cell(lambda t: " / ".join(f"{t['dispatch_us'][k] / 1000:.3f}"
                                               for k in ("p50", "p95", "p99", "max")))
            print(f"| {n} | {workers} | {sum(t['passed'] for t in trials)}/{len(trials)} | {timing} | "
                  f"{cell(lambda t: t['missing_inputs'])} | "
                  f"{cell(lambda t: t['roles'][0].get('udp_buffer_drops', '–'))} | "
                  f"{cell(lambda t: t['min_send_margin_us'] / 1000)} | "
                  f"{cell(lambda t: t['roles'][0].get('tx_mbps', '–'))} |", file=file)


def sanitized(text, label):
    found = PRIVATE.search(text)
    if found:
        raise ValueError(f"{label} contains identifying metadata near offset {found.start()}")
    return text


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("studies", nargs="+", type=Path, help="runner output folders")
    parser.add_argument("--out", type=Path, help="new folder for evidence that may enter Git")
    args = parser.parse_args()
    try:
        studies = [read_study(folder) for folder in args.studies]
        if args.out:
            args.out.mkdir(parents=True)
            text = "".join(json.dumps(study, separators=(",", ":")) + "\n" for study in studies)
            (args.out / "summary.jsonl").write_text(sanitized(text, "summary"))
            for folder in args.studies:
                for path in sorted(folder.glob("series-*/results.jsonl")):
                    sanitized(path.read_text(), path)
                    name = f"{folder.name}-{path.parent.name}.jsonl.gz"
                    with path.open("rb") as raw, (args.out / name).open("xb") as target, \
                         gzip.GzipFile(filename="", mode="wb", fileobj=target, mtime=0) as packed:
                        shutil.copyfileobj(raw, packed)
    except (OSError, KeyError, ValueError) as exc:
        parser.error(str(exc))
    tables(studies)


if __name__ == "__main__":
    main()
