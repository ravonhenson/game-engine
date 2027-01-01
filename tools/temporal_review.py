"""Capture and compare the two render_bench stability routes. Standard library only."""
from __future__ import annotations

import argparse
import csv
import io
import json
import os
import re
from pathlib import Path
import subprocess
import sys
from urllib.parse import quote


ROOT = Path(__file__).resolve().parents[1]
MANIFEST = Path(__file__).with_name("temporal_cases.json")
PRESETS = {scene["id"]: scene for scene in json.loads(MANIFEST.read_text(encoding="utf-8"))}
ROUTES = ("frame", "controls")
JUMP_CHECKS = ("over24", "over96", "first_over24")
MOTION_CHECKS = (*JUMP_CHECKS, "flicker_rms", "rgb24", "rgb96")
# At a stop the filter is still converging. Check for flashes here,
# and require a fully stable image on the subsequent hold.
CHECKS = {"turn": MOTION_CHECKS, "travel": MOTION_CHECKS, "settle": JUMP_CHECKS}
EDGE_CHECKS = {"edge24": "above 24", "edge48": "above 48",
               "edge24_moving": "during motion", "edge24_flat": "on flat areas"}
SEGMENTS = {"still": 16, "turn": 12, "travel": 12, "settle": 24, "held": 8}
LIGHTING = ("--light-mode", "clustered", "--local-shadows", "soft",
            "--source-radius", "0.08", "--shadow-samples", "48")
VALIDATION = ("VUID-", "SYNC-HAZARD", "[vulkan error]", "Validation Error")
TEMPLATE = Path(__file__).with_suffix(".html")


def cases(scenes):
    for scene in scenes:
        for view in range(1, PRESETS[scene]["views"] + 1):
            yield scene, view, f"{scene}-{view}"


def executable(folder, name):
    return folder / (name + (".exe" if sys.platform == "win32" else ""))


def new_recording(folder, scenes):
    if folder.exists():
        raise ValueError(f"Capture directory already exists. Choose a new output path. {folder}")
    assets = ROOT / "build" / "benchmarks"
    missing = [path for name in scenes
               for path in (PRESETS[name]["model"], PRESETS[name]["environment"])
               if path and not (assets / path).is_file()]
    if missing:
        raise ValueError("Missing assets under build/benchmarks\n" + "\n".join(missing))
    folder.mkdir(parents=True, exist_ok=False)
    (folder / "logs").mkdir()


def run_bench(folder, key, role, command):
    path = folder / "logs" / f"{role}-{key}.log"
    run = subprocess.run(command, cwd=ROOT, stdout=subprocess.PIPE,
                         stderr=subprocess.STDOUT, text=True, errors="replace")
    path.write_text(run.stdout, encoding="utf-8")
    if run.returncode or any(message in run.stdout for message in VALIDATION):
        raise RuntimeError(f"Capture failed. See {path}")
    return run.stdout.splitlines()


def capture(folder, build, scenes, baseline):
    new_recording(folder, scenes)
    exe = executable(build, "render_bench")
    # With no previous suite, spatial AA is the control. Label it as such.
    roles = ("after", "reference") if baseline else ("before", "after", "reference")
    for scene, view, key in cases(scenes):
        for role in roles:
            print("Rendering", key, role, flush=True)
            mode = "--stability-reference" if role == "reference" else "--stability-study"
            command = [exe, scene, "--view", str(view), *LIGHTING, "--aa",
                       "spatial" if role == "before" else "temporal", mode, folder / role / key]
            run_bench(folder, key, role, command)


def expected_changes(animated):
    fixed = 44 if animated else 0
    return f"Resolved RGB changed on {fixed}/44 fixed transitions and 48/48 moving transitions"


def check_modes(folder, build, scenes):
    """Repeat the two input routes with fallback settings and an intentionally changing scene."""
    new_recording(folder, scenes)
    modes = {
        "single": ("--frames-in-flight", "1", "--no-indexed-textures"),
        "scaled": ("--scale", "0.75"),
        "animated": ("--lights", "64", "--animate-lights"),
    }
    failures = []
    for scene, view, key in cases(scenes):
        for name, options in modes.items():
            cmd = [executable(build, "render_bench"), scene, "--view", str(view), *LIGHTING,
                   "--aa", "temporal", *options, "--stability-study", "-"]
            lines = run_bench(folder, key, name, cmd)
            one(lines, f"View {view}/{PRESETS[scene]['views']} ")
            result = one(lines, "Resolved RGB changed")
            print(key, name, result, flush=True)
            if result != expected_changes(name == "animated"):
                failures.append(f"{key} {name}")
    if failures:
        raise RuntimeError("Unexpected frame changes in " + ", ".join(failures))


