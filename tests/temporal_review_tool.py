"""Exercise the native PNG scorer and the offline report without a window or benchmark assets."""
import csv
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

TOOLS = Path(__file__).resolve().parents[1] / "tools"
BUILD = Path(sys.argv[1]).resolve().parent
WIDTH, HEIGHT = 32, 16


def require(condition, message):
    if not condition:
        raise AssertionError(message)


def chunk(tag, data):
    return (struct.pack(">I", len(data)) + tag + data
            + struct.pack(">I", zlib.crc32(tag + data)))


def frame(pose, blink=False, width=WIDTH, trail=None, tinted=False, trail_value=128):
    # A 200-level highlight travels one pixel per step. A perfect reconstruction
    # has zero change in signed error, despite large changes in the image.
    pixels = bytearray(width * HEIGHT)
    pixels[9 * width + 3 + pose] = 200
    if blink:
        pixels[3 * width + 3] = 128
        pixels[3 * width + 4] = 24  # Exactly on the threshold.
        pixels[width + 1] = 255     # Outside the measured area.
    if trail is not None:
        pixels[9 * width + trail] = trail_value
    rgb = bytearray(v for y in pixels for v in (y, y, y))
    if tinted:
        start = 3 * (9 * width + 3 + pose)
        rgb[start:start+3] = bytes((160, 200, 240))  # Same brightness as the moving white dot.
    stride = 3 * width
    rows = b"".join(b"\0" + rgb[i:i+stride] for i in range(0, len(rgb), stride))
    info = struct.pack(">2I5B", width, HEIGHT, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", info) + chunk(b"IDAT", zlib.compress(rows))
            + chunk(b"IEND", b""))


def prepare(folder):
    (folder / "logs").mkdir()
    for role in ("before", "after", "reference"):
        base = folder / role / "uv-1"
        base.mkdir(parents=True)
        lines = ["View 1/1   Bounds   eye 1 2 3", "Environment analytic", "Fine step 0.004"]
        if role == "reference":
            lines.append("Reference complete, 50 poses at 64 samples per pixel")
        else:
            lines.append("Resolved RGB changed on 0/44 fixed transitions and 48/48 moving transitions")
        (folder / "logs" / (role + "-uv-1.log")).write_text(
            "\n".join(lines), encoding="utf-16" if role == "before" else "utf-8")
        for route in ("frame", "controls"):
            for i in range(25 if role == "reference" else 72):
                pose = i if role == "reference" else min(24, max(0, i - 15))
                data = frame(pose, role == "before" and i % 2)
                (base / f"{route}-{i}.png").write_bytes(data)


