"""Build independent package fixtures, then check their pixels in a macOS desktop session."""
import argparse
from contextlib import contextmanager
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]


def expect_failure(*command, cwd, message):
    result = subprocess.run(command, cwd=cwd, capture_output=True, text=True, timeout=30)
    assert result.returncode == 1 and message in result.stderr, result


def prepare(folder):
    folder.mkdir(parents=True)
    project = folder / "Sample Project"
    build = folder / "build"
    for directory in ("assets/art", "src", "scenes/levels"):
        (project / directory).mkdir(parents=True)
    for name in ("block.gltf", "block.bin", "tile.png"):
        shutil.copyfile(ROOT / "assets" / name, project / "assets/art" / name)
    (project / "project.toml").write_text(
        'version = 1\nname = "Sample"\nstart_scene = "scenes/levels/star.scene"\n')
    (project / "scenes/main.scene").write_text("scene 1\nend\n")
    (project / "scenes/levels/star.scene").write_text('''scene 1
entity 1 "Camera"
[Camera]
[Transform]
Position = 0 0 3
entity 2 "Target"
[Transform]
Position = 12 0 0
[Center]
[Mesh]
Shape = 1
Model = "art/block.gltf"
Texture = "art/tile.png"
end
''')
    # Only this project's system can move the box into view.
    (project / "src/game.cpp").write_text('''#include "engine/project.h"
using namespace engine;
using namespace engine::project;
struct Center { float x = 0; };
void register_game(Schema& schema) {
    schema.component<Center>("Center");
    schema.system([](World& world, const Tick&) {
        world.each<Pose, const Center>([](Entity, Pose& p, const Center& c) { p.position.x = c.x; });
    });
}
''')
    subprocess.run(["cmake", "-S", ROOT, "-B", build, f"-DENGINE_GAME_PROJECT={project}",
                    "-DENGINE_BUILD_GRAPHICS=ON", "-DENGINE_BUILD_TOOLS=OFF", "-DBUILD_SIEGE=OFF",
                    "-DENGINE_BUILD_ANIMATION=OFF", "-DENGINE_BUILD_PHYSICS=OFF",
                    "-DENGINE_BUILD_TERRAIN=OFF", "-DBUILD_TESTING=OFF"], check=True)
    subprocess.run(["cmake", "--build", build, "--target", "package_game", "--parallel", "3"],
                   check=True)
    export = build / "package_game"
    plain = folder / "Plain"
    subprocess.run([export, plain], check=True)
    expect_failure(export, plain, cwd=folder, message="Choose a new package")

    shaders = project / "shaders"
    shaders.mkdir()
    (shaders / "scene.frag").write_text('''#version 450
#extension GL_GOOGLE_include_directive : require
#include "surface.glsl"
#include "sample.glsl"
void main() {
    bool box = normalize(worldNormal).z > .999;
    bool textured = texture(albedo, texCoord).r < .99;
    pixel = box && textured ? success : vec4(1,0,0,1);
}
''')
    include = shaders / "sample.glsl"
    include.write_text("syntax error\n")
    output = folder / "Export"
    expect_failure(export, output, cwd=folder, message="sample.glsl")
    assert not output.exists()
    include.write_text("const vec4 success = vec4(0,1,0,1);\n")
    subprocess.run([export, output], check=True, cwd=folder)
    assert not (output / "src").exists()
    for name in ("scenes/main.scene", "scenes/levels/star.scene", "project.toml",
                 "assets/art/block.gltf", "assets/art/block.bin", "assets/art/tile.png"):
        assert (output / name).read_bytes() == (project / name).read_bytes(), name
    for source in (build / "shaders").glob("*.spv"):
        assert source.read_bytes() == (plain / "shaders" / source.name).read_bytes()
        assert source.read_bytes() == (output / "shaders" / source.name).read_bytes()
    assert not (plain / "shaders/project.frag.spv").exists()
    assert (output / "shaders/project.frag.spv").read_bytes() != (output / "shaders/scene.frag.spv").read_bytes()
    assert all(f.suffix == ".spv" for f in (output / "shaders").iterdir())
    output.rename(folder / "Moved Game")


def pixels(image):
    # Compare decoded pixels, independent of PNG metadata.
    bmp = image.with_suffix(".bmp")
    subprocess.run(["sips", "-s", "format", "bmp", image, "--out", bmp], check=True)
    return bmp.read_bytes()


@contextmanager
def offline(path):
    backup = path.with_name(path.name + ".offline")
    assert not backup.exists()
    path.rename(backup)
    try:
        yield
    finally:
        backup.rename(path)


def desktop(folder, cwd):
    project = folder / "Sample Project"
    build = folder / "build"
    game = folder / "Moved Game"

    def preview(name, *command):
        output = cwd / (name + ".png")
        subprocess.run([*command, "--preview", output.name], cwd=cwd, check=True, timeout=30)
        return pixels(output)

    expected = preview("original", build / "player", project)
    missing = game / "shaders/scene.vert.spv"
    with offline(missing):
        # The development SPIR-V still exists. A fallback would hide this error.
        expect_failure(game / "player", "--preview", "bad.png", cwd=cwd, message=str(missing))
    with offline(build), offline(project):
        assert expected == preview("plain", folder / "Plain/player")
        image = preview("custom", game / "player")
        offset, = struct.unpack_from("<I", image, 10)
        w, h, _, bits = struct.unpack_from("<iiHH", image, 18)
        assert bits == 24
        # Off center, a fallback sphere would have a different normal.
        i = offset + abs(h) // 2 * ((w * 3 + 3) & ~3) + int(w * .55) * 3
        b, g, r = image[i:i+3]
        assert g > 210 and max(b, r) < 40, (r, g, b)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("--desktop", action="store_true", help="run previews of prepared packages")
    args = parser.parse_args()
    if args.desktop:
        with tempfile.TemporaryDirectory(dir=args.directory) as tmp:
            desktop(args.directory.resolve(), Path(tmp).resolve())
    else:
        prepare(args.directory.resolve())
    print("Package checks passed")
