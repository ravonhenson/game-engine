"""Build an offline comparison of real-time probe lighting and the CPU reference."""
from __future__ import annotations

import argparse
import json
import math
import os
from pathlib import Path
import re
import struct
from statistics import median
from urllib.parse import quote

from path_review import encode, pfm, read_csv, run_info

TERMS = ("beauty", "diffuse", "bounce", "sky", "emitters", "primary", "specular")
LABELS = {"bounce": "Point light", "room": "Ceiling panel", "bistro": "Bistro",
          "sponza": "Sponza", "interior": "Bistro interior", "helmet": "Flight Helmet"}


def values(row):
    result = {key: float(value) for key, value in row.items() if key != "layer"}
    if not all(math.isfinite(x) for x in result.values()):
        raise ValueError("Nonfinite probe metrics")
    return result


def live_metrics(directory: Path, page: Path, passes: int, probes: int, control=False):
    # Timings are delayed by frame slots. Check the submitted sequence before
    # calculating percentiles, excluding every capture and warm-up.
    rows = read_csv(directory / "live-timing.csv")
    if len(rows) != passes or passes < 28:
        raise ValueError(f"Incomplete probe timing sequence in {directory}")
    fields = ("trace_ms", "light_ms", "blend_ms", "update_ms", "scene_ms", "frame_ms")
    times = {k: [] for k in fields}
    start = int(rows[0]["submission"])
    for i, row in enumerate(rows):
        phase = "capture" if i < 2 or i == passes-1 else "warmup" if i < 26 else "steady"
        if row["phase"] != phase or int(row["submission"]) != start+i or int(row["rotation"]) != i:
            raise ValueError(f"Invalid live update {i} in {directory}")
        if phase != "steady":
            continue
        if int(row["upload_bytes"]) or float(row["build_ms"]):
            raise ValueError(f"Unexpected upload or build in {directory}")
        for k in fields:
            t = float(row[k])
            if not math.isfinite(t) or t < 0:
                raise ValueError(f"Invalid {k} in {directory}")
            times[k].append(t)
        if not math.isclose(sum(times[k][-1] for k in fields[:3]), times["update_ms"][-1],
                            rel_tol=1e-6, abs_tol=1e-6):
            raise ValueError(f"Mismatched probe pass timings in {directory}")
    stats = {k: {"median": median(x), "p95": sorted(x)[math.ceil(.95*len(x))-1]}
             for k, x in times.items()}
    memory, = read_csv(directory / "live-memory.csv")
    for name, stride in (("probes", 1), ("hit_bytes", 64*48), ("direction_bytes", 64*12),
                         ("radiance_bytes", 64*32), ("volume_bytes", 2880)):
        if int(memory[name]) != probes*stride:
            raise ValueError(f"Incorrect {name} in {directory}")
    slots = int(memory["slots"])
    if slots not in (1, 2):
        raise ValueError("Unexpected number of frame slots")
    storage = slots*sum(int(memory[k]) for k in ("hit_bytes", "direction_bytes", "radiance_bytes"))
    storage += 2*int(memory["volume_bytes"])
    replay = read_csv(directory / "live-replay.csv")
    layers = ("hit_sky", "ray_sky", "ray_reflected", "ray_emission",
              "filter_light", "filter_distance", "filter_square")
    if [(int(x["rotation"]), x["field"]) for x in replay] != [(i, k) for i in range(2) for k in layers]:
        raise ValueError(f"Missing CPU checks in {directory}")
    for x in replay:
        if not all(math.isfinite(float(v)) and float(v) >= 0 for k, v in x.items() if k != "field"):
            raise ValueError(f"Invalid replay data in {directory}")
        if x["field"] == "hit_sky" and int(x["samples"]) != probes*64:
            raise ValueError(f"Incorrect replay count in {directory}")
        if x["field"].startswith("filter_") and int(x["above"]):
            raise ValueError(f"Probe filter replay failed in {directory}")

    # Average per channel over both rotations. The number of hits may differ.
    for offset in (0, len(layers)):
        hits, sky, reflected, emission, light, distance, square = replay[offset:offset+len(layers)]
        n = int(reflected["samples"])
        if (int(sky["samples"]) + n + int(hits["above"]) != probes*64
                or int(emission["samples"]) != n or int(light["samples"]) != probes*3*6*6
                or any(int(k["samples"]) != probes*12*12 for k in (distance, square))):
            raise ValueError(f"Incomplete probe replay in {directory}")

    def radiance(field):
        rows = [x for x in replay if x["field"] == field]
        channels = sum(int(x["channels"]) for x in rows)
        if channels != 3 * sum(int(x["samples"]) for x in rows):
            raise ValueError(f"Invalid {field} replay in {directory}")
        if not channels:
            return None
        return [sum(float(x["mae"])*int(x["channels"]) for x in rows)/channels,
                max(float(x["max_abs"]) for x in rows)]

    def link(stem):
        path = directory / stem
        if not path.is_file():
            raise ValueError(f"Missing diagnostic file {path}")
        return quote(Path(os.path.relpath(path, page.parent)).as_posix())


    return {"timing": stats, "updates": times["update_ms"], "bytes": storage, "probes": probes,
            "disagreements": sum(int(x["above"]) for x in replay if x["field"] == "hit_sky"),
            "filterMax": max(float(x["max_scaled"]) for x in replay if x["field"].startswith("filter_")),
            "rays": {name: radiance("ray_" + name) for name in ("sky", "reflected", "emission")},
            "timingFile": link("live-timing.csv"), "replayFile": link("live-replay.csv"),
            "worstFile": link("live-worst.csv"),
            "command": link("../run.txt" if control else "run.txt")}


