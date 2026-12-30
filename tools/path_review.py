"""Generate an offline HDR comparison viewer from path_trace --compare outputs."""
from __future__ import annotations

import argparse
import base64
from array import array
import csv
import json
import math
import os
from pathlib import Path
import re
import struct
import sys
from urllib.parse import quote


def pfm(path: Path, expected=None):
    """Read the linear RGB triples in file order. The viewer converts the bottom-up rows for its pixel meter."""
    with path.open("rb") as stream:
        if stream.readline().strip() != b"PF":
            raise ValueError(f"Expected an RGB PFM: {path}")
        size = tuple(map(int, stream.readline().split()))
        if len(size) != 2 or min(size) < 1 or max(size) > 8192 or (expected and size != expected):
            raise ValueError(f"Unexpected dimensions {size} in {path}")
        scale = float(stream.readline())
        if abs(scale) != 1:
            raise ValueError(f"Unknown PFM scale in {path}")
        values = array("f")
        count = 3 * size[0] * size[1]
        if path.stat().st_size - stream.tell() != count * 4:
            raise ValueError(f"Incomplete or extra pixel data in {path}")
        values.fromfile(stream, count)
        if (scale < 0) != (sys.byteorder == "little"):
            values.byteswap()
        if not all(map(math.isfinite, values)):
            raise ValueError(f"Nonfinite pixels in {path}")
    return size, values


def read_csv(path):
    with path.open(newline="", encoding="utf-8") as stream:
        return list(csv.DictReader(stream))


def encode(values):
    """Embed little-endian floats so local pages can read HDR without a server."""
    if sys.byteorder != "little":
        values = array("f", values)
        values.byteswap()
    return base64.b64encode(values).decode("ascii")


def run_info(directory):
    info = (directory / "run.txt").read_text(encoding="utf-8").splitlines()
    if len(info) < 6 or not info[-1].startswith("Completed in "):
        raise ValueError(f"The render in {directory} is incomplete")
    final = read_csv(directory / "progress.csv")[-1]
    if int(final["spp"]) != int(re.search(r" --samples (\d+)", info[1])[1]):
        raise ValueError(f"Sample count mismatch in {directory}")
    return info, final


def compatible_settings(info):
    # Paths may contain option-like text. Only normalize the options following the scene.
    scene, options = info[1].rsplit('" --view ', 1)
    options = re.sub(r" --(?:samples|seed|batch|threads) \d+", "", options)
    options = re.sub(r" --(?:checkpoints|no-validation|compare)\b", "", options)
    return scene, options, info[2:5]  # camera and scene counts