def run(folder, *args, error=None):
    result = subprocess.run([sys.executable, "-B", TOOLS / "temporal_review.py",
                             "--bin", BUILD, "--output", folder, "--scene", "uv", *args],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    if error is None:
        require(not result.returncode, result.stdout)
    else:
        require(result.returncode != 0 and error in result.stdout, result.stdout)


def verify(folder):
    prepare(folder)
    label = "prior</script>"
    run(folder, "--strict", "--label", label)
    html = (folder / "review.html").read_text(encoding="utf-8")
    require(label not in html, "Unsafe build label")
    payload = json.loads(html.split("const report = ")[1].split(";\n")[0])
    require(payload["label"] == label and payload["views"][0]["valid"], "Missing replay data")
    with (folder / "measurements.csv").open(encoding="utf-8", newline="") as f:
        rows = list(csv.DictReader(f))
    require(len(rows) == 20, "Missing route, action or build")
    for row in rows:
        count = int(row["pairs"])
        samples = {"turn": 12, "travel": 13}.get(row["segment"], 0)
        require(int(row["edge_samples"]) == samples and not int(row["edge24"]), row)
        if row["build"] == "before":
            for metric in ("rgb24", "rgb96"):
                require(int(row[metric]) == (12 if samples else 0), row)
            for metric in ("over24", "over96", "changed"):
                require(int(row[metric]) == count, row)
            require(int(row["first_over24"]) == int(row["segment"] != "still"), row)
            require(float(row["peak"]) == 128, row)
        else:
            for metric in ("over24", "over96", "first_over24", "flicker_rms", "rmse"):
                require(float(row[metric]) == 0, row)
            moving = row["segment"] in ("turn", "travel")
            require(int(row["changed"]) == (count if moving else 0), row)
            require(int(row["first_changed"]) == int(moving), row)
            require(float(row["gradient_ratio"]) == 1, row)

    update = folder / "after" / "uv-1" / "controls-16.png"
    update.write_bytes(frame(0))
    run(folder, error="Stability check failed")  # Frozen first turn, despite the log.
    update.write_bytes(frame(1))
    # Reverse the motion while preserving frame changes to test the strict check.
    for i in range(16, 28):
        (update.parent / f"controls-{i}.png").write_bytes(frame(28-i, i % 2))
    run(folder)
    run(folder, "--strict", error="Stability check failed")
    for i in range(16, 28):
        (update.parent / f"controls-{i}.png").write_bytes(frame(i-15))
    update.write_bytes(frame(1, width=WIDTH + 1))
    run(folder, error="Image dimensions changed")
    update.write_bytes(frame(1))
    run(folder, "--strict", "--baseline", folder, error="different recording")
    baseline = folder / "prior build"
    for name in ("after", "logs"):
        shutil.copytree(folder / name, baseline / name)
    run(folder, "--strict", "--baseline", baseline)
    require("prior%20build/after/uv-1" in (folder / "review.html").read_text(encoding="utf-8"),
            "Broken baseline links")
    # A red/blue change with no brightness jump must still be detected.
    tint = update.parent / "controls-17.png"
    tint.write_bytes(frame(2, tinted=True))
    run(folder, "--strict", "--baseline", baseline, error="increased rgb24")
    tint.write_bytes(frame(2))
    # Track one trail across the turn-to-move boundary and a second from
    # the last movement into the stop. Assign each to the initiating step.
    for i in (26, 27, 28, 39, 40, 41):
        pose = min(i - 15, 24)
        (update.parent / f"controls-{i}.png").write_bytes(frame(pose, trail=13 if i < 39 else 26))
    run(folder)
    with (folder / "measurements.csv").open(encoding="utf-8", newline="") as f:
        for row in csv.DictReader(f):
            hit = row["build"] == "after" and row["path"] == "controls" and int(row["edge_samples"])
            for key in ("edge24", "edge48"):
                require(int(row[key]) == bool(hit), row)
            if hit:
                require(float(row["edge_peak"]) == 128, row)
                turn = row["segment"] == "turn"
                require(int(row["edge_peak_frame"]) == (26 if turn else 39), row)
                require(int(row["edge_peak_x"]) == (13 if turn else 26), row)
            for key in ("edge24_moving", "edge24_flat"):
                require(int(row[key]) == bool(hit and row["segment"] == "turn"), row)
    # The count above 24 is unchanged, but a trail has become more severe.
    for i in (39, 40, 41):
        (baseline / "after" / "uv-1" / f"controls-{i}.png").write_bytes(
            frame(24, trail=26, trail_value=36))
    run(folder, "--baseline", baseline)
    html = (folder / "review.html").read_text(encoding="utf-8")
    payload = json.loads(html.split("const report = ")[1].split(";\n")[0])
    checks = payload["views"][0]["values"]
    require(checks["controls"]["travel"]["edge_warnings"] == ["above 48"], checks)
    require(checks["frame"]["travel"]["edge_warnings"] == [], checks)
    for i in (26, 27, 28, 39, 40, 41):
        clean = frame(min(i - 15, 24))
        (update.parent / f"controls-{i}.png").write_bytes(clean)
        (baseline / "after" / "uv-1" / f"controls-{i}.png").write_bytes(clean)
    # A single flash at the start of motion is absent from all the
    # within-segment deltas. A change on entering the hold is also invalid.
    for i in range(16, 40):
        (update.parent / f"controls-{i}.png").write_bytes(frame(i-15, True))
    run(folder, "--strict", "--baseline", baseline, error="first_over24")
    for i in range(16, 40):
        (update.parent / f"controls-{i}.png").write_bytes(frame(i-15))
    # A single flash after the last moving frame should also fail.
    stop = update.parent / "controls-40.png"
    stop.write_bytes(frame(24, True))
    run(folder, "--strict", "--baseline", baseline, error="settle increased")
    stop.write_bytes(frame(24))
    last = update.parent / "controls-63.png"
    last.write_bytes(frame(24, True))
    run(folder, error="Stability check failed")
    last.write_bytes(frame(24))
    run(folder, "--capture", error="already exists")
    path = folder / "logs" / "reference-uv-1.log"
    log = path.read_text(encoding="utf-8")
    for before, after, error in (("eye 1", "eye 5", "Camera or lighting mismatch"),
                                 ("0.004", "0.001", "Motion mismatch"),
                                 ("50 poses", "49 poses", "Incomplete reference"),
                                 ("analytic", "SYNC-HAZARD", "Validation failure")):
        path.write_text(log.replace(before, after), encoding="utf-8")
        run(folder, error=error)
    path.write_text(log, encoding="utf-8")
    update.unlink()
    run(folder, error="Missing or invalid frame")


with tempfile.TemporaryDirectory() as tmp:
    verify(Path(tmp))
