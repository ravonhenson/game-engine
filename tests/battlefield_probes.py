"""Exercise the shipping Siege renderer, animated crowds and non-RT fallback."""
import csv
from pathlib import Path
import subprocess
import sys
import tempfile

viewer = Path(sys.argv[1]).resolve()


def run(*args, codes=(0,)):
    result = subprocess.run([viewer, *args], capture_output=True, text=True, timeout=60)
    assert result.returncode in codes, (args, result.stdout, result.stderr)
    assert not any(tag in result.stderr for tag in ("VUID-", "SYNC-HAZARD", "[vulkan error]")), result.stderr
    return result


with tempfile.TemporaryDirectory() as temp:
    baseline, live = (Path(temp) / name for name in ("standard.png", "live.png"))
    match = ("--play", "--players", "64", "--tick", "348", "--capture")
    before = run(*match, baseline)
    after = run(*match, live, "--live-probes")
    # Lighting can change the picture, never the simulation.
    score = next(line for line in before.stdout.splitlines() if line.startswith("melee tick="))
    assert score in after.stdout
    enabled = "Live probes enabled" in after.stderr
    if "--expect-fallback" in sys.argv:
        assert not enabled
    assert enabled or "Ray queries unavailable" in after.stderr, after.stderr
    assert (baseline.read_bytes() != live.read_bytes()) == enabled
    run("--probe-history", "--capture", baseline, codes=(1,))

    for players in (64, 256):
        frames = 32
        result = run("--probe-history", "--players", str(players), "--fps", "60", "--time", "2",
                     "--warmup", "48", "--frames", str(frames), codes=(0,) if enabled else (77,))
        if not enabled:
            assert "frame,level," not in result.stdout
            continue
        lines = result.stdout.splitlines()
        start = next(i for i, line in enumerate(lines) if line.startswith("frame,level,"))
        rows = list(csv.DictReader(lines[start:]))
        assert [(int(r["frame"]), int(r["level"])) for r in rows] == [
            (f, level) for f in range(1, frames + 1) for level in range(4)]
        for row in rows:
            active = int(row["active"])
            assert active > 0 and active + int(row["inactive"]) == 600
            assert int(row["reset"]) <= int(row["short_history"]) <= active - int(row["full_history"])
            assert 0 <= int(row["limited"]) <= active and 0 <= float(row["mean_history"]) <= .97001
        # Catch both a permanent two-sample cap and accidentally frozen history.
        assert any(int(r["limited"]) for r in rows) and any(int(r["full_history"]) for r in rows)
        total = sum(int(r["active"]) for r in rows)
        short = sum(int(r["short_history"]) for r in rows)
        assert short < .10 * total, (players, short, total)
        far = [float(r["mean_history"]) for r in rows if r["level"] == "3"]
        assert sum(far) / len(far) > .95
        print(f"{players} animated soldiers, {short / total:.2%} at two-thirds history or less")
