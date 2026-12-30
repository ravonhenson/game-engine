"""Convert ORCA Bistro with Blender's native FBX reader. Run in background, from the repo."""
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from urllib.parse import quote

import bpy
import numpy as np


def material_sources():
    # Blender connects specular maps as specular color. ORCA instead stores
    # roughness and metalness in G/B. Every red BC endpoint in v5.2 is zero.
    # Omit that unused channel: glTF would treat 0 as total occlusion.
    sources = {}
    for mat in bpy.data.materials:
        textures = {}
        for node in mat.node_tree.nodes:
            if node.type == "TEX_IMAGE" and node.image:
                file = Path(bpy.path.abspath(node.image.filepath))
                if not file.is_file():
                    raise ValueError(f"{mat.name} has missing texture {file}")
                slot = file.stem.rsplit("_", 1)[-1].lower()
                textures[slot] = file.name
        sources[mat.name] = textures
        mat.node_tree.nodes.clear()
        surface = mat.node_tree.nodes.new("ShaderNodeBsdfPrincipled")
        output = mat.node_tree.nodes.new("ShaderNodeOutputMaterial")
        mat.node_tree.links.new(surface.outputs[0], output.inputs[0])
    return sources


def export_geometry(fbx, directory):
    bpy.ops.wm.read_factory_settings(use_empty=True)
    bpy.ops.wm.fbx_import(filepath=str(fbx), use_anim=False)
    print(f"Imported {len(bpy.data.meshes)} meshes, {len(bpy.data.materials)} materials, "
          f"{len(bpy.data.lights)} lights")
    refs = material_sources()
    output = directory / (fbx.stem + ".gltf")
    result = bpy.ops.export_scene.gltf(
        filepath=str(output), export_format="GLTF_SEPARATE",
        export_texcoords=True, export_normals=True, export_tangents=True,
        export_vertex_color="NONE", export_materials="EXPORT",
        export_animations=False, export_cameras=True, export_lights=True,
        export_yup=True, export_image_format="NONE")
    if 'FINISHED' not in result:
        raise RuntimeError(f"glTF export failed for {fbx}")
    apply_materials(output, refs)


def flip_normal_y(document, path):
    # The DDS normal maps encode DirectX -Y. Reverse the tangent frame's
    # bitangent once per shared accessor, keeping the source BC5 blocks intact.
    data = bytearray(path.read_bytes())
    indices = {prim["attributes"]["TANGENT"] for mesh in document["meshes"]
               for prim in mesh["primitives"]}
    for index in indices:
        acc = document["accessors"][index]
        view = document["bufferViews"][acc["bufferView"]]
        if acc["type"] != "VEC4" or acc["componentType"] != 5126 or view["buffer"] != 0:
            raise ValueError("Expected float4 tangents in a single buffer")
        start = view.get("byteOffset", 0) + acc.get("byteOffset", 0)
        vectors = np.ndarray((acc["count"], 4), dtype="<f4", buffer=data, offset=start,
                             strides=(view.get("byteStride", 16), 4))
        vectors[:, 3] *= -1
    path.write_bytes(data)


def apply_materials(path, sources):
    document = json.loads(path.read_text(encoding="utf-8"))
    extension = "MSFT_texture_dds"
    for key in ["extensionsUsed", "extensionsRequired"]:
        document.setdefault(key, []).append(extension)
    images = document["images"] = []
    textures = document["textures"] = []
    mapped = {}

    def texture(file):
        if file not in mapped:
            index = mapped[file] = len(images)
            images.append({"uri": "../ORCA/Bistro_v5_2/Textures/" + quote(file)})
            textures.append({"extensions": {extension: {"source": index}}})
        return {"index": mapped[file]}

    # These ORCA v5.2 base color maps contain holes. The presence of a
    # DXT5 alpha channel alone does not indicate a cutout. The tiny black
    # label and placemat placeholders use the FBX opacity, not their empty alpha.
    cutouts = {"Lantern", "LanternEmissive", "MASTER_Curtains", "MASTER_Forge_Metal",
               "MASTER_Interior_01_Paris_Lantern", "MASTER_Side_Letters", "Plants_plants",
               "Plates_Details", "MASTER_Glass_Dirty_MASKED"}
    for mat in document["materials"]:
        name = mat["name"]
        slots = sources[name]
        mat.clear()
        mat["name"] = name
        mat["doubleSided"] = True
        pbr = mat["pbrMetallicRoughness"] = {}
        if "basecolor" in slots:
            pbr["baseColorTexture"] = texture(slots["basecolor"])
            stem = slots["basecolor"].rsplit("_", 1)[0]
            if stem.startswith("Foliage_") or stem in cutouts:
                mat["alphaMode"] = "MASK"
        if "normal" in slots:
            mat["normalTexture"] = texture(slots["normal"])
        if "specular" in slots:
            pbr["metallicRoughnessTexture"] = texture(slots["specular"])
        else:
            pbr["metallicFactor"] = 0.0
        if "emissive" in slots:
            mat["emissiveTexture"] = texture(slots["emissive"])
            mat["emissiveFactor"] = [1.0, 1.0, 1.0]
        unknown = slots.keys() - {"basecolor", "normal", "specular", "emissive"}
        if unknown or not slots:
            raise ValueError(f"Unexpected material inputs for {name}: {slots}")
    flip_normal_y(document, path.with_suffix(".bin"))
    path.write_text(json.dumps(document, indent=2) + "\n", encoding="utf-8")
    print(f"Wrote {path}, {len(document['materials'])} materials, {len(images)} DDS images")


if __name__ == "__main__":
    base = Path(sys.argv[-2]).resolve()
    name = sys.argv[-1]
    if name not in ("BistroExterior", "BistroInterior"):
        raise ValueError(name)
    directory = base / "Bistro"
    directory.mkdir(parents=True, exist_ok=True)
    # A failed export must not leave placeholder materials in the output folder.
    with TemporaryDirectory(dir=directory) as temp:
        export_geometry(base / "ORCA/Bistro_v5_2" / (name + ".fbx"), Path(temp))
        for suffix in (".bin", ".gltf"):
            (Path(temp) / (name + suffix)).replace(directory / (name + suffix))
    print("Ready", directory / (name + ".gltf"))
