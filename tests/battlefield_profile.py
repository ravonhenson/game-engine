"""Check the offline validator and optionally the real Metal benchmark output."""
import json
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from profile_battlefield import check_counts, run


def check_rejections():
    def sample(visible, detailed):
        return dict(visible=visible, detailed=detailed, reference_visible=visible,
                    reference_detailed=detailed)

    direct = sample(4879, 1381)
    wall = sample(3215, 1183)
    cases = {(8192, "gate", "instanced"): [direct], (8192, "gate", "occlusion"): [wall]}
    check_counts(cases)
    for wrong in (dict(visible=0, detailed=0), dict(visible=4879), dict(detailed=0)):
        cases[8192, "gate", "occlusion"] = [dict(wall, **wrong)]
        try:
            check_counts(cases)
        except ValueError:
            continue
        raise AssertionError(f"Incorrect wall counts passed validation {wrong}")


def check_viewer(executable, scene, camera):
    cases = {}
    for mode in ("instanced", "occlusion"):
        output = run([executable, "--benchmark", "--mode", mode, "--scene", scene,
                      "--camera", camera,
                      "--players", "2048", "--ticks", "150", "--time", "2",
                      "--warmup", "2", "--frames", "6"])
        info, *frames = [json.loads(line) for line in output.splitlines() if line.startswith("{")]
        if (info["mode"] != mode or info["scene"] != scene or info["camera"] != camera or
                len(frames) != 6 or info["loop_allocations"]):
            raise AssertionError("Incomplete or unstable benchmark")
        cases[2048, camera, mode] = frames
    check_counts(cases)
    direct, occlusion = cases.values()
    if not all(0 < b["visible"] < a["visible"] for a, b in zip(direct, occlusion)):
        raise AssertionError("The gate fixture must contain both visible and hidden soldiers")


if __name__ == "__main__":
    check_rejections()
    if len(sys.argv) == 2:
        check_viewer(sys.argv[1], "classic", "gate")
        check_viewer(sys.argv[1], "dusk", "breach")
