"""Cook and reopen repository assets without a graphics device."""

from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib


def command(*args, failure=None):
    result = subprocess.run([sys.argv[1], *args], capture_output=True, text=True, timeout=30)
    if failure:
        assert result.returncode and failure in result.stderr, result
    else:
        assert result.returncode == 0, result
    return result.stdout


def geometry(text):
    return [line for line in text.splitlines()
            if line.startswith(("Scene ", "  [", "  Primitive ", "Total "))]


def check_alpha(folder):
    # An opaque glTF surface ignores alpha. Premultiplied input would halve RGB.
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    color = bytes([200, 100, 50, 128])
    image = folder / "straight.png"
    image.write_bytes(b"\x89PNG\r\n\x1a\n" +
                      chunk(b"IHDR", struct.pack(">2I5B", 4, 4, 8, 6, 0, 0, 0)) +
                      chunk(b"IDAT", zlib.compress((b"\0" + color * 4) * 4)) +
                      chunk(b"IEND", b""))
    output = folder / "straight.etex"
    command("cook", image, output, "--rgba")
    first_pixel = output.read_bytes()[28:32]
    assert len(first_pixel) == 4 and all(abs(a - b) <= 2 for a, b in zip(first_pixel, color))
    assert "BC3" in command("cook", image, output)


def test(folder):
    check_alpha(folder)
    assets = Path(__file__).resolve().parents[1] / "assets"
    models = images = 0
    for source in sorted(assets.rglob("*")):
        if source.suffix not in (".gltf", ".glb", ".png", ".jpg", ".jpeg"):
            continue
        model = source.suffix in (".gltf", ".glb")
        dest = folder / source.relative_to(assets).with_suffix(".emodel" if model else ".etex")
        report = command("cook", source, dest)
        verify = command("inspect", dest)
        # The command reports what it reads back, excluding elapsed time.
        assert report.splitlines()[1:-1] == verify.splitlines()[:-1]
        if model:
            models += 1
            raw = command("inspect", source)
            assert geometry(verify) == geometry(raw), source
        else:
            images += 1
            assert " levels " in report
    print(f"Reopened {models} models and {images} standalone images")
    assert models and images

    gate = assets / "gatehouse/gate.gltf"
    output = folder / "gatehouse/gate.emodel"
    prior = output.read_bytes()
    command("cook", gate, output)
    assert output.read_bytes() == prior, "nondeterministic cook"
    rgba = folder / "lossless.emodel"
    report = command("cook", gate, rgba, "--rgba")
    assert "BC1" not in report and "BC5" not in report and "RGBA8" in report
    assert len(prior) < rgba.stat().st_size
    # Geometry-only output must work independently of the image decoder.
    local = folder / "gate.gltf"
    shutil.copyfile(gate, local)
    shutil.copyfile(gate.with_suffix(".bin"), local.with_suffix(".bin"))
    command("cook", local, output, failure="ashlar.png")
    assert output.read_bytes() == prior
    report = command("cook", local, folder / "geometry.emodel", "--geometry")
    assert "Textures  0 unique" in report and "7 draws" in report


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(dir=Path.cwd()) as temp:
        test(Path(temp))
