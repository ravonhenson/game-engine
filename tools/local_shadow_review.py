"""Render and review the local light shadow study. Uses only the standard library."""
from __future__ import annotations

import argparse
import base64
import csv
import json
import math
from pathlib import Path
import shlex
import subprocess
import sys

from path_review import pfm, read_csv, run_info


ROOT = Path(__file__).resolve().parents[1]
# Match the stage six camera, seed and primary-ray grid. Delta lights
# require only one ray per subpixel in this direct-light comparison.
SCENES = (
    ("bounce", "352x352", 1, "0.105", 2048),
    ("interior", "384x216", 4, "0.08", 512),
)


def cases():
    for scene, size, grid, radius, count in SCENES:
        for finite in (False, True):
            key = scene + ("-sphere" if finite else "-point")
            settings = (scene, size, grid, radius if finite else "0", count if finite else grid**2)
            yield key, settings, ("off", "hard", "soft" if finite else "pcf")


def run(exe, *args):
    command = [str(exe), *map(str, args)]
    print(subprocess.list2cmdline(command), flush=True)
    result = subprocess.run(command, cwd=ROOT, text=True, errors="replace", capture_output=True)
    if result.returncode or any(message in result.stdout + result.stderr for message in
                                 ("VUID-", "SYNC-HAZARD", "[vulkan error]", "Validation Error")):
        sys.stderr.write(result.stdout + result.stderr)
        raise RuntimeError(f"Render or validation failure in {exe.name}")
    for line in result.stdout.splitlines():
        if "edge pixels" in line or line.startswith("Local atlas"):
            print(line, flush=True)


def capture(root, binaries):
    def exe(name):
        return binaries / (name + ".exe" if sys.platform == "win32" else name)

    root.mkdir(parents=True, exist_ok=False)
    run(exe("local_shadows_test"), root / "edges.csv")
    for key, config, modes in cases():
        scene, size, grid, radius, samples = config
        for mode in modes:
            dest = root / f"{key}-{mode}"
            run(exe("path_trace"), scene, "--compare", "--size", size, "--bounces", 0,
                "--grid", grid, "--seed", 156, "--samples", samples, "--threads", 12,
                "--source-radius", radius, "--local-shadows", mode, "--shadow-samples", 48,
                "--output", dest)
            print((dest / "shadow-comparison.csv").read_text().splitlines()[1], flush=True)


def png(file):
    data = file.read_bytes()
    if not data.startswith(b"\x89PNG\r\n\x1a\n"):
        raise ValueError(f"Invalid preview in {file}")
    return "data:image/png;base64," + base64.b64encode(data).decode("ascii")


def study(root, key, config, modes):
    scene, size, grid, radius, samples = config
    dims = tuple(map(int, size.split("x")))
    images, metrics = {}, {}
    for mode in modes:
        folder = root / f"{key}-{mode}"
        info, _ = run_info(folder)
        command = shlex.split(info[1])
        if command[1] != scene or "--compare" not in command:
            raise ValueError(f"Wrong scene or renderer in {folder}")
        for name, expected in (("view", 1), ("bounces", 0), ("samples", samples), ("seed", 156),
                               ("grid", grid), ("source-radius", radius), ("shadow-samples", 48)):
            value = float(command[command.index("--" + name) + 1])
            if not math.isclose(value, float(expected), rel_tol=1e-6):
                raise ValueError(f"Unexpected {name} in {folder}")
        if command[command.index("--local-shadows") + 1] != mode:
            raise ValueError(f"Wrong filter in {folder}")
        target = pfm(folder / "primary.pfm", dims)[1]
        mask = pfm(folder / "comparison-mask.pfm", dims)[1]
        if not images:
            reference, coverage, camera = target, mask, info[2]
            images["reference"] = png(folder / "primary.png")
        if reference != target or coverage != mask or camera != info[2]:
            raise ValueError(f"Mismatched reference or coverage in {folder}")
        row, = read_csv(folder / "shadow-comparison.csv")
        if row["layer"] != "primary":
            raise ValueError(f"Expected a matched primary-light comparison in {folder}")
        stats = {k: float(v) for k, v in row.items() if k != "layer"}
        gpu = pfm(folder / "vulkan-direct.pfm", dims)[1]
        errors = [abs(a - b) for a, b, keep in zip(gpu, reference, mask) if keep]
        if not errors or len(errors) != 3 * stats["opaque_pixels"]:
            raise ValueError(f"Opaque pixel count mismatch in {folder}")
        actual = {"mae_rgb": sum(errors) / len(errors), "max_abs": max(errors),
                  "rmse_rgb": math.sqrt(sum(e * e for e in errors) / len(errors))}
        for metric, value in actual.items():
            if not math.isclose(value, stats[metric], rel_tol=1e-6, abs_tol=1e-9):
                raise ValueError(f"Linear RGB {metric} mismatch in {folder}")
        images[mode] = png(folder / "vulkan-direct.png")
        images[mode + "Error"] = png(folder / "direct-error.png")
        metrics[mode] = stats
    return dict(key=key, scene=scene, size=size, grid=grid, radius=radius, samples=samples,
                modes=modes, images=images, metrics=metrics)


def edges(root):
    groups = {}
    for row in read_csv(root / "edges.csv"):
        group = groups.setdefault(row["case"], dict(light=row["light"], t=row["blocker_fraction"],
                                                    radius=row["radius"], source=row["source_radius"],
                                                    data=[]))
        point = [float(row[col]) for col in ("x", "gpu", "reference")]
        if not all(math.isfinite(v) for v in point) or not all(0 <= v <= 1.001 for v in point[1:]):
            raise ValueError(f"Invalid visibility in {row}")
        group["data"].append(point)
    if len(groups) != 7:
        raise ValueError("Missing shadow edge controls")
    for group in groups.values():
        data = group["data"]
        group["widths"] = [sum(.1 < point[i] < .9 for point in data) for i in (1, 2)]
        group["error"] = sum(abs(a - b) for _, a, b in data) / len(data)
    return list(groups.values())


def review(root):
    scenes = [study(root, *case) for case in cases()]
    data = json.dumps(dict(scenes=scenes, edges=edges(root)), allow_nan=False, separators=(",", ":"))
    with (root / "summary.csv").open("w", encoding="utf-8", newline="") as file:
        writer = csv.writer(file)
        writer.writerow(["scene", "source_radius", "mode", *scenes[0]["metrics"]["off"]])
        for item in scenes:
            for mode, metrics in item["metrics"].items():
                writer.writerow([item["scene"], item["radius"], mode, *metrics.values()])
    template = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
    output = root / "review.html"
    output.write_text(template.replace("/*STUDY_DATA*/", data), encoding="utf-8")
    print(f"Saved {output}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--bin", type=Path, default=Path("build/win"), help="Built engine tools and tests")
    output = parser.add_mutually_exclusive_group(required=True)
    output.add_argument("--output", type=Path, help="New output directory for the complete study")
    output.add_argument("--review", type=Path, help="Rebuild only the report from this study directory")
    args = parser.parse_args()
    if args.output:
        capture(args.output.resolve(), args.bin.resolve())
    review((args.output or args.review).resolve())
