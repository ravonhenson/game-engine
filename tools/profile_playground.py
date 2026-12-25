"""Collect balanced baseline/profile runs. No third-party Python packages required."""
import argparse
import datetime
import hashlib
import json
import math
import platform
import statistics
import subprocess
import sys
from pathlib import Path


def summary(values):
    ordered = sorted(values)
    if not ordered or not all(math.isfinite(v) and v >= 0 for v in ordered):
        raise ValueError("Invalid timing samples")
    result = {"count": len(values), "mean": round(statistics.fmean(values), 6)}
    for p in (50, 95, 99):
        result[f"p{p}"] = ordered[math.ceil(len(values) * p / 100) - 1]
    return result


def collect(executable, mode, raw):
    result = subprocess.run([executable, "--" + mode], text=True, capture_output=True, timeout=60)
    if result.returncode or "[vulkan error]" in result.stderr:
        raise RuntimeError(f"{mode} failed ({result.returncode}) {result.stderr}")
    lines = result.stdout.splitlines()
    gpu = next(line[5:] for line in lines if line.startswith("GPU: "))
    events = [json.loads(line) for line in lines if line.startswith("{")]
    metadata, *frames = events
    if (metadata["event"] != "run" or metadata["profile"] != (mode == "profile")
            or len(frames) != metadata["frames"] or any(f["event"] != "frame" for f in frames)):
        raise ValueError("Incomplete benchmark run")
    metrics = ["frame_ms"]
    if mode == "profile":
        metrics += ["fence_ms", "acquire_ms", "record_ms", "submit_ms", "present_ms"]
        if metadata["timestamp_bits"]:
            metrics.append("gpu_ms")
    samples = {k: [row[k] for row in frames] for k in metrics}
    raw.write_text(result.stdout[result.stdout.index('{"event"'):])
    return dict(metadata, gpu=gpu, diagnostics=result.stderr.splitlines()), samples


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    executable = (args.build / "playground").resolve()
    out = args.output or args.build / "profile.json"
    runs = []
    totals = {"baseline": {}, "profile": {}}
    config = None
    # Reverse the order of the second pair to reduce startup and thermal bias.
    for index, mode in enumerate(("baseline", "profile", "profile", "baseline")):
        info, samples = collect(executable, mode, args.build / f"{index}-{mode}.jsonl")
        identity = {k: info[k] for k in ("build", "compiler", "gpu", "width", "height",
                                        "draws", "warmup", "frames", "timestamp_bits", "period_ns")}
        if config and identity != config:
            raise ValueError("Workload or hardware changed between runs")
        config = identity
        for key, values in samples.items():
            totals[mode].setdefault(key, []).extend(values)
        runs.append({"mode": mode, "metrics": {k: summary(v) for k, v in samples.items()},
                     **{k: v for k, v in info.items() if k not in identity and k not in ("profile", "event")}})
        print(mode, runs[-1]["metrics"]["frame_ms"], flush=True)
    pooled = {mode: {k: summary(v) for k, v in metrics.items()} for mode, metrics in totals.items()}
    base = pooled["baseline"]["frame_ms"]["mean"]
    delta = pooled["profile"]["frame_ms"]["mean"] - base
    report = {
        "recorded_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "system": platform.platform(),
        "executable_sha256": hashlib.sha256(executable.read_bytes()).hexdigest(),
        "workload": {"scene": "Orrery", "present": "FIFO", "validation": True,
                     "animation_step_s": 1/60, **config},
        "runs": runs, "pooled": pooled,
        "observed_mean_frame_delta_ms": round(delta, 6),
        "observed_mean_frame_delta_pct": round(100*delta/base, 4),
    }
    out.parent.mkdir(parents=True, exist_ok=True)
    out.write_text(json.dumps(report, indent=2, allow_nan=False) + "\n")
    print(out, "observed mean frame delta (ms)", report["observed_mean_frame_delta_ms"])


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, ValueError, subprocess.TimeoutExpired, OSError) as error:
        sys.exit(str(error))
