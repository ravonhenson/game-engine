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


def read_placements(directory: Path, page: Path, size, fields):
    path = directory / "probe-placements.csv"
    rows = read_csv(path)
    nx, ny, nz = size
    if len(rows) != nx*ny*nz:
        raise ValueError(f"Incomplete probe locations in {directory}")
    names = ("valid", "relocated", "inactive")

    def unpack(row, prefix=""):
        state = names.index(row[prefix + "state"])
        offset = [float(row[prefix + key]) for key in ("dx", "dy", "dz")]
        if not all(math.isfinite(v) and abs(v) <= .45 for v in offset):
            raise ValueError(f"Invalid offset in {path}")
        ticks = [round(v*1024) for v in offset]
        if (any(abs(v - t/1024) > 1e-7 for v, t in zip(offset, ticks))
                or math.hypot(*offset) > .45 or any(ticks) != (state == 1)):
            raise ValueError(f"Invalid relocation in {path}")
        return [state, *ticks]

    cells, mismatches = [], {}
    counts = dict.fromkeys(names, 0)
    for i, row in enumerate(rows):
        if [int(row[k]) for k in ("probe", "x", "y", "z")] != [i, i % nx, i//nx % ny, i//nx//ny]:
            raise ValueError(f"Misordered cell in {path}")
        gpu, cpu = unpack(row), unpack(row, "cpu_")
        cells.append(gpu)
        counts[names[gpu[0]]] += 1
        if gpu != cpu:
            mismatches[i] = cpu
    start = fields.index("origin") + 1
    origin = list(map(float, fields[start:start+3]))
    if len(origin) != 3 or not all(math.isfinite(v) for v in origin):
        raise ValueError(f"Invalid grid origin in {directory}")
    return {"size": size, "origin": origin, "counts": counts, "cells": cells, "cpu": mismatches,
            "file": quote(Path(os.path.relpath(path, page.parent)).as_posix())}


def live_metrics(directory: Path, page: Path, passes: int, probes: int, control=False, placements=None):
    # Timings are delayed by frame slots. Check the submitted sequence before
    # calculating percentiles, excluding every capture and warm-up.
    rows = read_csv(directory / "live-timing.csv")
    if len(rows) != passes or passes < 28:
        raise ValueError(f"Incomplete probe timing sequence in {directory}")
    fields = ("trace_ms", "light_ms", "blend_ms", "update_ms", "scene_ms", "frame_ms")
    if placements:
        fields = ("classify_ms", *fields)
    times = {k: [] for k in fields}
    start = int(rows[0]["submission"])
    for i, row in enumerate(rows):
        phase = "capture" if i < 2 or i == passes-1 else "warmup" if i < 26 else "steady"
        if row["phase"] != phase or int(row["submission"]) != start+i or int(row["rotation"]) != i:
            raise ValueError(f"Invalid live update {i} in {directory}")
        if placements and any(int(row[k]) != count for k, count in placements["counts"].items()):
            raise ValueError(f"Probe state counters changed on update {i} in {directory}")
        if "primary_rays" in row:
            active = probes if phase == "capture" else probes - int(row["inactive"])
            if int(row["primary_rays"]) != 64*active:
                raise ValueError(f"Incorrect active ray count in {directory}")
        if phase != "steady":
            continue
        if int(row["upload_bytes"]) or float(row["build_ms"]):
            raise ValueError(f"Unexpected upload or build in {directory}")
        for k in fields:
            t = float(row[k])
            if not math.isfinite(t) or t < 0:
                raise ValueError(f"Invalid {k} in {directory}")
            times[k].append(t)
        if not math.isclose(sum(times[k][-1] for k in fields[:-3]), times["update_ms"][-1],
                            rel_tol=1e-6, abs_tol=1e-6):
            raise ValueError(f"Mismatched probe pass timings in {directory}")
    stats = {k: {"median": median(x), "p95": sorted(x)[math.ceil(.95*len(x))-1]}
             for k, x in times.items()}
    memory, = read_csv(directory / "live-memory.csv")
    for name, stride in (("probes", 1), ("hit_bytes", 64*48), ("direction_bytes", 64*12),
                         ("radiance_bytes", 64*32)):
        if int(memory[name]) != probes*stride:
            raise ValueError(f"Incorrect {name} in {directory}")
    # Captures before placement and adaptive history remain readable.
    strides = (2896, 2912) if "placement_bytes" in memory else (2880,)
    if int(memory["volume_bytes"]) not in {probes * n for n in strides}:
        raise ValueError(f"Incorrect probe volume size in {directory}")
    placement_bytes = (16 + probes*16) if placements else 0
    if int(memory.get("placement_bytes", 0)) != placement_bytes:
        raise ValueError(f"Incorrect placement storage in {directory}")
    slots = int(memory["slots"])
    if slots not in (1, 2):
        raise ValueError("Unexpected number of frame slots")
    copies = int(memory.get("ray_copies", slots))
    if "ray_copies" in memory and copies != 1:
        raise ValueError("Unexpected ray buffer copy count")
    storage = copies*sum(int(memory[k]) for k in ("hit_bytes", "direction_bytes", "radiance_bytes"))
    storage += 2*int(memory["volume_bytes"]) + slots*placement_bytes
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
            "shared": "ray_copies" in memory, "primary": int(rows[26].get("primary_rays", probes*64)),
            "placements": placements, "placementBytes": slots*placement_bytes,
            "disagreements": sum(int(x["above"]) for x in replay if x["field"] == "hit_sky"),
            "filterMax": max(float(x["max_scaled"]) for x in replay if x["field"].startswith("filter_")),
            "rays": {name: radiance("ray_" + name) for name in ("sky", "reflected", "emission")},
            "timingFile": link("live-timing.csv"), "replayFile": link("live-replay.csv"),
            "worstFile": link("live-worst.csv"),
            "command": link("../run.txt" if control else "run.txt")}


