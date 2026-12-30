"""Exercise reference HDR export, deterministic sampling and the optional Vulkan report."""
from pathlib import Path
import base64
import csv
import math
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from path_review import inspect, pfm


exe = Path(sys.argv[1]).resolve()
review = Path(__file__).resolve().parents[1] / "tools" / "path_review.py"


def run(cwd, *args, ok=True):
    p = subprocess.run([exe, *args], cwd=cwd, text=True, capture_output=True, timeout=45)
    assert (p.returncode == 0) == ok, (args, p.returncode, p.stdout, p.stderr)
    if ok:
        assert not any(x in p.stderr for x in ("VUID-", "SYNC-HAZARD", "[vulkan error]")), p.stderr
    else:
        assert p.returncode == 1 and "path_trace:" in p.stderr, (p.returncode, p.stderr)
    return p.stdout


def compare(root):
    output = root / "comparison with spaces"
    run(root, "bounce", "--compare", "--size", "96x64", "--samples", "16", "--batch", "5",
        "--threads", "2", "--checkpoints", "--grid", "2", "--output", output)
    target = root / "review.html"
    data = inspect(output, target)
    assert data["samples"] == 16 and data["grid"] == 2
    assert data["width"] == 96 and data["height"] == 64
    assert not data["hdr"] and len(base64.b64decode(data["channels"]["direct"])) == 96*64*4
    full = inspect(output, target, hdr=True)
    assert full["exposure"] == 1 and full["metrics"] == data["metrics"]
    for stem in ("reference", "vulkan-ambient", "sample-4"):
        raw = base64.b64decode(full["channels"][stem])
        assert len(raw) == 96*64*12
        assert raw == (output / f"{stem}.pfm").read_bytes().split(b"\n", 3)[3]
    assert data["energy"]["indirect"] > 0 and data["energy"]["environment"] == 0
    assert data["metrics"]["sky_and_bounce"]["vulkan_luminance"] == 0
    assert data["metrics"]["direct"]["mae_rgb"] < .04
    assert [step["spp"] for step in data["stages"]] == [1, 4]
    probe = root / "independent"
    run(root, "bounce", "--size", "96x64", "--samples", "8", "--seed", "9",
        "--checkpoints", "--grid", "2", "--output", probe)
    independent = inspect(output, target, hdr=True, independent=probe)
    assert [s["spp"] for s in independent["stages"]] == [1, 4, 8]
    assert independent["stages"][-1]["preview"] == "independent/reference.png"
    assert independent["channels"]["sample-8"] == base64.b64encode(
        (probe / "reference.pfm").read_bytes().split(b"\n", 3)[3]).decode()
    mismatch = root / "mismatch"
    run(root, "bounce", "--size", "96x64", "--samples", "8", "--seed", "9",
        "--bounces", "2", "--grid", "2", "--output", mismatch)
    for invalid in (output, mismatch):
        try:
            inspect(output, target, independent=invalid)
        except ValueError as error:
            assert "different seed" in str(error) or "must match" in str(error)
        else:
            raise AssertionError("Invalid convergence comparison was accepted")
    subprocess.run([sys.executable, "-B", review, output, "--hdr", "--independent",
                    output, probe, "--output", target], check=True)
    page = target.read_text(encoding="utf-8")
    assert "/*RENDER_DATA*/" not in page and "comparison%20with%20spaces/" in page
    # The captured mask is in the same coordinates and resolution as the film.
    _, mask = pfm(output / "comparison-mask.pfm", (96, 64))
    assert set(mask) <= {0.0, 1.0} and sum(mask) / 3 == data["metrics"]["beauty"]["opaque_pixels"]


def offline(root):
    args = ["room", "--size", "39x25", "--bounces", "2", "--samples", "16",
            "--seed", "42", "--checkpoints", "--grid", "2"]
    first, second = root / "first", root / "second"
    run(root, *args, "--batch", "3", "--threads", "1", "--output", first)
    run(root, *args, "--threads", "3", "--batch", "16", "--exposure", "2", "--output", second)
    for name in ("reference", "direct", "environment", "indirect", "sample-1", "sample-4"):
        assert (first / f"{name}.pfm").read_bytes() == (second / f"{name}.pfm").read_bytes()
    if (first / "reference.png").exists():
        assert (first / "reference.png").read_bytes() != (second / "reference.png").read_bytes()
    layers = [pfm(first / f"{name}.pfm", (39, 25))[1]
              for name in ("reference", "direct", "environment", "indirect")]
    assert max(layers[0]) > 1 and min(layers[0]) >= 0
    assert max(layers[2]) == 0 and max(layers[3]) > 0
    assert all(math.isclose(a, b + c + d, rel_tol=1e-6) for a, b, c, d in zip(*layers))
    with (first / "progress.csv").open() as f:
        steps = [int(row["spp"]) for row in csv.DictReader(f)]
    assert steps == sorted(set(steps)) and steps[-1] == 16
    zero = root / "direct"
    run(root, "room", "--size", "23x19", "--samples", "6", "--bounces", "0", "--output", zero)
    assert max(pfm(zero / "indirect.pfm")[1]) == 0
    saved = (first / "reference.pfm").read_bytes()
    for flags in (["--samples", "0"], ["--size", "x5"], ["--size", "12x8193"],
                  ["--view", "2"], ["--exposure", "nan"], ["--exposure", "0"],
                  ["--bounces", "65"], ["--threads", "257"], ["--batch", "0"],
                  ["--seed", "-1"], ["--grid", "3"], ["--grid", "2", "--samples", "3"],
                  ["--output", first], ["--output", ""], ["--unknown"], ["--studio"]):
        run(root, "room", *flags, ok=False)
    assert (first / "reference.pfm").read_bytes() == saved
    assert not (root / "build").exists()


with tempfile.TemporaryDirectory() as work:
    (compare if "--compare" in sys.argv else offline)(Path(work))
