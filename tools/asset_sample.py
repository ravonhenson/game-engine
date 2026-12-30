"""Build a multi-mesh glTF project using the engine's own Gatehouse and Zine assets."""

import argparse
import json
import math
from pathlib import Path
import shutil


ASSETS = Path(__file__).resolve().parents[1] / "assets"
SCENE = """scene 1

entity 1 "Camera"
[Transform]
Position = 0 2.6 7.2
Rotation = 2 0 0
[Camera]

entity 2 "Sun"
[Transform]
Rotation = -45 56 0
[Sun]
Color = 1 0.81 0.61
Intensity = 5.4
Ambient = 0.85
Shadows = true

entity 3 "Armory"
[Transform]
[Mesh]
Model = "armory.gltf"
Materials = 1

end
"""


def assemble(folder):
    # The gate is the only textured mesh. Other parts have local PBR materials.
    gate = ASSETS / "gatehouse" / "gate.gltf"
    data = json.loads(gate.read_text())
    for entry in data["buffers"] + data["images"]:
        shutil.copyfile(gate.parent / entry["uri"], folder / entry["uri"])
    data["meshes"][0]["name"] = "Gatehouse"
    meshes = {"gate": 0}
    for name in ("jacket", "helmet", "crest", "shield", "axe"):
        path = ASSETS / "zine" / (name + ".gltf")
        part = json.loads(path.read_text())
        for entry in part["buffers"]:
            shutil.copyfile(path.parent / entry["uri"], folder / entry["uri"])
        for view in part["bufferViews"]:
            view["buffer"] += len(data["buffers"])
        for accessor in part["accessors"]:
            accessor["bufferView"] += len(data["bufferViews"])
        mesh, = part["meshes"]
        mesh["name"] = name.title()
        for primitive in mesh["primitives"]:
            for key in primitive["attributes"]:
                primitive["attributes"][key] += len(data["accessors"])
            primitive["indices"] += len(data["accessors"])
            primitive["material"] += len(data["materials"])
        meshes[name] = len(data["meshes"])
        for key in ("meshes", "materials", "accessors", "bufferViews", "buffers"):
            data[key].extend(part[key])

    data["scenes"] = [{"name": "Armory", "nodes": [0]}]
    nodes = data["nodes"] = [{"name": "Exhibit"}]

    def attach(parent, name, part, position, yaw=0, scale=1):
        child = len(nodes)
        nodes[parent].setdefault("children", []).append(child)
        nodes.append({
            "name": name, "mesh": meshes[part],
            "translation": position, "scale": [scale] * 3,
            "rotation": [0, math.sin(yaw / 2), 0, math.cos(yaw / 2)],
        })
        return child

    attach(0, "Courtyard", "gate", [0, 0, 0])
    for index, label in ((-2, "Left"), (0, "Center"), (2, "Right")):
        body = attach(0, label + " armor", "jacket", [1.78 * index, 0.58, 0],
                      -0.31 * index, 0.86 if index else 1.0)
        head = attach(body, "Helm", "helmet", [0, 1.94, 0], -0.08 * index)
        attach(head, "Plume", "crest", [0, 0.73, 0])
        if index == 0:
            attach(body, "Guard", "shield", [0.75, 1.43, 0.73], -0.22)
            attach(body, "Weapon", "axe", [-0.76, 1.5, 0.54], 0.2)
    for sign in (-1, 1):
        attach(0, "Shield", "shield", [sign * 1.9, 1.36, 0], -sign * 0.45, 0.9)
    (folder / "armory.gltf").write_text(json.dumps(data, indent=2) + "\n")


def create(project):
    project.mkdir(parents=True, exist_ok=False)
    for subdir in ("scenes", "assets", "src"):
        (project / subdir).mkdir()
    (project / "project.toml").write_text(
        'version = 1\nname = "Armory"\nstart_scene = "scenes/main.scene"\n')
    (project / "src/game.cpp").write_text(
        '#include "engine/project.h"\n\nvoid register_game(engine::project::Schema&) {}\n')
    (project / "scenes/main.scene").write_text(SCENE)
    assemble(project / "assets")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("project", type=Path, help="New project directory")
    args = parser.parse_args()
    create(args.project)
    print(f"Created {args.project}")
