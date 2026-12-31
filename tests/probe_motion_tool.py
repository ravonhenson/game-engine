"""Check the DDGI motion harness and its paired image and GPU timing records."""
import csv
import json
from pathlib import Path
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from probe_motion_review import inspect

exe = Path(sys.argv[1]).resolve()


def capture(*args, success=False):
    result = subprocess.run([exe, "bounce", "--probe-motion", "--size", "160x128", "--samples", "2",
                             "--seed", "156", "--threads", "2", "--probe-frames", "8",
                             "--probe-resolution", "6", "--output", folder, *args],
                            cwd=root, timeout=75, text=True, capture_output=True)
    if success and result.returncode == 77:
        assert "ray queries unavailable" in result.stderr and not folder.exists()
        sys.exit(77)
    assert result.returncode == (0 if success else 1), (result.stdout, result.stderr)
    assert not any(x in result.stderr for x in ("VUID-", "SYNC-HAZARD", "[vulkan error]")), result.stderr


def reject_edit(name, field, value):
    path = folder / name
    saved = path.read_bytes()
    with path.open(newline="") as stream:
        rows = list(csv.DictReader(stream))
    rows[-1][field] = value
    with path.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)
    try:
        inspect(folder, page, verify=True)
    except ValueError:
        pass
    else:
        raise AssertionError(f"Accepted {name} with invalid {field}")
    path.write_bytes(saved)


with tempfile.TemporaryDirectory() as temporary:
    root = Path(temporary)
    folder = root / "camera run"
    page = root / "review.html"
    for args in (("--live-probes",), ("--probe-rays",), ("--probe-states",), ("--probe-frames", "7"),
                 ("--probe-resolution", "3"), ("--probe-focus", "other"), ("--checkpoints",), ("--probe-frames", "4097")):
        capture(*args)
        assert not folder.exists()
    capture(success=True)
    capture()
    assert not (folder / "settled.tmp").exists()
    result = inspect(folder, page, verify=True)
    assert result["base"] == "camera%20run/" and result["count"] == 8 and result["exposure_previews"]
    assert (folder / "move-fast-4-ev2.png").read_bytes() != (folder / "move-fast-4.png").read_bytes()
    assert (folder / "route-path-4-ev4.png").exists()
    assert not (folder / "route-levels-4-ev4.png").exists()
    assert 4.17 < result["focus_depth"] < 4.19
    study = result["continuous"]
    assert study["count"] == 64
    assert study["sun"]["fixed"] == study["sun"]["adaptive"] < study["sun"]["flagged"]
    assert study["orbit"]["fixed"] < study["orbit"]["adaptive"] < study["orbit"]["flagged"]
    case = result["changes"]["off"]
    assert case["fast"]["settle"] == 1 and case["fixed"]["settle"] is None
    assert case["fast"]["error"][1:] == [0.] * 8
    assert result["changes"]["stream"]["fast"]["timing"]["uploads"] > 0
    nested = result["route"]["nested"]["frames"]
    assert nested[2]["levels"] == 5 and nested[2]["retained"] > 0 and nested[2]["exposed"] > 0
    assert nested[5]["action"] == "cut" and nested[6]["levels"] == 4
    assert result["reserved"] and result["route"]["nested"]["zoom_growth"] == 0
    assert len(result["route"]["nested"]["timing"]["preparation"]) == len(nested)-1
    assert case["keys"] == list(range(9)) and case["fixed"]["window"] == case["fast"]["window"] == 7
    assert result["route"]["anchors"] == [0, 4, 5]
    assert all(f["retained"] == f["probes"] for f in result["route"]["uniform"]["frames"])
    cmd = [sys.executable, "-B", tools / "probe_motion_review.py", folder, "--verify", "--output", page]
    subprocess.run(cmd, cwd=root, check=True)
    html = page.read_text(encoding="utf-8")
    embedded = html.split('<script type="application/json" id="data">')[1].split("</script>")[0]
    assert json.loads(embedded) == [result] and "MOTION_DATA" not in html
    assert subprocess.run(cmd, cwd=root, capture_output=True).returncode != 0
    reject_edit("timing.csv", "primary_rays", "0")
    reject_edit("timing.csv", "ray_copies", "2")
    reject_edit("timing.csv", "submission", "100000")
    reject_edit("timing.csv", "update_ms", "nan")
    reject_edit("timing.csv", "before_graph_ms", "100000")
    reject_edit("continuous.csv", "step", "0")
    reject_edit("continuous.csv", "global", "0")
    reject_edit("route.csv", "retained", "-1")
    reject_edit("changes.csv", "mae", ".75")
    path = folder / "route-levels-0.png"
    path.write_bytes(b"bad")
    invalid = root / "rejected.html"
    cmd[-1] = invalid
    assert subprocess.run(cmd, cwd=root, capture_output=True).returncode != 0
    assert not invalid.exists()