def feedback_metrics(directory, output, passes, probes, metrics, details):
    control = live_metrics(directory / "control", output, passes, probes, control=True)
    if control["bytes"] != details["bytes"]:
        raise ValueError(f"Different feedback storage in {directory}")
    for term in ("primary", "sky", "emitters", "specular"):
        if metrics[term + "_control"] != metrics[term + "_on"]:
            raise ValueError(f"Feedback changed {term} in {directory}")

    path = directory / "feedback-convergence.csv"
    rows = [values(row) for row in read_csv(path)]
    schedule = (1, 2, 4, 8, 16, 32, 64, 96, 128, 192, 256, 384, 512, 768, 1024)
    if [row["update"] for row in rows] != [i for i in schedule if i < passes] + [passes]:
        raise ValueError(f"Missing feedback checkpoint in {directory}")
    cold = metrics["bounce_cold"]
    for row in rows:
        if (row["opaque_pixels"] != cold["opaque_pixels"]
                or not math.isclose(row["reference_luminance"], cold["reference_luminance"], rel_tol=1e-7)
                or any(x < 0 for x in row.values())):
            raise ValueError(f"Inconsistent feedback reference in {directory}")
        for source, side in (("control", "control"), ("feedback", "on")):
            for field, metric in (("luminance", "vulkan_luminance"), ("mae", "mae_rgb")):
                value = row[f"{source}_{field}"]
                if row["update"] in (1, passes):
                    target = cold if row["update"] == 1 else metrics[f"bounce_{side}"]
                    if not math.isclose(value, target[metric], rel_tol=1e-7):
                        raise ValueError(f"Feedback replay disagrees with {metric} in {directory}")
    details.update(control=control, convergence=rows,
                   convergenceFile=quote(Path(os.path.relpath(path, output.parent)).as_posix()))


