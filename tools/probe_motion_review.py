"""Verify and present paired path_trace --probe-motion captures offline."""
from __future__ import annotations

import argparse
import csv
import json
import math
import os
from pathlib import Path
import re
import statistics as stats
import struct
from urllib.parse import quote

from path_review import pfm

CASES = ("move", "paint", "stream", "off")
CHANGES = ("fixed", "fast")
GRIDS = ("uniform", "nested")


def check(ok, message):
    if not ok:
        raise ValueError(message)


def rows(path):
    """Parse strictly so a truncated capture cannot become a faster run."""
    result = []
    with path.open(encoding="utf-8", newline="") as stream:
        for row in csv.DictReader(stream):
            check(None not in row and None not in row.values(), f"Incomplete row in {path}")
            for field, value in row.items():
                if field in {"case", "mode", "action", "image"}:
                    continue
                if field == "path_mae" and value == "":
                    row[field] = None
                    continue
                v = float(value)
                signed = field in {"age", "eye_x", "eye_y", "eye_z", "x", "y", "z"}
                check(math.isfinite(v) and (signed or v >= 0), f"Invalid {field} in {path}")
                row[field] = int(v) if v.is_integer() else v
            result.append(row)
    return result


def measure(values):
    sample = sorted(values)
    return {"median": stats.median(sample), "p95": sample[math.ceil(.95 * len(sample)) - 1],
            "peak": max(sample)}


def timings(sequence, count, slots, mode):
    check([r["frame"] for r in sequence] == list(range(1, count+1)), "Missing timing frames")
    for i, r in enumerate(sequence):
        check(r["submission"] == sequence[0]["submission"] + i, "Discontinuous submission IDs")
        cells = r["probes"]
        check(cells > 0 and r["valid"] + r["relocated"] + r["inactive"] == cells and
              r["retained"] + r["exposed"] == cells, "Invalid probe counters")
        copies = r.get("ray_copies", slots)
        if "ray_copies" in r:
            check(copies == 1 and r.get("primary_rays") == 64*(cells-r["inactive"]),
                  "Incorrect active ray count or scratch copies")
        expected = 2*2912*cells + copies*cells*64*(48+12+32) + slots*(16+16*cells)
        check(expected == r["probe_bytes"] and bool(r["tracking_bytes"]) == (mode != "fixed"),
              "Invalid probe memory")
        total = sum(r[name + "_ms"] for name in ("trace", "classify", "blend", "light"))
        accounted = total + r["build_ms"] + r["upload_ms"] + r["before_graph_ms"]
        check(math.isclose(r["update_ms"], total, abs_tol=.00001) and
              r["frame_ms"] + .00001 >= accounted, "Invalid GPU pass times")
        check(r["regions"] <= 16 and r["global"] in (0, 1), "Invalid change counts")
        if mode == "fixed":
            check(not (r["regions"] or r["global"]), "Changes reached the fixed control")
    largest = max(sequence, key=lambda r: r["frame_ms"])
    fields = ("update_ms", "frame_ms", "cpu_ms", "prepare_ms", "build_ms", "upload_ms",
              "before_graph_ms", "probe_bytes", "tracking_bytes", "allocated_bytes")
    return {**{k: measure([r[k] for r in sequence]) for k in fields},
            "peak": largest, "uploads": sum(r["upload_bytes"] for r in sequence),
            "frames": [r["frame_ms"] for r in sequence],
            "preparation": [r["prepare_ms"] for r in sequence],
            "updates": [r["update_ms"] for r in sequence]}


def settled(series, threshold):
    """Require four observations and no later excursion above the limit."""
    final = 0
    for r in series:
        if r["age"] > 0 and r["mae"] > threshold:
            final = r["age"]
    return final + 1 if final + 4 <= series[-1]["age"] else None


