"""Exercise scene conversion, relocation, editor parity and a missing dependency."""

from pathlib import Path
import subprocess
import sys
import tempfile
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import asset_sample


def run(*args, failure=None):
    result = subprocess.run(args, capture_output=True, text=True, timeout=30)
    if failure:
        assert result.returncode == 1 and failure in result.stderr, result
    else:
        assert result.returncode == 0, result
        assert "player: " not in result.stderr and "[vulkan error]" not in result.stderr, result
        assert "VUID-" not in result.stderr and "SYNC-HAZARD" not in result.stderr, result
    return result


def preview(output, *args, mode="--preview", baseline=None):
    report = run(*args, mode, output)
    # Compare identical encoder paths without timestamps or ancillary metadata.
    png = output.read_bytes()
    assert png.startswith(b"\x89PNG\r\n\x1a\n")
    offset = 8
    blocks = []
    while offset < len(png):
        size = int.from_bytes(png[offset:offset + 4], "big")
        if png[offset + 4:offset + 8] == b"IDAT":
            blocks.append(png[offset + 8:offset + 8 + size])
        offset += size + 12
    assert sum(map(len, blocks)) > 10000, "Unexpectedly empty capture"
    pixels = zlib.decompress(b"".join(blocks))
    if baseline is not None:
        fallback = "Ray queries unavailable" in report.stderr
        assert (pixels == baseline) == fallback, "Probe preview did not match reported support"
    return pixels


def test(folder, export, player, tool, editor=None, viewer=None):
    project = folder / "Source Project"
    asset_sample.create(project)
    src = project / "assets"
    main = project / "scenes/main.scene"
    # The first forty lights are offscreen. Only the unbounded spot should
    # reach the visible clusters. A packaged shader checks this below.
    lights = "".join(f'entity {i} "Point"\n[Transform]\nPosition = 0 0 100\n'
                     '[PointLight]\nRange = 1\n' for i in range(11, 50))
    lights += ('entity 50 "Spot"\n[Transform]\nPosition = 0 3 5\n'
               '[SpotLight]\nRange = 0\nAngle = 60\nPower = 40\n')
    # A point on the sun entity must have a separate light identity.
    scene = asset_sample.SCENE.replace(
        "Shadows = true", "Shadows = true\n[PointLight]\nRange = 1").replace(
        "Rotation = -45 56 0", "Rotation = -45 56 0\nPosition = 0 0 100")
    main.write_text(scene.replace("end\n", lights + "end\n"))
    original = main.read_bytes()
    # Duplicate a reference across scenes and cook a separate inspector material.
    (project / "scenes/other.scene").write_text(asset_sample.SCENE.replace(
        "end\n", 'entity 4 "Override"\n[Transform]\n[Mesh]\n'
        'Model = "armory.gltf"\nTexture = "ashlar.png"\nend\n'))
    source = preview(folder / "source.png", player, project)
    indirect = preview(folder / "indirect.png", player, project, "--live-probes", baseline=source)
    if editor:
        assert preview(folder / "editor.png", editor, project, mode="--play-preview") == source
        assert preview(folder / "lit_editor.png", editor, project, "--live-probes",
                       mode="--play-preview") == indirect
    raw = folder / "Raw"
    run(export, project, raw)
    assert (raw / "scenes/main.scene").read_bytes() == original
    assert (raw / "assets/armory.gltf").read_bytes() == (src / "armory.gltf").read_bytes()
    output, exact = folder / "Packed", folder / "RGBA"
    run(export, "--cook", project, output)
    run(export, "--cook", "--rgba", project, exact)
    assert main.read_bytes() == original
    assert sorted(p.suffix for p in (output / "assets").rglob("*") if p.is_file()) == [
        ".emodel", ".emodel", ".etex"]
    assert (output / "scenes/main.scene").read_text().count(".emodel") == 1
    other = (output / "scenes/other.scene").read_text()
    assert other.count(".emodel") == 2 and ".etex" in other
    if viewer:
        a = src / "armory.gltf"
        b = output / "assets/cooked/1.emodel"
        report = run(viewer, a, "--compare", b, "--focus", "5", "--preview", folder / "focus.png").stdout
        assert "75 draws, 8622 triangles" in report and "66 meshes and 6 images in 1 transfer" in report
        report = run(viewer, b, "--node", "6", "--preview", folder / "helmet.png").stdout
        assert "8 draws" in report, report
    # Check arbitrary coverage against a fixed-color override independently
    # of both built-in shading and the clustered light-list helper.
    shaders = project / "shaders"
    shaders.mkdir()
    shader = shaders / "scene.frag"
    fragment = """#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
void main() {
    if (world.x < 0.) discard;
    pixel = vec4(.05, 1., .2, 1.);
}
"""
    shader.write_text(fragment)
    reference, custom = folder / "Reference", folder / "Custom"
    run(export, project, reference)
    shader.write_text(fragment.replace("    pixel =", """    LightList list = fragmentLights();
    if (list.count != 1u || nextLight(list) != 40u ||
        pointLightId(0u) == frameInfo.z || pointLightId(40u) == frameInfo.z) {
        pixel = vec4(1., 0., 0., 1.);
        return;
    }
    pixel ="""))
    run(export, "--cook", "--rgba", project, custom)
    built_in = "shaders/scene.frag.spv"
    override = "shaders/project.frag.spv"
    assert (raw / built_in).read_bytes() == (custom / built_in).read_bytes()
    assert not (raw / override).exists() and (custom / override).is_file()
    run(export, "--cook", project, output, failure="new package directory")
    (src / "ashlar.png").rename(src / "held.png")
    run(export, "--cook", project, folder / "Broken", failure="ashlar.png")
    assert not (folder / "Broken").exists()

    project.rename(folder / "Hidden")
    relocated = folder / "Moved Player"
    output.rename(relocated)
    summary = run(tool, "inspect", relocated / "assets/cooked/1.emodel").stdout
    assert "15 nodes, 33 unique primitives, 75 draws" in summary, summary
    assert "BC1" in summary and "BC5" in summary and "3 unique" in summary
    assert preview(folder / "exact.png", exact / player.name) == source
    preview(folder / "compressed.png", relocated / player.name)
    assert preview(folder / "plain.png", raw / player.name) == source
    assert preview(folder / "lit_package.png", raw / player.name, "--live-probes") == indirect
    expected = preview(folder / "reference.png", reference / player.name)
    assert expected != source and preview(folder / "custom.png", custom / player.name) == expected


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as scratch:
        test(Path(scratch), *map(Path, sys.argv[1:]))
