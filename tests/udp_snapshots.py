"""One controlled comparison across the first fragmentation boundary."""
from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile

tools = Path(__file__).resolve().parents[1] / "tools"
sys.path.insert(0, str(tools))
from baseline import profiles
from baseline_report import read_matrix


def check(condition, message):
    if not condition:
        raise AssertionError(message)


def compare(build, root):
    path = root / "comparison.jsonl"
    result = subprocess.run([sys.executable, "-B", tools / "baseline.py", "--compare-snapshots",
                             "--build", build, "--out", path, "--players", "145", "--workers", "2",
                             "--ticks", "13", "--warmup", "1", "--repeats", "1"], timeout=15)
    head, trials = read_matrix(path)
    check(len(trials) == 3 and all(t["valid"] for t in trials), "incomplete delivery")
    check((result.returncode == 0) == all(t["passed"] for t in trials), "incorrect verdict")
    check(len({profiles(head, r)[0][2] for r in range(3)}) == 3, "unbalanced order")
    check(len({t["server"]["checksum"] for t in trials}) == 1, "different final states")
    # Exact sizes including the 34-byte application headers, before injection.
    fragments = {"full32": [1186, 42], "grid16-fixed": [610, 38], "grid16": [614]}
    for trial in trials:
        sizes = fragments[trial["snapshot_format"]]
        server = trial["server"]
        check(server["acked"] == "2030/2030" and int(server["repair_packets"]) >= len(sizes),
              "lost repair")
        check(int(server["initial_packets"]) == 2030 * len(sizes) - 1, "wrong packet count")
        check(int(server["initial_bytes"]) == 2030 * sum(sizes) - sizes[0], "wrong payload")

    def reject(change):
        edited = deepcopy(trials)
        change(edited[-1])
        bad = root / "invalid.jsonl"
        bad.write_text("\n".join(map(json.dumps, [head, *edited])))
        try:
            read_matrix(bad)
        except ValueError:
            return
        raise AssertionError("inconsistent comparison accepted")

    reject(lambda t: t.update(snapshot_format="full32"))
    reject(lambda t: t["groups"][1]["client"].update(snapshot_format="full32"))
    reject(lambda t: t["server"].update(snapshot_format="full32"))
    reject(lambda t: t["server"].update(initial_packets="1"))
    reject(lambda t: t["server"].update(payload_bytes="1"))
    reject(lambda t: t["server"].update(sndbuf_bytes="1"))


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        compare(Path(sys.argv[1]), Path(folder))
