"""Capture a fixed-exposure castle shading comparison and summarize frame costs."""
import argparse
import datetime
import hashlib
import json
import platform
import struct
import subprocess
from pathlib import Path

from profile_playground import summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--output", type=Path)
    parser.add_argument("--scene", choices=("gatehouse", "windward"), default="gatehouse")
    args = parser.parse_args()
    expected = ({"toon", "pbr", "no-ink", "no-fog"} if args.scene == "windward" else
                {"full", "matte", "no-shadows", "no-environment", "flat-stone"})
    out = args.output or args.build / f"{args.scene}-captures"
    exe = (args.build / args.scene).resolve()
    run = subprocess.run([exe, "--capture", out], text=True, capture_output=True, timeout=120)
    (args.build / f"{args.scene}.log").write_text(run.stdout)
    if run.returncode or "[vulkan error]" in run.stderr:
        raise SystemExit(f"Capture failed ({run.returncode}) {run.stderr}")
    header, *groups = run.stdout.split("Variant: ")
    report = {
        "recorded_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(),
        "system": platform.platform(), "gpu": header.removeprefix("GPU: ").strip(),
        "executable_sha256": hashlib.sha256(exe.read_bytes()).hexdigest(),
        "validation": True, "diagnostics": run.stderr.splitlines(), "exposure": 1,
        "scene": args.scene, "variants": {},
    }
    captures = set()
    workload = None
    for group in groups:
        name, *events = group.splitlines()
        config, *frames = [json.loads(line) for line in events]
        if len(frames) != config["frames"] or config["loop_allocations"]:
            raise SystemExit(f"Invalid benchmark run for {name}")
        identity = tuple(config[k] for k in ("width", "height", "draws", "warmup", "frames"))
        if workload and identity != workload:
            raise SystemExit("Workload changed between variants")
        workload = identity
        png = (out / f"{name}.png").read_bytes()
        if struct.unpack(">II", png[16:24]) != (config["width"], config["height"]):
            raise SystemExit(f"Unexpected image dimensions for {name}")
        digest = hashlib.sha256(png).hexdigest()
        captures.add(digest)
        timing = {k: summary([frame[k] for frame in frames])
                  for k in ("frame_ms", "gpu_ms", "record_ms") if frames[0][k] is not None}
        report["variants"][name] = dict(config, metrics=timing, png_sha256=digest)
        print(name, timing["frame_ms"]["p99"], timing.get("gpu_ms", {}).get("p99"))
    if len(captures) != len(expected) or set(report["variants"]) != expected:
        raise SystemExit(f"Expected distinct captures for {sorted(expected)}")
    (out / "report.json").write_text(json.dumps(report, indent=2, allow_nan=False) + "\n")


if __name__ == "__main__":
    main()