def log(folder, role, key):
    path = folder / "logs" / f"{role}-{key}.log"
    raw = path.read_bytes()
    out = raw.decode("utf-16" if raw.startswith(b"\xff\xfe") else "utf-8-sig")
    if not out or any(message in out for message in VALIDATION):
        raise ValueError(f"Validation failure in {path}")
    return out.splitlines()


def one(lines, prefix):
    hits = [line for line in lines if line.startswith(prefix)]
    if len(hits) != 1:
        raise ValueError(f"Expected one {prefix!r} line in the render log")
    return hits[0]


def inspect(folder, prior, old_role, scene, view, key):
    old = log(prior, old_role, key)
    current = log(folder, "after", key)
    reference = log(folder, "reference", key)
    header = one(current, f"View {view}/{PRESETS[scene]['views']} ")
    one(current, "Fine step ")
    for lines in (old, reference):
        for prefix in ("View ", "Environment "):
            if one(current, prefix) != one(lines, prefix):
                raise ValueError(f"Camera or lighting mismatch at {key}")
        # Pre-diagnostic builds emitted only the starting camera.
        if (lines is reference or old_role == "after"
                or any(line.startswith("Fine step ") for line in lines)):
            if one(current, "Fine step ") != one(lines, "Fine step "):
                raise ValueError(f"Motion mismatch at {key}")
    if one(reference, "Reference complete") != "Reference complete, 50 poses at 64 samples per pixel":
        raise ValueError(f"Incomplete reference at {key}")
    status = one(current, "Resolved RGB changed")
    if status != expected_changes(False):
        print(f"{key} failed stability. {status}", file=sys.stderr)
        return header, False
    return header, True


def score(build, folders):
    result = subprocess.run([executable(build, "temporal_score"), *folders],
                            check=True, stdout=subprocess.PIPE, text=True)
    rows = list(csv.DictReader(io.StringIO(result.stdout)))
    expected = {(p, seg, side) for p in ROUTES for seg in SEGMENTS for side in ("before", "after")}
    if len(rows) != len(expected) or {(r["path"], r["segment"], r["build"]) for r in rows} != expected:
        raise ValueError("Incomplete stability measurements")
    if "edge_peak_frame" not in rows[0]:
        raise ValueError("Rebuild temporal_score for the color and edge checks")
    sizes = {(row["width"], row["height"]) for row in rows}
    if len(sizes) != 1:
        raise ValueError("Different drawable sizes on the two camera paths")
    for row in rows:
        if int(row["pairs"]) != SEGMENTS[row["segment"]] - 1:
            raise ValueError("Incorrect frame count")
    return rows


def summarize(rows):
    data = {}
    for r in rows:
        sides = data.setdefault(r["path"], {}).setdefault(r["segment"], {})
        sides[r["build"]] = {k: float(r[k]) if r[k] else None for k in
                             ("changed", "first_changed", "rmse", "flicker_rms", "over24", "over96",
                              "first_over24", "gradient_ratio", "crop_x", "crop_y",
                              "peak", "peak_x", "peak_y", "peak_frame", "rgb24", "rgb96",
                              "edge_samples", "edge24", "edge48", "edge24_moving", "edge24_flat",
                              "edge_peak", "edge_peak_x", "edge_peak_y", "edge_peak_frame")}
    return data


