"""Check live traversal, replay, raw exports and the self-contained review file."""
import base64
import csv
import gzip
import json
import math
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

exe = Path(sys.argv[1]).resolve()
review = Path(__file__).resolve().parents[1] / "tools" / "probe_ray_review.py"


def capture(root, *flags, expected=0):
    result = subprocess.run([exe, "room", "--size", "96x96", "--probe-resolution", "5",
                             "--seed", "156", "--threads", "2", *flags], cwd=root,
                            text=True, capture_output=True, timeout=25)
    if expected == 0 and result.returncode == 77:
        assert "ray queries unavailable" in result.stderr
        sys.exit(77)
    assert result.returncode == expected, (result.stdout, result.stderr)
    assert not any(t in result.stderr for t in ("VUID-", "SYNC-HAZARD", "[vulkan error]")), result.stderr


def rows(file):
    with file.open(encoding="utf-8", newline="") as stream:
        return list(csv.DictReader(stream))


def check(folder):
    stats = {r["metric"]: json.loads(r["value"]) for r in rows(folder / "ray-comparison.csv")}
    n = 5**3 * 64
    assert stats["rays"] == n and stats["probes"] == n // 64
    assert stats["meshes"] == 3 and stats["instances"] == 10
    assert stats["hit_miss"] == stats["direction_errors"] == 0
    assert 0 < stats["gpu_hits"] == stats["cpu_hits"] < n
    assert stats["reconstruction_max"] < 1e-4
    draws = rows(folder / "ray-draws.csv")
    assert len(draws) == stats["instances"]
    raw = [(folder / f"{side}-rays.bin").read_bytes() for side in ("gpu", "cpu")]
    directions = (folder / "directions.bin").read_bytes()
    assert len(directions) == 12 * n and all(len(x) == 48 * n for x in raw)
    hits = struct.Struct("<ffffIIIIffII")
    for i, d in enumerate(struct.iter_unpack("<fff", directions)):
        assert abs(sum(x*x for x in d) - 1) < 1e-5
        for block in raw:
            h = hits.unpack_from(block, i * 48)
            assert math.isfinite(h[3])
            if h[3] < 0:
                assert h[3] == -1 and h[4] == h[5] == 0xffffffff
                continue
            draw = draws[h[4]]
            assert h[5] < int(draw["triangles"])
            assert h[6] == int(draw["object"]) and h[7] == int(draw["material"])
            assert h[10] in (0, 1) and h[11] == int(draw["mask"])
            assert sum(a*b for a, b in zip(h[:3], d)) <= 1e-5
    errors = rows(folder / "ray-errors.csv")
    assert len(errors) == stats["different"]
    flags = bytearray(n)
    for row in errors:
        flags[int(row["probe"]) * 64 + int(row["lane"])] = int(row["flags"])
    return raw, directions, flags


with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary)
    first, second = root / "first frame", root / "rotated"
    capture(root, "--probe-rays", "--probes", expected=1)
    capture(root, "--probe-rays", "--probe-frames", "2", "--output", first)
    capture(root, "--probe-rays", "--output", first, expected=1)
    capture(root, "--ray-pass", "1", "--ray-decode-alpha", "--output", second)
    assert "--ray-decode-alpha" in (second / "run.txt").read_text(encoding="utf-8")
    gpu_cpu, directions, errors = check(first)
    assert check(second)[1] != directions
    timing = rows(first / "ray-timing.csv")
    assert len(timing) == 27 and timing[0]["phase"] == "first"
    for row in timing[-2:]:
        assert row["phase"] == "steady" and float(row["trace_ms"]) >= 0
        assert all(float(row[key]) == 0 for key in ("build_ms", "copy_ms", "upload_bytes"))
    page = root / "rays.html"
    command = [sys.executable, "-B", review, first, second, "--output", page]
    subprocess.run(command, check=True, cwd=root)
    html = page.read_text(encoding="utf-8")
    assert "/*RAY_RUNS*/" not in html and "<!--RAY_PAYLOADS-->" not in html
    blocks = re.findall(r'<script id="capture\d+" type="application/octet-stream">([^<]+)</script>', html)
    assert len(blocks) == 2
    packed = gzip.decompress(base64.b64decode(blocks[0], validate=True))
    gpu, cpu = gpu_cpu
    end = len(gpu)
    assert packed[:end] == gpu
    assert bytes(a ^ b for a, b in zip(gpu, packed[end:2*end])) == cpu
    assert packed[2*end:] == directions + errors
    # Reject accidental overwrites and incomplete captures.
    assert subprocess.run(command, cwd=root, capture_output=True).returncode != 0
    (first / "directions.bin").write_bytes(b"")
    command[-1] = root / "truncated.html"
    assert subprocess.run(command, cwd=root, capture_output=True).returncode != 0
    assert not command[-1].exists()
