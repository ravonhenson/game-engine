"""Record once per population, then compare matched 60 Hz Siege replays on Metal."""
import argparse
import datetime
import gzip
import hashlib
import json
import math
import platform
import subprocess
from pathlib import Path

from profile_playground import summary

COUNTS = (256, 512, 1024, 2048, 4096, 8192)
MODES = ("individual", "instanced", "indirect", "gpu", "occlusion")


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run(command):
    result = subprocess.run(command, text=True, capture_output=True, timeout=120)
    if result.returncode or "[vulkan error]" in result.stderr:
        raise RuntimeError(f"{command} failed\n{result.stderr}")
    return result.stdout


def profile(executable, replay, camera, mode, scene="classic"):
    cmd = [str(executable), "--replay", str(replay), "--camera", camera, "--mode", mode,
           "--scene", scene, "--benchmark", "--fps", "120", "--time", "2",
           "--warmup", "24", "--frames", "180"]
    lines = run(cmd).splitlines()
    gpu = next(line[5:] for line in lines if line.startswith("GPU: "))
    info, *frames = [json.loads(line) for line in lines if line.startswith("{")]
    if (info["event"] != "run" or info["build"] != "Release" or info["loop_allocations"] or
            len(frames) != info["frames"] or info["camera"] != camera or info["mode"] != mode or
            info["scene"] != scene):
        raise ValueError(f"Unexpected benchmark configuration {info}")
    for row in frames:
        if row.pop("event") != "frame" or not 0 <= row["detailed"] <= row["visible"] <= info["players"]:
            raise ValueError(f"Invalid frame {row}")
        row["cpu_ms"] = row["sample_ms"] + row["prepare_ms"] + row["record_ms"]
    return dict(info, gpu=gpu, command=cmd), frames


def check_counts(samples):
    # Compare every sampled instant, including both passes in reverse order.
    for (n, camera, mode), frames in samples.items():
        reference = samples[n, camera, "instanced"]
        if not reference or len(frames) != len(reference):
            raise ValueError(f"Missing samples at {n}, {camera}, {mode}")
        for i, row in enumerate(frames):
            ref = reference[i]
            if camera == "overview" and row["visible"] != n:
                raise ValueError(f"Overview cropped at {n}, frame {i}")
            for key in ("visible", "detailed"):
                # Float contraction can move a sphere on the boundary by one unit.
                tolerance = 1 if mode in ("gpu", "occlusion") else 0
                expected = row.get(f"reference_{key}")
                if expected is None or abs(row[key] - expected) > tolerance:
                    raise ValueError(f"CPU reference mismatch at {n}, {camera}, {mode}, {key}, frame {i}")
                delta = row[key] - ref[key]
                if delta > tolerance or (mode != "occlusion" and abs(delta) > tolerance):
                    raise ValueError(f"Disagreement at {n}, {camera}, {mode}, {key}, frame {i}")


def statistics(frames):
    return {key: summary([f[key] for f in frames]) for key in frames[0]}