def overlap(old, now):
    """Independently count matching lattice centers from the saved origins."""
    def levels(row):
        side = round((row["probes"] / row["levels"]) ** (1/3))
        check(side ** 3 * row["levels"] == row["probes"], "Invalid nested dimensions")
        anchor = (side - 1) // 2
        center = [round(row[k] / row["spacing"]) + anchor for k in "xyz"]
        for i in range(row["levels"]):
            yield row["spacing"] * 2**i, side, [x // 2**i for x in center]

    total = 0
    for a, n, p in levels(old):
        for b, m, q in levels(now):
            if math.isclose(a, b, rel_tol=1e-7) and n == m:
                total += math.prod(max(0, n-abs(x-y)) for x, y in zip(p, q))
    return total


def continuous_motion(directory, frames):
    data = rows(directory / "continuous.csv")
    count = min(512, max(64, frames))
    check(len(data) == 6*count, "Incomplete continuous motion study")
    result = dict(count=count)
    for case, step in (("sun", 2*math.pi/86400), ("orbit", 1/32)):
        result[case] = {}
        for mode in ("fixed", "flagged", "adaptive"):
            track = [r for r in data if (r["case"], r["mode"]) == (case, mode)]
            check([r["frame"] for r in track] == list(range(1, count+1)),
                  "Missing continuous motion frames")
            check(all(math.isclose(r["step"], step, rel_tol=.001) for r in track),
                  "Unexpected motion step or a stopped source")
            check(all(r["global"] == int(mode != "fixed" and case == "orbit") and
                      r["regions"] == int(mode == "flagged") for r in track),
                  "Unexpected continuous history change")
            if mode == "fixed":
                control = track
            else:
                check(all(a["step"] == b["step"] for a, b in zip(control, track)),
                      "Continuous motion tracks differ")
            # Normalize by the energy in each run. Include every interval,
            # including the very first and the last moving frame.
            energy = math.fsum(r["luminance"] for r in track)
            check(energy > 0, "No indirect light in the motion test")
            result[case][mode] = math.fsum(r["drift"] for r in track) / energy
    return result


def inspect(directory: Path, page: Path, verify=False):
    info = (directory / "motion.txt").read_text(encoding="utf-8").splitlines()
    extra = info[2:3] == ["Preview stops 0 2 4"]
    reserved = info[2 + int(extra):3 + int(extra)] == ["Reserve zoom capacity during warmup"]
    depth = None
    if " --probe-focus " in info[0]:
        match = re.search(r" --probe-focus (surface|camera)\b", info[0])
        check(match and len(info) >= 4 and info[-2].startswith("Focus depth "), "Missing focus")
        depth = float(info.pop(-2).removeprefix("Focus depth "))
        check(math.isfinite(depth) and depth >= 0 and (match[1] == "surface" or depth == 0),
              "Invalid projected focus")
    continuous = info[-2:-1] == ["Continuous motion controls"]
    check(len(info) == 3 + int(extra) + int(reserved) + int(continuous) and
          info[-1].startswith("Completed in "),
          f"Unfinished study in {directory}")
    command = info[0]
    match = re.fullmatch(r'path_trace "(.*)" --probe-motion --view (\d+) --size (\d+)x(\d+) '
                         r'--samples (\d+) .* --probe-resolution (\d+) --probe-frames (\d+).*', command)
    check(match, "Unrecognized motion command")
    scene = Path(match[1].replace("\\", "/")).stem
    view, width, height, samples, resolution, count = map(int, match.groups()[1:])
    slots = int(info[1].split()[-1])
    check(1 <= slots <= 2 and 8 <= count <= 4096 and 4 <= resolution <= 64, "Invalid run parameters")
    size = (width, height)
    base = quote(Path(os.path.relpath(directory, page.parent)).as_posix()) + "/"
    cases = CASES if match[1] == "bounce" else ()
    timing, changes, route = (rows(directory / f"{stem}.csv") for stem in ("timing", "changes", "route"))
    check(len(timing) == count * 2 * (len(cases)+1) and
          len(changes) == (count+1) * 2 * len(cases) and len(route) == 2 * (count+1),
          "Unexpected number of motion records")
    check(all(a["submission"] < b["submission"] for a, b in zip(timing, timing[1:])),
          "Reordered timings")

    def preview(stem):
        path = directory / (stem + ".png")
        with path.open("rb") as stream:
            header = stream.read(24)
        check(header[:8] == b"\x89PNG\r\n\x1a\n" and struct.unpack(">II", header[16:]) == size,
              f"Invalid preview {path}")

    def image(stem):
        preview(stem)
        if extra and not stem.startswith("route-levels-"):
            preview(stem + "-ev2")
            preview(stem + "-ev4")
        path = directory / (stem + ".pfm")
        if verify:
            return pfm(path, size)[1]
        check(path.stat().st_size > width * height * 12, f"Missing pixel data in {path}")

    def compare(a, b, metric):
        if verify:
            actual = math.fsum(abs(x-y) for x, y in zip(a, b)) / len(a)
            check(math.isclose(actual, metric, rel_tol=.000001, abs_tol=.00000001),
                  f"HDR error mismatch in {directory}")

    def sequence(name, mode):
        return [r for r in timing if (r["case"], r["mode"]) == (name, mode)]

    result = dict(scene=scene, base=base, size=list(size), slots=slots, count=count, view=view,
                  samples=samples, command=command, validation="--no-validation" not in command,
                  exposure_previews=extra, reserved=reserved, shared="ray_copies" in timing[0],
                  focus_depth=depth, changes={}, route={})

    if continuous:
        check(cases, "Continuous lighting controls require the point room")
        result["continuous"] = continuous_motion(directory, count)

    for name in cases:
        arrival = min(16, count // 2) if name == "move" else 1
        path = image(f"{name}-path")
        pair = dict(arrival=arrival)
        for mode in CHANGES:
            data = [r for r in changes if (r["case"], r["mode"]) == (name, mode)]
            check([r["frame"] for r in data] == list(range(count+1)), "Missing change frames")
            timed = sequence(name, mode)
            perf = timings(timed, count, slots, mode)
            if name == "stream":
                check(timed[0]["upload_bytes"] > 0, "Missing streamed mesh")
            if mode == "fast":
                check(timed[0]["regions"] or timed[0]["global"], "Unobserved change")
            check(all(t["levels"] == 1 and t["exposed"] == 0 for t in timed), "Reset stable grid")
            if mode == "fixed":
                threshold = .1 * data[arrival]["mae"]
                pair.update(threshold=threshold, probes=timed[0]["probes"])
            keys = []
            for r in data:
                f = r["frame"]
                check(r["age"] == f-arrival+1 and r["path_mae"] is not None, "Invalid endpoint")
                if not r["image"]:
                    continue
                keys.append(f)
                stem = f"{name}-{mode}-{f}"
                check(r["image"] == stem, "Wrong change preview")
                img = image(stem)
                compare(img, image(f"{name}-settled-{f}"), r["mae"])
                compare(img, path, r["path_mae"])
            if mode == "fixed":
                pair["keys"] = keys
            consecutive = set(range(min(count, arrival+16)+1))
            check(pair["keys"] == keys and consecutive | {count} <= set(keys), "Unpaired checkpoints")
            # Disregard monotone progress toward the new value in each
            # channel. Excess variation captures reversals and overshoot.
            end = min(arrival+16, count)
            first = pfm(directory / (data[arrival]["image"] + ".pfm"), size)[1]
            last = pfm(directory / (data[end]["image"] + ".pfm"), size)[1]
            net = math.fsum(abs(x-y) for x, y in zip(first, last)) / len(first)
            drift = math.fsum(r["drift"] for r in data[arrival+1:end+1])
            check(drift + .000001 >= net, "Impossible temporal variation")
            time = end-arrival
            tail = data[-min(32, (count-arrival+1)//2):]
            pair[mode] = dict(error=[r["mae"] for r in data], path=[r["path_mae"] for r in data],
                              settle=settled(data, threshold), flicker=stats.mean(r["drift"] for r in tail),
                              early=max(0., drift-net)/time, window=time, tail=len(tail), timing=perf)
        result["changes"][name] = pair

    anchors = {0, count//2, 2*count//3}
    for mode in GRIDS:
        data = [r for r in route if r["mode"] == mode]
        check([r["frame"] for r in data] == list(range(count+1)), "Missing camera frames")
        timed = sequence("route", mode)
        perf = timings(timed, count, slots, mode)
        keys = []
        for f, r in enumerate(data):
            event = {0: "start", count//3: "zoom", 2*count//3: "cut", 5*count//6: "wide"}
            check(r["action"] == event.get(f, "scroll" if r["exposed"] else "pan"),
                  "Missing zoom, cut or pan")
            check(r["spacing"] > 0 and r["focal"] > 0 and
                  r["levels"] == (1 if mode == "uniform" else 4+int(count//3 <= f < 5*count//6)),
                  "Incorrect camera level count")
            if f:
                check(all(r[k] == timed[f-1][k] for k in ("probes", "retained", "exposed", "levels")),
                      "Camera timing and image runs disagree")
            retained = r["probes"] if mode == "uniform" or not f else overlap(data[f-1], r)
            check(retained == r["retained"] == r["probes"]-r["exposed"],
                  "World-space overlap mismatch")
            check((r["path_mae"] is not None) == (f in anchors), "Invalid camera reference")
            if r["image"]:
                keys.append(f)
                stem = f"route-{mode}-{f}"
                check(r["image"] == stem, "Wrong camera preview")
                img = image(stem)
                if f in anchors:
                    compare(img, image(f"route-path-{f}"), r["path_mae"])
                if mode == "nested":
                    image(f"route-levels-{f}")
        if mode == "uniform":
            result["route"].update(keys=keys, anchors=sorted(anchors))
            poses = [[r[k] for k in ("eye_x", "eye_y", "eye_z", "focal")] for r in data]
        else:
            check(poses == [[r[k] for k in ("eye_x", "eye_y", "eye_z", "focal")] for r in data],
                  "Camera tracks differ")
        check(result["route"]["keys"] == keys and anchors | {count, count//3, 5*count//6} <= set(keys),
              "Missing paired camera checkpoints")
        # Each slot may first encounter the larger working set on a
        # different update. Compare to the last pre-zoom allocation.
        zoom = count // 3
        growth = timed[zoom + slots - 2]["allocated_bytes"] - timed[zoom - 2]["allocated_bytes"]
        result["route"][mode] = dict(timing=perf, frames=data, zoom_growth=growth)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+", type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--verify", action="store_true", help="Recompute captured HDR errors")
    args = parser.parse_args()
    page = args.output.resolve()
    if page.suffix.lower() != ".html" or page.exists():
        parser.error("Use a new .html output path")
    runs = [inspect(p.resolve(), page, args.verify) for p in args.runs]
    html = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
    payload = json.dumps(runs, separators=(",", ":"), allow_nan=False).replace("<", "\\u003c")
    check(html.count("MOTION_DATA") == 1, "Invalid viewer template")
    page.parent.mkdir(parents=True, exist_ok=True)
    with page.open("x", encoding="utf-8") as stream:
        stream.write(html.replace("MOTION_DATA", payload))
    print(f"Saved {len(runs)} motion studies to {page}")


if __name__ == "__main__":
    main()