def inspect(directory: Path, output: Path, hdr=False, independent=None):
    info, final = run_info(directory)
    invocation = info[1]
    name = invocation.split('" --view ', 1)[0].split('"', 1)[-1]
    name = Path(name.replace("\\\\", "/")).stem
    label = {"room": "Area light", "bounce": "Point light",
             "helmet": "FlightHelmet"}.get(name, name.capitalize())
    samples = int(final["spp"])
    grid = re.search(r" --grid (\d+)", invocation)
    grid = int(grid[1]) if grid else 1
    if grid not in (1, 2, 4, 8) or not samples or samples % (grid * grid):
        raise ValueError(f"Incomplete sample grid in {directory}")
    size, reference = pfm(directory / "reference.pfm")
    metrics = {r["layer"]: {k: float(v) for k, v in r.items() if k != "layer"}
               for r in read_csv(directory / "comparison.csv")}
    if set(metrics) != {"beauty", "direct", "sky_and_bounce", "unoccluded_sky"}:
        raise ValueError(f"Missing lighting comparisons in {directory}")
    _, mask = pfm(directory / "comparison-mask.pfm", size)
    visible = [i for i in range(0, len(mask), 3) if mask[i] == 1]
    if not visible or any(len(visible) != row["opaque_pixels"] for row in metrics.values()):
        raise ValueError(f"Coverage mismatch in {directory}")

    def preview(stem, folder=directory):
        file = folder / (stem + ".png")
        with file.open("rb") as stream:
            header = stream.read(24)
        if header[:8] != b"\x89PNG\r\n\x1a\n" or struct.unpack(">II", header[16:]) != size:
            raise ValueError(f"Unexpected preview size in {file}")

    def mean(stem):
        _, data = pfm(directory / (stem + ".pfm"), size)
        return sum(.2126 * data[i] + .7152 * data[i + 1] + .0722 * data[i + 2]
                   for i in visible) / len(visible)

    images = ("reference", "direct", "indirect", "environment", "vulkan",
              "vulkan-direct", "vulkan-ambient", "traced-ambient", "unoccluded-sky",
              "error", "ambient-error")
    for image in (*images, "comparison-mask"):
        preview(image)
    energy = {key: mean(key) for key in ("direct", "environment", "indirect")}
    if not math.isclose(sum(energy.values()), metrics["beauty"]["reference_luminance"],
                        rel_tol=1e-5, abs_tol=1e-7):
        raise ValueError(f"Layer sum mismatch in {directory}")
    # A compact review needs only the luminance meter. Exposure compensation
    # needs all three original channels, including values above display white.
    def channel(stem):
        data = reference if stem == "reference" else pfm(directory / (stem + ".pfm"), size)[1]
        if hdr:
            return encode(data)
        return encode(array("f", (.2126*r + .7152*g + .0722*b
                                  for r, g, b in zip(data[::3], data[1::3], data[2::3]))))

    meter = ("reference", "direct", "environment", "indirect", "vulkan", "unoccluded-sky")
    channels = {key: channel(key) for key in (images if hdr else meter)}
    stages = []
    probe = None
    source = independent or directory
    limit = samples
    if independent:
        other, last = run_info(source)
        probe = other[1]
        limit = int(last["spp"])
        if compatible_settings(other) != compatible_settings(info):
            raise ValueError("The independent run must match the scene, camera and render settings")
        if re.search(r" --seed (\d+)", probe)[1] == re.search(r" --seed (\d+)", invocation)[1]:
            raise ValueError("Choose a different seed for the independent run")
        if not 0 < limit < samples or limit % (grid * grid):
            raise ValueError("Use fewer samples and complete grids for the independent run")
    checkpoints = sorted((int(f.stem[7:]), f) for f in source.glob("sample-*.pfm"))
    if any(not 0 < n < limit for n, _ in checkpoints):
        raise ValueError(f"Invalid sample checkpoint in {source}")
    if independent:
        checkpoints.append((limit, source / "reference.pfm"))
    for spp, sample in checkpoints:
        preview(sample.stem, source)
        _, values = pfm(sample, size)
        if hdr:
            channels[f"sample-{spp}"] = encode(values)
        error = math.sqrt(sum((a - b) ** 2 for a, b in zip(values, reference)) / len(reference))
        url = Path(os.path.relpath(sample.with_suffix(".png"), output.parent)).as_posix()
        stages.append(dict(spp=spp, error=error, preview=quote(url, safe="/")))
    exposure = float(re.search(r" --exposure (\S+)", invocation)[1])
    if not math.isfinite(exposure) or exposure <= 0:
        raise ValueError(f"Invalid display exposure in {directory}")
    trace = float(final["trace_seconds"])
    rays = int(final["rays"]) + int(final["shadow_rays"])
    prefix = quote(Path(os.path.relpath(directory, output.parent)).as_posix(), safe="/")
    return dict(label=label, path=prefix + "/", width=size[0], height=size[1],
                samples=samples, grid=grid, bounces=int(re.search(r" --bounces (\d+)", invocation)[1]),
                seconds=trace, rays=rays, stages=stages, metrics=metrics, energy=energy,
                hdr=hdr, channels=channels, exposure=exposure,
                command=invocation, probe=probe, notes=[s[6:] for s in info if s.startswith("Note: ")])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+", type=Path, help="completed comparison directories")
    parser.add_argument("--output", required=True, type=Path, help="a new local HTML file")
    parser.add_argument("--hdr", action="store_true",
                        help="embed linear RGB for interactive exposure (16 bytes per pixel per image)")
    parser.add_argument("--independent", action="append", type=Path, nargs=2, default=[],
                        metavar=("REFERENCE", "PROBE"),
                        help="compare a second seed's checkpoints against this reference run")
    args = parser.parse_args()
    output = args.output.resolve()
    if output.suffix.lower() != ".html" or output.exists():
        parser.error("Choose a new .html file")
    runs = [path.resolve() for path in args.runs]
    probes = {}
    for ref, check in args.independent:
        if ref.resolve() not in runs or ref.resolve() in probes:
            parser.error("Choose one independent run per listed reference")
        probes[ref.resolve()] = check.resolve()
    results = [inspect(path, output, args.hdr, probes.get(path)) for path in runs]
    for run in results:
        if run["probe"]:
            print(run["label"], "independent RGB RMSE",
                  ", ".join(f"{s['spp']} spp {s['error']:.6g}" for s in run["stages"]))
    template = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
    before, after = template.split("/*RENDER_DATA*/[]")
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("x", encoding="utf-8") as out:
        out.write(before)
        for chunk in json.JSONEncoder(allow_nan=False, separators=(",", ":")).iterencode(results):
            out.write(chunk.replace("<", "\\u003c"))
        out.write(after)
    print(f"Saved {len(results)} comparisons to {output}")


if __name__ == "__main__":
    main()
