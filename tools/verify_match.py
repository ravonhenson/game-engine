"""Check a strict server log and the client group logs from the same match."""
import argparse
from pathlib import Path

from network_study import fields, rows

BUDGET_US = 25_000
DROP_EVERY = 13


def percentile(samples, percent):
    return sorted(samples)[(len(samples) * percent - 1) // 100]


def measure(timeline, warmup, ticks):
    if len(timeline) != warmup + ticks:
        raise ValueError("incomplete dispatch trace")
    start = timeline[0]["cutoff_us"]
    delays = []
    for i, row in enumerate(timeline):
        cutoff = row["cutoff_us"]
        if (row["tick"] != i + 1 or cutoff != start + i * 1_000_000 // 60 or
                not cutoff <= row["sealed_us"] <= row["published_us"] <= row["dispatched_us"]):
            raise ValueError("invalid dispatch trace")
        delays.append(row["dispatched_us"] - cutoff)
    window = delays[warmup:]
    return dict(p50_us=percentile(window, 50), p95_us=percentile(window, 95),
                p99_us=percentile(window, 99), late=sum(d >= BUDGET_US for d in window),
                dispatch_us=delays)


def send_failure(log, trace):
    """Keep completed rows for diagnosis, even if the error came during the final drain."""
    for line in log.splitlines():
        if line.startswith("server_failure "):
            info = fields(line)
            message = (f"UDP send failure during {info['phase']} at dispatch tick "
                       f"{info['dispatch_tick']} (errno {info['errno']})")
            return dict(server_failure=info, partial_trace=list(rows(trace)) if trace.is_file() else [],
                        error=message, passed=False, valid=False)
    return None


def verify_server_samples(server, samples, n, mode):
    dispatch = samples["dispatch_us"]
    # Historical baseline captures predate the explicit replay marker.
    if server.get("replay_checked", "1") != "1":
        raise ValueError("server did not compare sealed commands to the recording")
    if (int(server["players"]) != n or int(server["ticks"]) != len(dispatch) or
            server["mode"] != mode or int(server["injected_drops"]) != len(dispatch) // DROP_EVERY):
        raise ValueError("wrong server workload")
    if (any(v not in (0, 1) for v in samples["different_batch"]) or
            any(not 0 <= v <= n for v in samples["missing_inputs"]) or
            percentile(dispatch, 99) != int(server["dispatch_p99_us"]) or
            sum(samples["missing_inputs"]) != int(server["missing_inputs"]) or
            sum(samples["different_batch"]) != int(server["different_batches"])):
        raise ValueError("server samples disagree with report")


def report(path, kind):
    matches = [fields(line) for line in path.read_text().splitlines() if line.startswith(kind + " ")]
    if len(matches) != 1:
        raise ValueError(f"{path} must contain exactly one {kind} summary")
    return matches[0]


def verify(server_log, groups):
    server = report(server_log, "server")
    return verify_summaries(server, [(path, report(path, "client"), report(path, "exact"))
                                     for path in groups])


def verify_summaries(server, groups):
    n, ticks = int(server["players"]), int(server["ticks"])
    receipts = n * ticks
    if n < 1 or ticks < 1 or server["policy"] != "strict":
        raise ValueError("expected a nonempty strict session")
    if int(server["missing_inputs"]) or server["acked"] != f"{receipts}/{receipts}":
        raise ValueError("server missed inputs or acknowledgements")
    # The original standalone group logs predate replay comparison. Both
    # capacity runners separately require the field in verify_server_samples.
    if int(server.get("different_batches", 0)):
        raise ValueError("server received commands differing from the recording")

    ranges = []
    for path, client, exact in groups:
        if client.get("snapshot_format", "full32") != server.get("snapshot_format", "full32"):
            raise ValueError(f"{path} used a different snapshot format")
        if client.get("workload", "replay") != "replay":
            raise ValueError(f"{path} used interactive inputs")
        if (int(client["roster"]) != n or any(client[key] != server[key]
                for key in ("session", "ticks", "policy", "checksum"))):
            raise ValueError(f"{path} belongs to a different session, workload or state")
        first, count = int(client["first"]), int(client["clients"])
        if first < 1 or count < 1 or first + count > n + 1:
            raise ValueError(f"{path} has a group outside the roster")
        expected = count * ticks * (n - 1)
        if (int(client["mismatches"]) or int(exact["missing"]) or
                client["remote_updates"] != f"{expected}/{expected}"):
            raise ValueError(f"{path} has incomplete or divergent updates")
        ranges.append((first, count, client))

    next_id = 1
    for first, count, _ in sorted(ranges, key=lambda group: group[0]):
        if first != next_id:
            raise ValueError(f"gap or overlap at player {next_id}")
        next_id += count
    if next_id != n + 1:
        raise ValueError(f"missing players starting at {next_id}")

    # Only dispatch has one authoritative clock and a complete population.
    # Combining group p99s would give an incorrect whole-match percentile.
    dispatch = int(server["dispatch_p99_us"])
    return dict(players=n, groups=len(ranges), ticks=ticks, remote_updates=receipts * (n - 1),
                dispatch_p99_us=dispatch, max_clock_uncertainty_us=max(
                    int(client["clock_uncertainty_us"]) for _, _, client in ranges),
                budget_met=int(dispatch < BUDGET_US))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("server", type=Path)
    parser.add_argument("clients", type=Path, nargs="+")
    args = parser.parse_args()
    try:
        result = verify(args.server, args.clients)
    except (OSError, ValueError, KeyError) as exc:
        parser.error(str(exc))
    print("match", *(f"{key}={value}" for key, value in result.items()))
    return 0 if result["budget_met"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