def feedback_metrics(directory, output, passes, probes, metrics, details, reflections):
    control = live_metrics(directory / "control", output, passes, probes, control=True)
    states = details["placements"] is not None
    if control["bytes"] + details["placementBytes"] != details["bytes"]:
        raise ValueError(f"Different feedback storage in {directory}")
    fixed = ("primary",) if states else ("primary", "sky", "emitters")
    if not reflections:
        fixed += ("specular",)
    for term in fixed:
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
                # Only the feedback comparison shares both cold origins.
                if row["update"] == 1 and states and side == "control":
                    continue
                if row["update"] in (1, passes):
                    target = cold if row["update"] == 1 else metrics[f"bounce_{side}"]
                    if not math.isclose(value, target[metric], rel_tol=1e-7):
                        raise ValueError(f"Feedback replay disagrees with {metric} in {directory}")
    details.update(control=control, convergence=rows,
                   convergenceFile=quote(Path(os.path.relpath(path, output.parent)).as_posix()))


def sky_metrics(directory, metrics, count, spacing, image):
    """Compare the additional reference layers on the same opaque mask."""
    def check(rows):
        if any(row["opaque_pixels"] != count or min(row.values()) < 0 for row in rows):
            raise ValueError(f"Invalid diagnostic mask or measurement in {directory}")

    distance = split = None
    source = directory / "probe-sky-distance.csv"
    if source.exists():
        normal, distant = (values(r) for r in read_csv(source))
        check((normal, distant))
        sky = metrics["sky_on"]
        if (normal["start"] != 0 or not math.isclose(distant["start"], spacing, rel_tol=1e-5)
                or any(not math.isclose(normal[k], sky[k], rel_tol=1e-6)
                       for k in ("reference_luminance", "mae_rgb", "rmse_rgb"))
                or any(not math.isclose(r["probe_luminance"], sky["vulkan_luminance"], rel_tol=1e-6)
                       for r in (normal, distant))):
            raise ValueError(f"Unpaired sky measurements in {directory}")
        distance = distant
        image("sky_distant", "probe-reference-distant-sky")
    source = directory / "probe-reflections.csv"
    if source.exists():
        rows = read_csv(source)
        if [r["layer"] for r in rows] != ["sky", "surfaces"]:
            raise ValueError(f"Missing reflection term in {directory}")
        split = {r["layer"]: values(r) for r in rows}
        check(split.values())
        for field in ("reference_luminance", "vulkan_luminance"):
            if not math.isclose(sum(r[field] for r in split.values()), metrics["specular_on"][field],
                                rel_tol=1e-5, abs_tol=1e-7):
                raise ValueError(f"Reflections do not sum to the measured total in {directory}")
        image("reflected_sky", "probe-on-reflected-sky")
    return distance, split


