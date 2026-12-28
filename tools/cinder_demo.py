"""Play the scripted breach with archived EC2 results, or export a silent H.264 movie."""
import argparse
import gzip
import json
from collections import defaultdict
from pathlib import Path
import subprocess
import tempfile

from verify_match import percentile

ROOT = Path(__file__).resolve().parents[1]
EVIDENCE = ROOT / "research/results/ec2-fanout"


def study(folder=EVIDENCE):
    rows = defaultdict(list)
    for name in ("middle", "scaling"):
        with gzip.open(folder / f"{name}-series-6.jsonl.gz") as f:
            config = json.loads(next(f))
            if (config["hz"], config["ticks"], config["warmup"], config["budget_us"]) != (60, 600, 60, 25000):
                raise ValueError("unexpected EC2 trial conditions")
            for line in f:
                run = json.loads(line)
                samples = run["samples"]["dispatch_us"][config["warmup"]:]
                p99 = percentile(samples, 99)
                if (len(samples) != config["ticks"] or p99 != run["timings_us"]["dispatch"]["p99"]
                        or run["mode"] != "integrated" or run["snapshot_format"] != "delta8"
                        or run["workers"] != 6 or run["fanout_threads"] != 2):
                    raise ValueError("unexpected dispatch results")
                received, total = map(int, run["server"]["acked"].split("/"))
                rows[run["n"]].append((p99, run["passed"], total - received))
    if sorted(rows) != [1440, 1536, 1632, 1728, 1920] or any(len(r) != 3 for r in rows.values()):
        raise ValueError("incomplete EC2 series")
    lines = []
    for n, trials in sorted(rows.items()):
        p99s, passes, missing = zip(*trials)
        lines.append(f"{n} {max(p99s)} {sum(passes)} {sum(missing)}")
    return "\n".join(lines) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--single-shadow", action="store_true", help="compare the original shadow map")
    action = parser.add_mutually_exclusive_group()
    action.add_argument("--table", action="store_true", help="print clients, worst p99 us, strict passes, missing ACKs")
    action.add_argument("--movie", type=Path, help="write a new .mp4 instead of playing interactively")
    action.add_argument("--capture", type=Path, help="capture the chart at 24 seconds")
    args = parser.parse_args()
    table = study()
    if args.table:
        print(table, end="")
        return
    with tempfile.TemporaryDirectory(dir=args.build) as temp:
        folder = Path(temp)
        data = folder / "trials.txt"
        data.write_text(table)
        command = [args.build / "battlefield", "--play", "--demo", "--study", data]
        if args.single_shadow:
            command.append("--single-shadow")
        if args.capture:
            command.extend(["--capture", args.capture, "--tick", "1440"])
        if args.movie:
            if args.movie.suffix != ".mp4" or args.movie.exists() or not args.movie.parent.is_dir():
                parser.error("--movie needs a new .mp4 file in an existing directory")
            encoder = folder / "encode"
            subprocess.run(["swiftc", "-O", "-module-cache-path", args.build / "SwiftModuleCache",
                            ROOT / "tools/cinder_movie.swift", "-o", encoder], check=True)
            command.extend(["--frames", folder / "frames"])
        subprocess.run(command, check=True)
        if args.movie:
            subprocess.run([encoder, folder / "frames", args.movie], check=True)


if __name__ == "__main__":
    main()
