"""End-to-end desktop check for live rendering, UDP verification and frame metrics."""
import csv
from pathlib import Path
import subprocess
import sys
import tempfile

launcher = Path(__file__).resolve().parents[1] / "tools/live_battlefield.py"
with tempfile.TemporaryDirectory() as folder:
    image = Path(folder) / "frame.png"
    trace = Path(folder) / "presentation.csv"
    server = Path(folder) / "ticks.csv"
    metrics = Path(folder) / "dispatch.csv"
    result = subprocess.run([sys.executable, "-B", launcher, "--build", sys.argv[1],
                             "--ticks", "90", "--players", "16", "--player", "12", "--drop-every", "6",
                             "--policy", "eventual", "--buffer-ticks", "8", "--frame-trace", trace,
                             "--server-trace", server, "--metrics", metrics,
                             "--time", "1.25", "--capture", image], check=True,
                            stdout=subprocess.PIPE, text=True)
    print(result.stdout)
    if "mismatches=0" not in result.stdout or "confirmed=90" not in result.stdout:
        raise AssertionError("the receiver did not converge")
    if "injected_drops=15" not in result.stdout or "cancelled=0" not in result.stdout:
        raise AssertionError("the server did not finish the loss scenario")
    if not image.read_bytes().startswith(b"\x89PNG\r\n\x1a\n"):
        raise AssertionError("invalid live capture")
    with trace.open() as data:
        frames = list(csv.DictReader(data))
    if not frames or not any(0 < float(row["alpha"]) < 1 for row in frames):
        raise AssertionError("no fractional playback sample")
    with server.open() as data:
        ticks = list(csv.DictReader(data))
    with metrics.open() as data:
        window, = csv.DictReader(data)
    dispatched = [int(r["dispatched_us"]) for r in ticks[:60]]
    times = sorted(t - int(r["cutoff_us"]) for t, r in zip(dispatched, ticks))
    late = sum(t >= int(r["cutoff_us"]) for t, r in zip(dispatched, ticks[1:]))
    if (int(window["p50_us"]) != times[29] or int(window["p99_us"]) != times[59]
            or int(window["late_ticks"]) != late or int(window["payload_bytes"]) <= 0
            or int(window["elapsed_us"]) != int(ticks[59]["finished_us"]) - int(ticks[0]["cutoff_us"])):
        raise AssertionError("dispatch panel disagrees with the authoritative trace")
    if not any(row["metrics_tick"] == "60" and row["visible"] and 0 <= int(row["visible"]) <= 16
               for row in frames):
        raise AssertionError("missing server or renderer metrics in the presentation trace")
    for row in frames:
        if not int(row["remote_tick"]) <= int(row["confirmed"]) <= int(row["sent"]):
            raise AssertionError("sampled future state")
        if row["player"] != "12" or int(row["verified_us"]) < int(row["cutoff_us"]):
            raise AssertionError("invalid observed endpoint or timing")
        t = int(row["confirmed"])
        if 0 < t < 90 and t % 6 == 0:
            raise AssertionError("the watched player displayed a dropped snapshot")
    if not int(frames[-1]["replayed"]) or frames[-1]["confirmed"] != "90":
        raise AssertionError("local prediction did not replay and converge")
    if frames[-1]["remote_tick"] != "90" or int(frames[-1]["holding"]):
        raise AssertionError("presentation failed to reach the last snapshot")
    if any(int(b["confirmed"]) < int(a["confirmed"]) for a, b in zip(frames, frames[1:])):
        raise AssertionError("a late packet rewound the displayed replica")

    split = subprocess.check_output([sys.executable, "-B", launcher, "--build", sys.argv[1],
                                     "--split", "--players", "6", "--player", "3",
                                     "--ticks", "30", "--drop-every", "5"], text=True, timeout=10)
    if ("bots first=1 clients=2" not in split or "bots first=4 clients=3" not in split or
            "player id=3 " not in split or "acked=180/180" not in split or
            "confirmed=30" not in split or "client policy=" in split):
        raise AssertionError(split)
