"""Summarize a completed baseline matrix and build a self-contained tick viewer."""
import argparse
from collections import defaultdict
import json
from pathlib import Path

from baseline import BUDGET_US, DROP_EVERY, HZ, LEAD, profiles, score, verify_bridge_buffers


def read_matrix(path):
    head, *runs = map(json.loads, path.read_text().splitlines())
    if (head["budget_us"], head["hz"], head["lead_ticks"], head["drop_every"]) != (
            BUDGET_US, HZ, LEAD, DROP_EVERY):
        raise ValueError("archive settings disagree with scorer")
    remaining = {(n, r, m, w, fmt, batch, drain, request)
                 for n in head["players"] for r in range(1, head["repeats"] + 1)
                 for m, w, fmt in profiles(head) for batch in head.get("send_batches", [None])
                 for drain in head.get("drain_limits", [None])
                 for request in head.get("receive_requests", [None])}
    buffers = set()
    observed = {}
    length = head["ticks"] + head["warmup"]
    for run in runs:
        key = (run["n"], run["run"], run["mode"], run["workers"], run.get("snapshot_format"),
               run.get("send_batch"), run.get("drain_limit"), run.get("receive_request"))
        if key not in remaining:
            raise ValueError(f"duplicate or unknown trial {key}")
        for setting in ("fanout_threads", "early_repairs", "repair_limit"):
            if head.get(setting) != run.get(setting):
                raise ValueError(f"inconsistent {setting} for {key}")
        remaining.remove(key)
        # Keep timeouts and socket errors visible, even without a complete trace.
        if "timings_us" not in run:
            if run["passed"] or run["valid"] or not run.get("error"):
                raise ValueError(f"unscored trial {key}")
            continue
        samples = run["samples"]
        if (run["expected"] != head["recordings"][str(run["n"])]["checksum"] or
                int(run["server"]["ticks"]) != length):
            raise ValueError(f"inconsistent samples for {key}")
        checked = run.copy()
        score(checked, head["warmup"])
        if "send_batches" in head:
            request = run["receive_request"] if "receive_requests" in head else head["request"]
            verify_bridge_buffers(run, request, observed)
        if "snapshot_formats" in head:
            buffers.add((run["server"]["sndbuf_bytes"], run["server"]["rcvbuf_bytes"]))
            if len(buffers) > 1:
                raise ValueError("server socket buffers changed during comparison")
        if run["workers"]:
            parts = ("seal_us", "update_us", "encode_us", "fanout_us")
            if any(sum(samples[k][i] for k in parts) != delay
                   for i, delay in enumerate(samples["dispatch_us"])):
                raise ValueError(f"stages disagree with dispatch for {key}")
        if any(checked.get(k) != run.get(k) for k in ("valid", "passed", "timings_us", "budget_met")):
            raise ValueError(f"scores disagree with samples for {key}")
    if remaining:
        raise ValueError(f"missing {len(remaining)} trials")
    return head, runs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("--html", type=Path, help="write a new offline HTML report")
    args = parser.parse_args()
    try:
        head, runs = read_matrix(args.archive)
        if args.html:
            template = Path(__file__).with_name("baseline_view.html").read_text()
            data = json.dumps(dict(head=head, runs=runs), separators=(",", ":")).replace("<", "\\u003c")
            args.html.parent.mkdir(parents=True, exist_ok=True)
            with args.html.open("x") as out:
                out.write(template.replace("/*RESULTS*/", data))
    except (KeyError, ValueError, OSError) as exc:
        parser.error(str(exc))

    if "receive_requests" in head:
        print(f"Fixed settings · {head['snapshot_format']} · send size {head['send_batches'][0]} · "
              f"read limit {head['drain_limits'][0]} · senders {head.get('fanout_threads', 1)} · "
              f"early repair cap {head.get('early_repairs', 0)}")
        for request in head["receive_requests"]:
            effective = next((r["server"]["rcvbuf_bytes"] for r in runs
                              if r["receive_request"] == request and "timings_us" in r), None)
            print(f"Requested {request} B · effective {effective} B" if effective else
                  f"Requested {request} B · no completed measurement")
    grouped = defaultdict(list)
    for run in runs:
        mode = run.get("snapshot_format", run["mode"])
        if "send_batch" in run:
            mode = "sendto" if run["send_batch"] == 1 else f"batch {run['send_batch']}"
        if "drain_limit" in run:
            mode += f" read {run['drain_limit']}"
        if "receive_request" in run:
            mode = f"request {run['receive_request']}"
        grouped[run["n"], mode, run["workers"]].append(run)
    print("Players  Mode                Workers  Pass  Per-trial p99 in ms (simulation update or UDP dispatch)")
    for (n, mode, workers), trials in sorted(grouped.items()):
        key = "dispatch" if workers else "update"
        times = [f"{r['timings_us'][key]['p99'] / 1000:.3f}" if "timings_us" in r
                 else "incomplete" for r in trials]
        count = sum(r["passed"] for r in trials)
        print(f"{n:7}  {mode:18}  {workers:7}  {count}/{len(trials)}  ", ", ".join(times))


if __name__ == "__main__":
    main()
