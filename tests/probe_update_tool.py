"""Exercise the live lighting benchmark, captures and measured timing sequence."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from probe_review import inspect

exe = Path(sys.argv[1]).resolve()


def run(root, *args, success=True, feedback=False, states=False):
    mode = "--probe-states" if states else "--probe-feedback" if feedback else "--live-probes"
    result = subprocess.run([exe, "room", mode, "--size", "96x96", "--samples", "4",
                             "--grid", "2", "--seed", "156", "--threads", "2", "--probe-frames",
                             "3", "--probe-resolution", "7", *args], cwd=root, timeout=25,
                            capture_output=True, text=True)
    if success and result.returncode == 77:
        assert "ray queries unavailable" in result.stderr
        sys.exit(77)
    assert result.returncode == (0 if success else 1), (args, result.stdout, result.stderr)
    assert not any(x in result.stderr for x in ("VUID-", "SYNC-HAZARD", "[vulkan error]")), result.stderr
    if success:
        marker = "Feedback off and on matched" if feedback else "Live HDR matched both captured volumes exactly"
        if states:
            marker = "Regular and classified HDR matched"
        assert marker in result.stdout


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
    assert live["bytes"] == 343 * (64 * (48 + 12 + 32) + 2 * 2912)
    assert set(live["timing"]) == {"trace_ms", "light_ms", "blend_ms", "update_ms", "scene_ms",
                                   "frame_ms"}
    assert result["reflections"]["sky"]["vulkan_luminance"] == 0
    assert result["reflections"]["surfaces"]["vulkan_luminance"] > 0
    for layer in ("primary", "bounce", "sky"):
        # No sun or local lights in this room. The step 3 control omits feedback.
        assert len({result["images"][layer + "_" + k]["rgb"] for k in ("off", "cold", "on")}) == 1
    for layer in ("beauty", "diffuse", "emitters", "specular"):
        assert len({result["images"][layer + "_" + k]["rgb"] for k in ("off", "cold", "on")}) == 3
    assert result["images"]["beauty_cold"]["png"] == "live%20frames/probe-cold-beauty.png"
    assert result["images"]["beauty_cold"]["rgb"] != result["images"]["beauty_reference"]["rgb"]
    for style in ("toon", "zine"):
        assert len({(folder / f"probe-{style}-{k}.png").read_bytes()
                    for k in ("off", "cold", "on")}) == 3

    paired = root / "feedback"
    run(root, "--output", paired, feedback=True)
    comparison = inspect(paired, page, hdr=True)
    data = comparison["live"]
    assert data["control"]["bytes"] == data["bytes"] == live["bytes"]
    assert len(data["control"]["updates"]) == len(data["updates"]) == 3
    assert data["control"]["rays"]["reflected"] == [0., 0.]
    assert data["control"]["timingFile"] == "feedback/control/live-timing.csv"
    assert data["convergenceFile"] == "feedback/feedback-convergence.csv"
    assert data["filterMax"] < .0001 and data["disagreements"] == 0
    assert [r["update"] for r in data["convergence"]] == [1, 2, 4, 8, 16, 30]
    # The ceiling panel supplies emission only. Any light in the reflected
    # layer has to arrive via another surface, starting on the second update.
    for row in data["convergence"]:
        assert row["control_luminance"] == 0
        assert (row["feedback_luminance"] > 0) == (row["update"] > 1)
    assert data["convergence"][-1]["feedback_mae"] < data["convergence"][-1]["control_mae"]
    for term in ("primary", "specular", "sky", "emitters", "bounce", "diffuse", "beauty"):
        images = comparison["images"]
        assert images[term + "_control"]["rgb"] == result["images"][term + "_on"]["rgb"]
        assert images[term + "_cold"]["rgb"] == result["images"][term + "_cold"]["rgb"]
        changed = images[term + "_control"]["rgb"] != images[term + "_on"]["rgb"]
        assert changed == (term in ("bounce", "diffuse", "beauty", "specular"))
    for style in ("toon", "zine"):
        assert (paired / f"probe-{style}-control.png").read_bytes() != (
            paired / f"probe-{style}-on.png").read_bytes()
    classified = root / "states"
    run(root, "--output", classified, states=True)
    subject = inspect(classified, page, hdr=True)
    states = subject["live"]
    assert states["shared"] and (classified / "probe-sky-distance.csv").is_file()
    assert (classified / "probe-reference-distant-sky.pfm").is_file()
    assert subject["distance"]["start"] > 0
    # The closed room has no environment. Both captures must agree pixel by pixel.
    assert subject["distance"]["closer"] == subject["distance"]["farther"] == 0
    distant = classified / "probe-reference-distant-sky.pfm"
    original = distant.read_bytes()
    try:
        distant.write_bytes((classified / "probe-on-beauty.pfm").read_bytes())
        try:
            inspect(classified, page, hdr=True)
        except ValueError as error:
            assert "Sky image and error disagree" in str(error)
        else:
            raise AssertionError("Wrong sky image accepted")
    finally:
        distant.write_bytes(original)
    assert subject["reflections"]["sky"]["reference_luminance"] == 0
    placements = states["placements"]
    assert len(placements["cells"]) == 343 and sum(placements["counts"].values()) == 343
    assert placements["size"] == [7, 7, 7] and placements["counts"]["relocated"] > 0
    assert placements["file"] == "states/probe-placements.csv"
    assert not placements["cpu"] and states["filterMax"] < .0001
    assert "classify_ms" in states["timing"] and "classify_ms" not in states["control"]["timing"]
    assert states["bytes"] == data["bytes"] + 2 * (16 + 343 * 16)
    assert states["control"]["bytes"] == data["bytes"]
    # Keep both trajectories on feedback. The regular control must reproduce
    # the previous stage, including the layers that may change with placement.
    for term in ("primary", "specular", "sky", "emitters", "bounce", "diffuse", "beauty"):
        previous = comparison["images"][term + "_on"]["rgb"]
        assert subject["images"][term + "_control"]["rgb"] == previous
        if term == "primary":
            assert subject["images"][term + "_on"]["rgb"] == previous
    assert subject["images"]["diffuse_on"]["rgb"] != subject["images"]["diffuse_control"]["rgb"]
    assert states["primary"] == 64*(343 - placements["counts"]["inactive"])
    for name in ("probe-sky-distance.csv", "probe-reflections.csv"):
        path = classified / name
        hidden = path.with_suffix(".hidden")
        path.rename(hidden)
        try:
            inspect(classified, page)
        except ValueError:
            pass
        else:
            raise AssertionError(f"Missing {name} accepted")
        finally:
            hidden.rename(path)
    for name, key, value in (("probe-sky-distance", "opaque_pixels", "1"),
                             ("probe-reflections", "vulkan_luminance", "100"),
                             ("probe-placements", "dx", "0.6"),
                             ("probe-placements", "cpu_state", "missing"),
                             ("probe-placements", "probe", "2"),
                             ("live-memory", "placement_bytes", "0"),
                             ("live-memory", "ray_copies", "2"),
                             ("live-timing", "primary_rays", "0"),
                             ("live-timing", "relocated", "343")):
        path = classified / (name + ".csv")
        original = path.read_bytes()
        lines = original.decode().splitlines()
        cells = lines[1].split(",")
        cells[lines[0].split(",").index(key)] = value
        lines[1] = ",".join(cells)
        path.write_text("\n".join(lines))
        try:
            inspect(classified, page)
        except ValueError:
            pass
        else:
            raise AssertionError(f"Invalid {key} accepted in {path}")
        path.write_bytes(original)
    cmd = [sys.executable, "-B", tools / "probe_review.py", folder, paired, classified,
           "--hdr", "--output", page]
    subprocess.run(cmd, cwd=root, check=True)
    html = page.read_text(encoding="utf-8")
    assert "/*PROBE_DATA*/" not in html and "live%20frames/live-timing.csv" in html
    runs, _ = json.JSONDecoder().raw_decode(html.split("const runs=", 1)[1])
    assert "First hit" in runs[0]["label"] and "Feedback" in runs[1]["label"]
    assert "Probe states" in runs[2]["label"] and runs[2]["live"]["placements"] == placements
    assert "live%20frames/probe-cold-diffuse.png" in html
    assert "feedback/feedback-convergence.csv" in html and "feedback/probe-control-bounce.png" in html
    assert subprocess.run(cmd, cwd=root, capture_output=True).returncode != 0
    # A missing frame must fail inspection instead of changing the percentile.
    timing = folder / "live-timing.csv"
    rows = timing.read_bytes().splitlines(keepends=True)
    timing.write_bytes(b"".join(rows[:5] + rows[6:]))
    cmd[-1] = root / "incomplete.html"
    assert subprocess.run(cmd, cwd=root, capture_output=True).returncode != 0
    assert not cmd[-1].exists()

    for file in (paired / "feedback-convergence.csv", paired / "control" / "live-timing.csv"):
        original = file.read_bytes()
        rows = original.splitlines(keepends=True)
        file.write_bytes(b"".join(rows[:3] + rows[4:]))
        try:
            inspect(paired, page)
        except ValueError:
            pass
        else:
            raise AssertionError(f"Missing rows accepted in {file}")
        file.write_bytes(original)
