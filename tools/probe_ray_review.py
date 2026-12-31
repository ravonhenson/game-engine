"""Package GPU probe hits and their exact CPU replay as an offline 3D inspector."""
from __future__ import annotations

import argparse
import base64
import gzip
import io
import json
import math
import os
from pathlib import Path
from statistics import median
from urllib.parse import quote

from path_review import read_csv

LABELS = {"room": "Panel room", "bounce": "Point light room", "sponza": "Sponza",
          "helmet": "Flight Helmet", "bistro": "Bistro", "interior": "Bistro interior"}
FIELDS = ("hit_miss", "distance", "object", "primitive", "material", "mask", "normal", "barycentric")
RECORDS = (("gpu-rays.bin", 48), ("cpu-rays.bin", 48), ("directions.bin", 12))


def inspect(root: Path, output: Path):
    lines = (root / "run.txt").read_text(encoding="utf-8").splitlines()
    if not lines or not lines[0].startswith('Scene "') or "--probe-rays" not in lines[-1]:
        raise ValueError(f"Run path_trace --probe-rays first for {root}")
    scene = Path(json.loads(lines[0][6:]).replace("\\", "/")).stem
    metrics = {r["metric"]: json.loads(r["value"]) for r in read_csv(root / "ray-comparison.csv")}
    shape = [metrics[k] for k in ("width", "height", "depth")]
    n = metrics["rays"]
    if (not all(math.isfinite(v) for v in metrics.values()) or metrics["spacing"] <= 0
            or min(shape) < 2 or math.prod(shape) != metrics["probes"] or n != metrics["probes"] * 64
            or not 0 <= metrics["gpu_hits"] <= n or not 0 <= metrics["cpu_hits"] <= n):
        raise ValueError(f"Invalid probe grid or ray metrics in {root}")
    for name, stride in RECORDS:
        if (root / name).stat().st_size != n * stride:
            raise ValueError(f"Incorrect byte count for {root / name}")
    draws = read_csv(root / "ray-draws.csv")
    if len(draws) != metrics["instances"] or any(int(r["draw"]) != i for i, r in enumerate(draws)):
        raise ValueError(f"Incomplete draw table in {root}")
    timing = read_csv(root / "ray-timing.csv")
    steady = sorted(float(r["trace_ms"]) for r in timing if r["phase"] == "steady")
    if not all(math.isfinite(x) and x >= 0 for x in steady):
        raise ValueError(f"Invalid timing in {root}")
    try:
        folder = quote(Path(os.path.relpath(root, output.parent)).as_posix())
    except ValueError:
        folder = root.as_uri()
    suffix = " · decoded alpha" if "--ray-decode-alpha" in lines[-1] else ""
    return dict(label=LABELS.get(scene, scene) + suffix, scene=scene, folder=folder, m=metrics,
                alpha=[r["alpha"] for r in draws], frames=len(steady),
                build=float(timing[0]["build_ms"]) if timing else None,
                median=median(steady) if steady else None,
                p95=steady[math.ceil(.95 * len(steady)) - 1] if steady else None)


def error_flags(root, metrics):
    flags = bytearray(metrics["rays"])
    counts = [0] * len(FIELDS)
    rows = read_csv(root / "ray-errors.csv")
    for row in rows:
        probe, lane, bits = (int(row[k]) for k in ("probe", "lane", "flags"))
        i = probe * 64 + lane
        if not (0 <= probe < metrics["probes"] and 0 <= lane < 64 and 0 < bits < 256) or flags[i]:
            raise ValueError(f"Invalid or repeated error record in {root}")
        flags[i] = bits
        for j in range(len(FIELDS)):
            counts[j] += (bits >> j) & 1
    if len(rows) != metrics["different"] or counts != [metrics[k] for k in FIELDS]:
        raise ValueError(f"Ray error counts do not match in {root}")
    return flags


def pack(root, flags):
    """Lossless. Store CPU words XORed with the corresponding GPU words for better compression."""
    result = io.BytesIO()
    chunk = 1 << 20
    with gzip.GzipFile(fileobj=result, mode="wb", compresslevel=3, mtime=0) as archive:
        with (root / "gpu-rays.bin").open("rb") as gpu, (root / "cpu-rays.bin").open("rb") as cpu:
            while block := gpu.read(chunk):
                archive.write(block)
            gpu.seek(0)
            while block := gpu.read(chunk):
                delta = int.from_bytes(block, "little") ^ int.from_bytes(cpu.read(chunk), "little")
                archive.write(delta.to_bytes(len(block), "little"))
        with (root / "directions.bin").open("rb") as directions:
            while block := directions.read(chunk):
                archive.write(block)
        archive.write(flags)
    return base64.b64encode(result.getbuffer()).decode("ascii")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("runs", nargs="+", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if output.suffix.lower() != ".html" or output.exists():
        parser.error("Choose a new .html file")
    roots = [p.resolve() for p in args.runs]
    runs = [inspect(root, output) for root in roots]
    flags = [error_flags(root, run["m"]) for root, run in zip(roots, runs)]
    labels = [r["label"] for r in runs]
    for r in runs:
        if labels.count(r["label"]) > 1:
            r["label"] += f' · {r["m"]["probes"]:,} probes · pass {r["m"]["pass"]}'
    template = Path(__file__).with_suffix(".html").read_text(encoding="utf-8")
    header, footer = template.split("<!--RAY_PAYLOADS-->")
    data = json.dumps(runs, allow_nan=False, separators=(",", ":")).replace("<", "\\u003c")
    output.parent.mkdir(parents=True, exist_ok=True)
    with output.open("x", encoding="utf-8") as page:
        page.write(header.replace("/*RAY_RUNS*/[]", data))
        for i, root in enumerate(roots):
            page.write(f'<script id="capture{i}" type="application/octet-stream">')
            page.write(pack(root, flags[i]))
            page.write("</script>\n")
        page.write(footer)
    print(f"Saved {len(runs)} probe ray comparisons to {output}")


if __name__ == "__main__":
    main()