def sky_pixels(directory, size, count, metrics, distant):
    """Compare paired HDR pixels so a change of mean cannot hide spatial disagreement."""
    def load(name):
        return pfm(directory / (name + ".pfm"), size)[1]

    mask = load("comparison-mask")
    selected = [i for i in range(0, len(mask), 3) if mask[i] == 1]
    if len(selected) != count:
        raise ValueError(f"Sky mask disagrees with captures in {directory}")
    probe = load("probe-on-sky")

    def luminance(p, i):
        return .2126*p[i] + .7152*p[i+1] + .0722*p[i+2]

    def errors(stem, expected):
        ref = load(stem)
        mae = math.fsum(abs(ref[j]-probe[j]) for i in selected for j in range(i, i+3)) / (3*count)
        if not math.isclose(mae, expected["mae_rgb"], rel_tol=1e-5, abs_tol=1e-8):
            raise ValueError(f"Sky image and error disagree in {directory}: {stem}")
        return [abs(luminance(ref, i) - luminance(probe, i)) for i in selected]

    before = errors("probe-reference-sky", metrics["sky_on"])
    after = errors("probe-reference-distant-sky", distant)
    distant["closer"] = sum(b < a for a, b in zip(before, after))
    distant["farther"] = sum(b > a for a, b in zip(before, after))


def inspect(directory: Path, output: Path, hdr=False):
    info, final = run_info(directory)
    scene = Path(info[1].rsplit('" --view ', 1)[0].split('"', 1)[1].replace("\\\\", "/")).stem
    summary = next((line for line in info if line.startswith("Probes ")), "")
    fields = summary.split()
    if not fields:
        raise ValueError(f"Run path_trace with --probes, --live-probes, --probe-feedback or --probe-states first for {directory}")
    w, h = map(int, re.search(r" --size (\d+)x(\d+)", info[1]).groups())
    grid = int(re.search(r" --grid (\d+)", info[1])[1])
    exposure = float(re.search(r" --exposure (\S+)", info[1])[1])
    rows = read_csv(directory / "probe-comparison.csv")
    metrics = {row["layer"]: values(row) for row in rows}
    options = info[1].rsplit('" --view ', 1)[1].split()
    states = "--probe-states" in options
    feedback = states or "--probe-feedback" in options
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
    size = list(map(int, fields[1].split("x")))
    probes = math.prod(size)
    volume_bytes = int(fields[fields.index("bytes")+1])
    if volume_bytes not in {probes * n for n in (2880, 2896, 2912)} or (states and volume_bytes == probes*2880):
        raise ValueError(f"Unexpected volume layout in {directory}")
    placements = read_placements(directory, output, size, fields) if states else None
    details = live_metrics(directory, output, passes, probes, placements=placements) if live else None
    spacing = float(fields[fields.index("spacing")+1])
    distance, reflections = sky_metrics(directory, metrics, count, spacing, image)
    if hdr and distance:
        sky_pixels(directory, (w, h), count, metrics, distance)
    # Shared-stream runs always include the reflection split. Older studies
    # predate both diagnostics and remain readable without these files.
    if details and details["shared"] and (not reflections or (states and not distance)):
        raise ValueError(f"Missing sky or reflection measurements in {directory}")
    if feedback:
        feedback_metrics(directory, output, passes, probes, metrics, details, reflections)
    label = LABELS.get(scene, scene)
    if " --ray-decode-alpha" in info[1]:
        label += " · Decoded alpha"
    return {"label": label, "scene": scene, "live": details, "width": w, "height": h, "grid": grid,
            "spp": int(final["spp"]), "exposure": exposure, "metrics": metrics, "coverage": coverage,
            "volume": fields[1], "spacing": spacing, "distance": distance, "reflections": reflections,
            "passes": passes, "bytes": volume_bytes,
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
                    mode = "Feedback" if "control" in run["live"] else "First hit"
                    run["label"] += " · " + ("Probe states" if run["live"]["placements"] else mode)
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
