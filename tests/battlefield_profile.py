"""Check the offline validator and optionally the renderer benchmark output."""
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


def check_viewer(executable, scene, camera, slots):
    cases = {}
    for mode in ("instanced", "occlusion"):
        output = run([executable, "--profile-graph", "--cascades", "--mode", mode, "--scene", scene,
                      "--camera", camera, "--frames-in-flight", str(slots),
                      "--players", "2048", "--ticks", "150", "--time", "2",
                      "--warmup", "2", "--frames", "6"])
        info, *frames = [json.loads(line) for line in output.splitlines() if line.startswith("{")]
        if (info["mode"] != mode or info["scene"] != scene or info["camera"] != camera or
                info["frames_in_flight"] != slots or len(frames) != 6 or info["loop_allocations"]):
            raise AssertionError("Incomplete or unstable benchmark")
        if not info["graph_profile"] or not info["cascades"]:
            raise AssertionError("Missing caster profile")
        for frame in frames:
            if min(frame[key] for key in ("camera_calls", "camera_draws", "camera_triangles",
                                          "shadow_calls", "shadow_draws", "shadow_triangles")) <= 0:
                raise AssertionError("Missing geometry counts")
            if frame["cull_ms"] < 0 or frame["shadow_objects"] < frame["shadow_draws"]:
                raise AssertionError("Invalid geometry profile")
        cases[2048, camera, mode] = frames
    check_counts(cases)
    direct, occlusion = cases.values()
    if not all(0 < b["visible"] < a["visible"] for a, b in zip(direct, occlusion)):
        raise AssertionError("The gate fixture must contain both visible and hidden soldiers")
    return [(row["visible"], row["detailed"]) for rows in cases.values() for row in rows]


if __name__ == "__main__":
    check_rejections()
    if len(sys.argv) == 2:
        for scene, camera in [("classic", "gate"), ("dusk", "breach")]:
            first = check_viewer(sys.argv[1], scene, camera, 1)
            if first != check_viewer(sys.argv[1], scene, camera, 2):
                raise AssertionError("Changing frame slots changed visibility")
