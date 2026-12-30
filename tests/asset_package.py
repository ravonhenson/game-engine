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
    return result.stdout


def preview(output, *args, mode="--preview"):
    run(*args, mode, output)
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
    return zlib.decompress(b"".join(blocks))


def test(folder, export, player, tool, editor=None, viewer=None):
    project = folder / "Source Project"
    asset_sample.create(project)
    src = project / "assets"
    main = project / "scenes/main.scene"
    original = main.read_bytes()
    # Duplicate a reference across scenes and cook a separate inspector material.
    (project / "scenes/other.scene").write_text(asset_sample.SCENE.replace(
        "end\n", 'entity 4 "Override"\n[Transform]\n[Mesh]\n'
        'Model = "armory.gltf"\nTexture = "ashlar.png"\nend\n'))
    source = preview(folder / "source.png", player, project)
    if editor:
        assert preview(folder / "editor.png", editor, project, mode="--play-preview") == source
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
        report = run(viewer, a, "--compare", b, "--focus", "5", "--preview", folder / "focus.png")
        assert "75 draws, 8622 triangles" in report and "66 meshes and 6 images in 1 transfer" in report
        report = run(viewer, b, "--node", "6", "--preview", folder / "helmet.png")
        assert "8 draws" in report, report
    run(export, "--cook", project, output, failure="new package directory")
    (src / "ashlar.png").rename(src / "held.png")
    run(export, "--cook", project, folder / "Broken", failure="ashlar.png")
    assert not (folder / "Broken").exists()

    project.rename(folder / "Hidden")
    relocated = folder / "Moved Player"
    output.rename(relocated)
    summary = run(tool, "inspect", relocated / "assets/cooked/1.emodel")
    assert "15 nodes, 33 unique primitives, 75 draws" in summary, summary
    assert "BC1" in summary and "BC5" in summary and "3 unique" in summary
    assert preview(folder / "exact.png", exact / player.name) == source
    preview(folder / "compressed.png", relocated / player.name)
    assert preview(folder / "plain.png", raw / player.name) == source


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as scratch:
        test(Path(scratch), *map(Path, sys.argv[1:]))
