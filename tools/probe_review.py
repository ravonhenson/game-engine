"""Build an offline comparison of real-time probe lighting and the CPU reference."""
from __future__ import annotations

import argparse
import json
import math
import os
from pathlib import Path
import re
import struct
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


def inspect(directory: Path, output: Path, hdr=False):
    info, final = run_info(directory)
    scene = Path(info[1].rsplit('" --view ', 1)[0].split('"', 1)[1].replace("\\\\", "/")).stem
    summary = next((line for line in info if line.startswith("Probes ")), "")
    fields = summary.split()
    if not fields:
        raise ValueError(f"Run path_trace with --probes first for {directory}")
    w, h = map(int, re.search(r" --size (\d+)x(\d+)", info[1]).groups())
    grid = int(re.search(r" --grid (\d+)", info[1])[1])
    exposure = float(re.search(r" --exposure (\S+)", info[1])[1])
    rows = read_csv(directory / "probe-comparison.csv")
    metrics = {row["layer"]: values(row) for row in rows}
    if set(metrics) != {f"{name}_{side}" for name in TERMS for side in ("off", "on")}:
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
        for side in ("off", "on", "reference"):
            stem = f"probe-{side}-{term}"
            if term == "beauty" and side != "on":
                stem = "vulkan" if side == "off" else "reference"
            image(f"{term}_{side}", stem)
    for side in ("off", "on"):
        image("error_" + side, "probe-error-" + side)
        for style in ("toon", "zine"):
            image(f"{style}_{side}", f"probe-{style}-{side}", display=True)
    image("coverage", "probe-coverage")
    return {"label": LABELS.get(scene, scene), "width": w, "height": h, "grid": grid,
            "spp": int(final["spp"]), "exposure": exposure, "metrics": metrics, "coverage": coverage,
            "volume": fields[1], "spacing": float(fields[fields.index("spacing")+1]),
            "passes": int(fields[fields.index("passes")+1]), "bytes": int(fields[fields.index("bytes")+1]),
            "seconds": float(fields[fields.index("fill")+1]), "images": images}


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
