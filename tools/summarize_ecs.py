"""Summarize ecs_bench trial percentiles in microseconds."""
import argparse
import csv
from collections import defaultdict
from statistics import median


def summarize(stream):
    groups = defaultdict(dict)
    for row in csv.DictReader(stream):
        key = tuple(row[k] for k in ("players", "initial_effects", "toggles", "input", "layout"))
        trial = int(row["trial"])
        if trial in groups[key]:
            raise ValueError(f"Duplicate trial {trial} for {key}")
        groups[key][trial] = row
    if not groups:
        raise ValueError("No trials")

    print("players effects toggles input   layout       p50     p95     p99     p50 range (µs)")
    for key, trials in groups.items():
        players, effects, toggles, order, layout = key
        if set(trials) != set(range(1, 9)):
            raise ValueError(f"Incomplete trials for {key}")
        values = [[int(row[field]) / 1000 for row in trials.values()]
                  for field in ("p50_ns", "p95_ns", "p99_ns")]
        p50, p95, p99 = map(median, values)
        print(f"{players:>7} {effects:>7} {toggles:>7} {order:7} {layout:9} "
              f"{p50:7.2f} {p95:7.2f} {p99:7.2f}   {min(values[0]):6.2f}–{max(values[0]):6.2f}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("csv", type=argparse.FileType("r"))
    summarize(parser.parse_args().csv)