def review(folder, build, scenes, baseline, label, strict=False):
    prior, old_role = (baseline, "after") if baseline else (folder, "before")
    all_rows, views, warnings = [], [], []
    passed = True
    edge_increases = 0
    for scene, view, key in cases(scenes):
        print("Comparing", key, flush=True)
        header, valid = inspect(folder, prior, old_role, scene, view, key)
        paths = [prior / old_role / key, folder / "after" / key, folder / "reference" / key]
        rows = score(build, paths)
        data = summarize(rows)
        for route in ROUTES:
            for phase in ("still", "held"):
                valid &= data[route][phase]["after"]["changed"] == 0
            valid &= data[route]["held"]["after"]["first_changed"] == 0
            for phase, fields in CHECKS.items():
                a, b = (data[route][phase][side] for side in ("before", "after"))
                if phase != "settle":
                    valid &= b["changed"] == SEGMENTS[phase] - 1 and b["first_changed"] == 1
                    # Fewer moderate errors can hide more severe trails or more on flat surfaces.
                    flags = [name for k, name in EDGE_CHECKS.items() if b[k] > a[k]]
                    data[route][phase]["edge_warnings"] = flags
                    edge_increases += bool(flags)
                higher = [k for k in fields if b[k] > a[k]]
                if higher:
                    warnings.append(f"{key} {route} {phase} increased {', '.join(higher)}")
        passed &= valid
        name = PRESETS[scene]["name"]
        if PRESETS[scene]["views"] > 1:
            parts = re.split(r"\s{2,}", header)
            if len(parts) < 2:
                raise ValueError(f"Missing camera name at {key}")
            name += " / " + parts[1]
        all_rows.extend(dict(scene=scene, view=view, **r) for r in rows)
        urls = [quote(Path(os.path.relpath(path, folder)).as_posix(), safe="/") for path in paths]
        views.append(dict(name=name, key=key, dirs=urls, values=data, valid=valid,
                          width=int(rows[0]["width"]), height=int(rows[0]["height"])))
    with (folder / "measurements.csv").open("w", newline="", encoding="utf-8") as f:
        writer = csv.DictWriter(f, fieldnames=list(all_rows[0]))
        writer.writeheader()
        writer.writerows(all_rows)
    payload = json.dumps(dict(views=views, label=label, checks=CHECKS), allow_nan=False,
                         separators=(",", ":")).replace("<", r"\u003c")
    html = TEMPLATE.read_text(encoding="utf-8").replace("/*REPLAY_DATA*/", payload)
    page = folder / "review.html"
    page.write_text(html, encoding="utf-8")
    print(f"{page}  ({len(views)} views, {len(warnings)} motion or stop comparisons above strict limits)")
    if edge_increases:
        print(f"Inspect persistent edge errors in {edge_increases} motion clips (advisory). "
              "A dot in the camera table marks a higher count on any edge check.")
    for warning in warnings:
        print(warning)
    if not passed or (strict and warnings):
        raise RuntimeError("Stability check failed. Inspect review.html and measurements.csv.")


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--bin", type=Path, required=True, help="Built render_bench and temporal_score")
    p.add_argument("--output", type=Path, required=True, help="Capture and report directory")
    p.add_argument("--scene", nargs="+", choices=PRESETS, default=list(PRESETS))
    mode = p.add_mutually_exclusive_group()
    mode.add_argument("--capture", action="store_true", help="Render into a new directory first")
    mode.add_argument("--check-modes", action="store_true",
                      help="Check conventional textures, one frame in flight, 75%% scale and "
                           "animated lights in a fresh directory without saving images")
    p.add_argument("--baseline", type=Path, help="Use the after frames of a previous suite")
    p.add_argument("--label", help="Name of the earlier build")
    p.add_argument("--strict", action="store_true",
                   help="Fail on increased brightness or RGB jumps in motion, higher motion RMS, "
                        "or more brightness jumps while stopping")
    args = p.parse_args()
    folder, build = args.output.resolve(), args.bin.resolve()
    baseline = args.baseline.resolve() if args.baseline else None
    scenes = list(dict.fromkeys(args.scene))
    if args.check_modes:
        if baseline or args.label or args.strict:
            p.error("--check-modes does not compare against a baseline")
        check_modes(folder, build, scenes)
        return
    if baseline:
        if baseline == folder:
            p.error("Choose a different recording as the baseline")
        for _, _, key in cases(scenes):
            if not (baseline / "after" / key).is_dir():
                p.error(f"Missing baseline for {key}")
    label = args.label or (baseline.name if baseline else "Spatial AA" if args.capture else "Before")
    if args.capture:
        capture(folder, build, scenes, baseline)
    review(folder, build, scenes, baseline, label, args.strict)


if __name__ == "__main__":
    try:
        main()
    except (ValueError, RuntimeError, OSError, subprocess.CalledProcessError) as error:
        sys.exit(str(error))
