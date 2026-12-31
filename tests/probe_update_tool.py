"""Exercise the live lighting benchmark, captures and measured timing sequence."""
from pathlib import Path
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from probe_review import inspect

exe = Path(sys.argv[1]).resolve()


def run(root, *args, success=True):
    result = subprocess.run([exe, "room", "--live-probes", "--size", "96x96", "--samples", "4",
                             "--grid", "2", "--seed", "156", "--threads", "2", "--probe-frames",
                             "3", "--probe-resolution", "7", *args], cwd=root, timeout=25,
                            capture_output=True, text=True)
    if success and result.returncode == 77:
        assert "ray queries unavailable" in result.stderr
        sys.exit(77)
    assert result.returncode == (0 if success else 1), (args, result.stdout, result.stderr)
    assert not any(x in result.stderr for x in ("VUID-", "SYNC-HAZARD", "[vulkan error]")), result.stderr
    if success:
        assert "Live HDR matched both captured volumes exactly" in result.stdout


with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary)
    folder = root / "live frames"
    page = root / "review.html"
    for incompatible in (("--probe-passes", "2"), ("--probes",), ("--probe-rays",),
                         ("--ray-pass", "0"), ("--probe-frames", "4294967295")):
        run(root, *incompatible, "--output", folder, success=False)
        assert not folder.exists()
    run(root, "--output", folder)
    run(root, "--output", folder, success=False)
    result = inspect(folder, page, hdr=True)
    assert "Decoded alpha" not in result["label"]
    # The untextured fixture is a negative control for the optional BC3 expansion.
    decoded = root / "decoded"
    run(root, "--ray-decode-alpha", "--output", decoded)
    control = inspect(decoded, page)
    assert "Decoded alpha" in control["label"] and control["metrics"] == result["metrics"]
    assert "Decoded BC3 alpha maps for CPU and GPU 0" in (decoded / "run.txt").read_text()
    live = result["live"]
    assert result["passes"] == 30 and live["probes"] == 343 and len(live["updates"]) == 3
    assert live["filterMax"] < .0001 and live["disagreements"] == 0
    assert live["rays"]["reflected"] == [0., 0.]
    assert live["worstFile"] == "live%20frames/live-worst.csv"
    assert live["bytes"] == 2 * 343 * (64 * (48 + 12 + 32) + 2880)
    assert set(live["timing"]) == {"trace_ms", "light_ms", "blend_ms", "update_ms", "scene_ms",
                                   "frame_ms"}
    for layer in ("primary", "specular", "bounce", "sky"):
        # No sun or local lights in this room. Feedback is a separate stage.
        assert len({result["images"][layer + "_" + k]["rgb"] for k in ("off", "cold", "on")}) == 1
    for layer in ("beauty", "diffuse", "emitters"):
        assert len({result["images"][layer + "_" + k]["rgb"] for k in ("off", "cold", "on")}) == 3
    assert result["images"]["beauty_cold"]["png"] == "live%20frames/probe-cold-beauty.png"
    assert result["images"]["beauty_cold"]["rgb"] != result["images"]["beauty_reference"]["rgb"]
    for style in ("toon", "zine"):
        assert len({(folder / f"probe-{style}-{k}.png").read_bytes()
                    for k in ("off", "cold", "on")}) == 3
    cmd = [sys.executable, "-B", tools / "probe_review.py", folder, "--hdr", "--output", page]
    subprocess.run(cmd, cwd=root, check=True)
    html = page.read_text(encoding="utf-8")
    assert "/*PROBE_DATA*/" not in html and "live%20frames/live-timing.csv" in html
    assert "live%20frames/probe-cold-diffuse.png" in html
    assert subprocess.run(cmd, cwd=root, capture_output=True).returncode != 0
    # A missing frame must fail inspection instead of changing the percentile.
    timing = folder / "live-timing.csv"
    rows = timing.read_bytes().splitlines(keepends=True)
    timing.write_bytes(b"".join(rows[:5] + rows[6:]))
    cmd[-1] = root / "incomplete.html"
    assert subprocess.run(cmd, cwd=root, capture_output=True).returncode != 0
    assert not cmd[-1].exists()
