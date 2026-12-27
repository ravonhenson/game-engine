"""Check a strict server log and the client group logs from the same match."""
import argparse
from pathlib import Path

from dispatch_sweep import BUDGET_US
from network_study import fields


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
    if int(server.get("different_batches", 0)):
        raise ValueError("server received commands differing from the recording")

    ranges = []
    for path, client, exact in groups:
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
