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
    shadow = root / "shadow comparison"
    run(root, "bounce", "--compare", "--size", "96x64", "--grid", "2", "--samples", "16",
        "--bounces", "2", "--threads", "2", "--local-shadows", "hard", "--output", shadow)
    with (shadow / "shadow-comparison.csv").open() as f:
        row, = csv.DictReader(f)
    assert row["layer"] == "primary" and int(row["opaque_pixels"]) > 1000
    assert float(row["mae_rgb"]) < data["metrics"]["direct"]["mae_rgb"] * .25
    assert (shadow / "primary.pfm").read_bytes() == (output / "direct.pfm").read_bytes()
    assert pfm(shadow / "direct-error.pfm", (96, 64))[1]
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


def probes(root):
    from probe_review import inspect as inspect_probes

    target = root / "lighting.html"
    outputs = []
    for scene in ("bounce", "room"):
        folder = root / f"{scene} lighting"
        outputs.append(folder)
        run(root, scene, "--size", "96x96", "--grid", "2", "--samples", "32", "--bounces", "5",
            "--probes", "--probe-resolution", "12", "--threads", "3", "--output", folder)
        data = inspect_probes(folder, target, hdr=True)
        assert data["volume"] == "12x12x12" and data["passes"] == 1
        assert data["bytes"] == 12**3 * 2912
        assert data["coverage"]["inside_fraction"] == 1
        metrics = data["metrics"]
        assert metrics["diffuse_on"]["mae_rgb"] < metrics["diffuse_off"]["mae_rgb"] * .6
        assert metrics["bounce_off"]["vulkan_luminance"] == 0
        assert metrics["bounce_on"]["vulkan_luminance"] > .025
        assert metrics["sky_on"]["vulkan_luminance"] == 0
        assert (metrics["emitters_on"]["vulkan_luminance"] > 0) == (scene == "room")
        assert (folder / "probe-off-primary.pfm").read_bytes() == (
            folder / "probe-on-primary.pfm").read_bytes()
        assert (folder / "probe-off-specular.pfm").read_bytes() == (
            folder / "probe-on-reflected-sky.pfm").read_bytes()
        assert data["reflections"]["surfaces"]["vulkan_luminance"] > 0
        for style in ("toon", "zine"):
            assert (folder / f"probe-{style}-off.png").read_bytes() != (
                folder / f"probe-{style}-on.png").read_bytes()
        # Neutral back wall on either side, away from direct light and colored materials.
        _, bounced = pfm(folder / "probe-on-bounce.pfm", (96, 96))
        def patch(x, channel):
            return sum(bounced[3*(y*96+i)+channel] for y in range(66, 71) for i in range(x-2, x+3))

        assert patch(27, 0) > patch(27, 1) and patch(69, 1) > patch(69, 0)
        assert len(base64.b64decode(data["images"]["diffuse_on"]["rgb"])) == 96*96*12
        assert "rgb" not in data["images"]["toon_on"]
    subprocess.run([sys.executable, "-B", review.with_name("probe_review.py"), *outputs,
                    "--output", target], check=True)
    html = target.read_text(encoding="utf-8")
    assert "/*PROBE_DATA*/" not in html and "bounce%20lighting/probe-on-diffuse.png" in html
    assert "room%20lighting/probe-zine-on.png" in html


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
    # Run the finite source in headless builds as well. Grid one fixes the
    # camera ray so the only stochastic dimension is the emitter.
    for index, radius in enumerate(("0", ".1", ".1")):
        run(root, "bounce", "--size", "40x37", "--bounces", "0", "--samples", "16",
            "--source-radius", radius, "--grid", "1", "--threads", str(index + 1),
            "--output", root / f"source-{index}")
    sources = [(root / f"source-{i}" / "direct.pfm").read_bytes() for i in range(3)]
    assert sources[0] != sources[1] == sources[2]
    saved = (first / "reference.pfm").read_bytes()
    for flags in (["--samples", "0"], ["--size", "x5"], ["--size", "12x8193"],
                  ["--view", "2"], ["--exposure", "nan"], ["--exposure", "0"],
                  ["--bounces", "65"], ["--threads", "257"], ["--batch", "0"],
                  ["--seed", "-1"], ["--probe-passes", "0"], ["--probe-frames", "0"], ["--probe-resolution", "1"],
                  ["--probe-resolution", "65"], ["--grid", "3"], ["--grid", "2", "--samples", "3"],
                  ["--local-shadows", "soft"], ["--local-shadows", "unknown"],
                  ["--source-radius", "-1"], ["--source-radius", "nan"], ["--shadow-bias", "-1"],
                  ["--shadow-tile", "165"], ["--shadow-updates", "0"], ["--shadow-samples", "65"],
                  ["--output", first], ["--output", ""], ["--unknown"], ["--studio"]):
        run(root, "room", *flags, ok=False)
    assert (first / "reference.pfm").read_bytes() == saved
    assert not (root / "build").exists()


with tempfile.TemporaryDirectory() as work:
    (probes if "--probes" in sys.argv else compare if "--compare" in sys.argv else offline)(Path(work))