def chart(report, path):
    data = {row["players"]: row["metrics"] for row in report["pooled"]
            if row["camera"] == "overview" and row["mode"] == "instanced"}
    series = [("wall_ms", "Frame", "#26394d"), ("gpu_ms", "GPU", "#00786f"),
              ("cpu_ms", "CPU preparation", "#b44727")]
    step = math.ceil(max(data[n][k]["p99"] for k, _, _ in series for n in COUNTS) / 5)
    config = report["config"]
    svg = ['<svg xmlns="http://www.w3.org/2000/svg" width="960" height="428" viewBox="0 0 960 428">',
           '<title>Breach crowd scaling at the 99th percentile</title>',
           '<rect width="960" height="428" fill="#fafbfc"/>',
           '<g font-family="Helvetica,Arial,sans-serif" font-size="15" fill="#26394d">',
           '<text x="36" y="40" font-weight="bold" font-size="24">Breach  /  Frame time at p99</text>',
           f'<text x="36" y="66">{config.get("scene", "classic").title()}   ·   Direct instancing   ·   Overhead view   ·   {config["width"]} × {config["height"]} px   ·   '
           f'{data[COUNTS[0]]["wall_ms"]["count"]} frames per point</text>']
    for i in range(6):
        y = 348-48*i
        svg.append(f'<path stroke="#d6dfe6" d="M80 {y}H710"/>')
        svg.append(f'<text x="64" y="{y+5}" text-anchor="end">{i*step} ms</text>')
    xs = [80 + 126*i for i in range(len(COUNTS))]
    for x, n in zip(xs, COUNTS):
        svg.append(f'<text x="{x}" y="374" text-anchor="middle">{n:,}</text>')
    for key, label, color in series:
        values = [data[n][key]["p99"] for n in COUNTS]
        points = [(x, 348-48*v/step) for x, v in zip(xs, values)]
        line = " ".join(f"{x},{y:.2f}" for x, y in points)
        svg.append(f'<polyline fill="none" stroke="{color}" stroke-width="3" points="{line}"/>')
        for x, y in points:
            svg.append(f'<circle cx="{x}" cy="{y:.2f}" r="5" stroke="white" stroke-width="1.5" fill="{color}"/>')
        svg.append(f'<text x="732" y="{points[-1][1]+5:.2f}" fill="{color}" font-weight="bold">'
                   f'{label}  {values[-1]:.2f} ms</text>')
    svg.append('<text x="395" y="405" text-anchor="middle">Animated soldiers in view (log₂ scale)</text></g></svg>')
    path.write_text("\n".join(svg)+"\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build/release"))
    parser.add_argument("--output", type=Path)
    parser.add_argument("--scene", choices=("classic", "dusk"), default="classic")
    args = parser.parse_args()
    out = args.output or args.build / ("battlefield-m5" if args.scene == "classic" else "battlefield-dusk")
    out.mkdir(parents=True, exist_ok=True)
    raw = args.build / "replays"
    raw.mkdir(exist_ok=True)
    exe = args.build / "battlefield"
    report = dict(utc=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                  platform=platform.platform(), executable_sha256=digest(exe),
                  recorder_sha256=digest(args.build / "breach"), replays=[], runs=[])
    traces = {}
    for n in COUNTS:
        traces[n] = raw / f"{n}.trace"
        cmd = [str(args.build / "breach"), "--players", str(n), "--ticks", "240",
               "--seed", "2026", "--record", str(traces[n])]
        result = run(cmd).strip()
        report["replays"].append(dict(command=cmd, sha256=digest(traces[n]), result=result))
    cases = [(n, "overview", "instanced") for n in COUNTS[:-1]]
    cases += [(COUNTS[-1], camera, mode) for camera in ("overview", "gate") for mode in MODES]
    samples, checksums = {}, {}
    with gzip.open(out / "frames.jsonl.gz", "wt") as archive:
        for index, key in enumerate(cases + cases[::-1]):
            n, camera, mode = key
            info, frames = profile(exe, traces[n], camera, mode, args.scene)
            config = {k: info[k] for k in ("scene", "build", "compiler", "gpu", "width", "height", "seed",
                      "ticks", "start", "fps", "warmup", "frames", "timestamp_bits", "period_ns")}
            if (config != report.setdefault("config", config) or info["players"] != n or
                    info["checksum"] != checksums.setdefault(n, info["checksum"])):
                raise ValueError("Hardware, recording or sampling settings changed")
            samples.setdefault(key, []).extend(frames)
            metrics = statistics(frames)
            report["runs"].append(dict(id=index, command=info["command"], players=n, camera=camera,
                mode=mode, wall_ms=metrics["wall_ms"], cpu_ms=metrics["cpu_ms"], gpu_ms=metrics["gpu_ms"]))
            archive.write(json.dumps(dict(id=index, config=info, frames=frames), separators=(",", ":"))+"\n")
            print(index, n, camera, mode, "p99 wall", metrics["wall_ms"]["p99"],
                  "gpu", metrics["gpu_ms"]["p99"], flush=True)
            if index < len(cases):
                report.setdefault("pooled", []).append({k: info[k] for k in
                    ("players", "camera", "mode", "checksum", "snapshot_bytes", "device_bytes",
                     "instance_bytes", "loop_allocations")})
    check_counts(samples)
    for entry in report["pooled"]:
        entry["metrics"] = statistics(samples[entry["players"], entry["camera"], entry["mode"]])
    (out / "report.json").write_text(json.dumps(report, indent=2, allow_nan=False)+"\n")
    chart(report, out / "scaling.svg")
    print(out / "report.json")


if __name__ == "__main__":
    main()