def inspect(directory: Path, output: Path, hdr=False):
    info, final = run_info(directory)
    scene = Path(info[1].rsplit('" --view ', 1)[0].split('"', 1)[1].replace("\\\\", "/")).stem
    summary = next((line for line in info if line.startswith("Probes ")), "")
    fields = summary.split()
    if not fields:
        raise ValueError(f"Run path_trace with --probes, --live-probes or --probe-feedback first for {directory}")
    w, h = map(int, re.search(r" --size (\d+)x(\d+)", info[1]).groups())
    grid = int(re.search(r" --grid (\d+)", info[1])[1])
    exposure = float(re.search(r" --exposure (\S+)", info[1])[1])
    rows = read_csv(directory / "probe-comparison.csv")
    metrics = {row["layer"]: values(row) for row in rows}
    options = info[1].rsplit('" --view ', 1)[1].split()
    feedback = "--probe-feedback" in options
    live = feedback or "--live-probes" in options
    sides = (("off", "cold", "control", "on") if feedback else
             ("off", "cold", "on") if live else ("off", "on"))
    if len(rows) != len(metrics) or set(metrics) != {f"{name}_{side}" for name in TERMS for side in sides}:
        raise ValueError(f"Incomplete light terms in {directory}")
    coverage = values(read_csv(directory / "probe-coverage.csv")[0])
    count = coverage["opaque_pixels"]
    if not 0 < count <= w*h or any(row["opaque_pixels"] != count for row in metrics.values()):
        raise ValueError(f"Comparison masks disagree in {directory}")

    images = {}

    def image(key, stem, display=False):
        png = directory / (stem + ".png")
        with png.open("rb") as stream:
            header = stream.read(24)
        factor = grid if display else 1
        if (header[:8] != b"\x89PNG\r\n\x1a\n" or
                struct.unpack(">II", header[16:24]) != (w*factor, h*factor)):
            raise ValueError(f"Invalid preview or unexpected size for {png}")
        record = {"png": quote(Path(os.path.relpath(png, output.parent)).as_posix())}
        if hdr and not display:
            _, pixels = pfm(directory / (stem + ".pfm"), (w, h))
            record["rgb"] = encode(pixels)
        images[key] = record

    for term in TERMS:
        for side in (*sides, "reference"):
            stem = f"probe-{side}-{term}"
            if term == "beauty" and side in ("off", "reference"):
                stem = "vulkan" if side == "off" else "reference"
            image(f"{term}_{side}", stem)
    for side in sides:
        image("error_" + side, "probe-error-" + side)
        for style in ("toon", "zine"):
            image(f"{style}_{side}", f"probe-{style}-{side}", display=True)
    image("coverage", "probe-coverage")
    passes = int(fields[fields.index("passes")+1])
    probes = math.prod(map(int, fields[1].split("x")))
    details = live_metrics(directory, output, passes, probes) if live else None
    if feedback:
        feedback_metrics(directory, output, passes, probes, metrics, details)
    label = LABELS.get(scene, scene)
    if " --ray-decode-alpha" in info[1]:
        label += " · Decoded alpha"
    return {"label": label, "scene": scene, "live": details, "width": w, "height": h, "grid": grid,
            "spp": int(final["spp"]), "exposure": exposure, "metrics": metrics, "coverage": coverage,
            "volume": fields[1], "spacing": float(fields[fields.index("spacing")+1]),
            "passes": passes, "bytes": int(fields[fields.index("bytes")+1]),
            "seconds": float(fields[fields.index("study" if live else "fill")+1]), "images": images}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--hdr", action="store_true", help="embed linear RGB for exposure and pixel inspection")
    args = parser.parse_args()
    output = args.output.resolve()
    if output.suffix.lower() != ".html" or output.exists():
        parser.error("Choose a new .html file")
    runs = [inspect(path.resolve(), output, args.hdr) for path in args.runs]
    # Repeated fills share many identical reference, direct and zero-valued
    # layers. Keep one lossless payload for each distinct image in the page.
    labels = [run["label"] for run in runs]
    payloads = {}
    for i, run in enumerate(runs):
        if labels.count(run["label"]) > 1:
            same_scene = [r for name, r in zip(labels, runs) if name == labels[i]]
            if len({r["volume"] for r in same_scene}) > 1:
                run["label"] += " · " + run["volume"].replace("x", "×")
            elif run["live"]:
                if any(r["live"] and "control" in r["live"] for r in same_scene):
                    run["label"] += " · " + ("Feedback" if "control" in run["live"] else "First hit")
                run["label"] += f" · {run['passes']:,} updates"
            else:
                run["label"] += f" · {run['passes'] * 64:,} rays"
        for name, record in run["images"].items():
            if "rgb" not in record:
                continue
            rgb = record["rgb"]
            if rgb in payloads:
                del record["rgb"]
                record["copy"] = payloads[rgb]
            else:
                payloads[rgb] = (i, name)
    before, after = Path(__file__).with_suffix(".html").read_text(encoding="utf-8").split("/*PROBE_DATA*/[]")
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("x", encoding="utf-8") as stream:
        stream.write(before)
        for chunk in json.JSONEncoder(allow_nan=False, separators=(",", ":")).iterencode(runs):
            stream.write(chunk.replace("<", "\\u003c"))
        stream.write(after)
    print(f"Saved {len(runs)} DDGI comparisons to {output}")


if __name__ == "__main__":
    main()
