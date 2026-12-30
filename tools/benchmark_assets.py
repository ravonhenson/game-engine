"""Fetch pinned renderer workloads on demand. No downloads during a normal build."""
import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import time
import urllib.request
import zipfile
import zlib

ROOT = Path(__file__).resolve().parents[1]
REVISION = "6927e3f720516e33929f0361d564a2c075f4b3d2"
SAMPLES = ("FlightHelmet", "BoomBox", "MetalRoughSpheres", "NormalTangentTest",
           "NormalTangentMirrorTest", "TextureCoordinateTest")
INDEX_SHA = "270ef912d5d7dd2165053b1594c7d9a7901a06064ffaf05940731b58cce7cd33"
SPONZA = "main_sponza/NewSponza_Main_glTF_003.gltf"


def download(url, target, size, sha, verify):
    part = target.with_suffix(".zip.part")
    if verify and not target.is_file():
        raise FileNotFoundError(target)
    target.parent.mkdir(parents=True, exist_ok=True)
    if not target.exists():
        chunk = 8 * 1024 * 1024
        # Regenerate an expiring distribution URL on later attempts if needed.
        head = urllib.request.Request(url, method="HEAD")
        with urllib.request.urlopen(head, timeout=45) as response:
            direct = response.geturl()
            if not direct.startswith("https://"):
                raise RuntimeError("Expected HTTPS")
            if response.headers.get("Content-Length") and int(response.headers["Content-Length"]) != size:
                raise RuntimeError("Archive size changed, verify the new upstream release")
        start = part.stat().st_size if part.exists() else 0
        if start > size:
            raise RuntimeError(f"Unexpected size of {part}")

        def block(first):
            last = min(size, first + chunk)-1
            tag = f"bytes {first}-{last}/{size}"
            for retry in range(6):
                req = urllib.request.Request(direct if retry < 2 else url, headers={
                    "Range": f"bytes={first}-{last}", "Accept-Encoding": "identity"})
                try:
                    with urllib.request.urlopen(req, timeout=40) as stream:
                        if stream.status != 206 or stream.headers.get("Content-Range") != tag:
                            raise OSError("Unexpected response range")
                        data = stream.read(chunk + 1)
                        if len(data) != last - first + 1:
                            raise OSError("Truncated byte range")
                        return data
                except Exception as err:
                    if retry == 5:
                        raise RuntimeError(f"Download failed on {tag}: {type(err).__name__}") from None
                    time.sleep(1 + retry)

        with ThreadPoolExecutor(max_workers=4) as pool, part.open("ab") as dst:
            for first in range(start, size, chunk * 8):
                for data in pool.map(block, range(first, min(size, first + chunk * 8), chunk)):
                    dst.write(data)
                print(f"{target.name}  {dst.tell()*100/size:.1f}%", flush=True)
    src = target if target.exists() else part
    if src.stat().st_size != size:
        raise RuntimeError(f"Incomplete archive {src}")
    digest = hashlib.sha256()
    with src.open("rb") as f:
        for data in iter(lambda: f.read(4 * 1024 * 1024), b""):
            digest.update(data)
    if digest.hexdigest() != sha:
        raise RuntimeError(f"Hash mismatch for {src}")
    print(target.name, digest.hexdigest(), flush=True)
    if src != target:
        src.rename(target)
    return target


def khronos(root, verify):
    base = root / "Khronos"
    index = base / "sources.json"
    if verify and not index.exists():
        raise FileNotFoundError(index)
    base.mkdir(parents=True, exist_ok=True)
    if index.exists():
        entries = json.loads(index.read_text(encoding="utf-8"))
        if entries["revision"] != REVISION:
            raise ValueError("Khronos version mismatch, use a fresh benchmark directory")
        targets = entries["files"]
    else:
        url = f"https://api.github.com/repos/KhronosGroup/glTF-Sample-Assets/git/trees/{REVISION}?recursive=1"
        with urllib.request.urlopen(url, timeout=45) as response:
            tree = json.load(response)
        if tree["truncated"]:
            raise ValueError("Incomplete Khronos file list")
        targets = {}
        for entry in tree["tree"]:
            fields = entry["path"].split("/")
            if len(fields) < 3 or fields[0] != "Models" or fields[1] not in SAMPLES or entry["type"] != "blob":
                continue
            if fields[2] in ("LICENSE.md", "README.md", "glTF"):
                targets["/".join(fields[1:])] = entry["sha"]
    # Pin the mapping as well as the commit so cached file hashes cannot drift.
    if hashlib.sha256(json.dumps(targets, sort_keys=True).encode()).hexdigest() != INDEX_SHA:
        raise ValueError("Unexpected Khronos file list")
    for name in SAMPLES:
        for file in ["LICENSE.md", "README.md", f"glTF/{name}.gltf"]:
            if f"{name}/{file}" not in targets:
                raise RuntimeError(f"Missing upstream {name}/{file}")

    def grab(item):
        path, expected = item
        dest = base / path
        if not dest.resolve().is_relative_to(base.resolve()):
            raise ValueError("Out-of-tree path")

        def valid(data):
            return hashlib.sha1(f"blob {len(data)}\0".encode("ascii") + data).hexdigest() == expected

        if dest.exists():
            if valid(dest.read_bytes()):
                return dest.stat().st_size
            raise ValueError(f"Existing file differs from the official asset: {dest}")
        if verify:
            raise FileNotFoundError(dest)
        url = f"https://raw.githubusercontent.com/KhronosGroup/glTF-Sample-Assets/{REVISION}/Models/{path}"
        for retry in range(4):
            try:
                with urllib.request.urlopen(url, timeout=65) as stream:
                    data = stream.read()
                if not valid(data):
                    raise ValueError(f"Incomplete asset: {path}")
                break
            except (OSError, ValueError):
                if retry == 3:
                    raise
                time.sleep(1 + retry)
        dest.parent.mkdir(parents=True, exist_ok=True)
        part = dest.with_name(dest.name + ".part")
        part.write_bytes(data)
        part.rename(dest)
        return len(data)

    with ThreadPoolExecutor(max_workers=4) as pool:
        total = sum(pool.map(grab, targets.items()))
    if not index.exists():
        index.write_text(json.dumps({"revision": REVISION, "files": targets}, indent=2) + "\n",
                         encoding="utf-8")
    print(f"Khronos  {len(targets)} verified files, {total} bytes")


def extract(archive, folder, verify, sponza=False):
    with zipfile.ZipFile(archive) as z:
        if sponza:
            # Keep the full archive. Expand just the glTF dependencies, sky and credits.
            doc = json.loads(z.read(SPONZA))
            names = [SPONZA, "main_sponza/credits_license.txt",
                     "main_sponza/textures/kloppenheim_05_4k.hdr"]
            names += ["main_sponza/" + item["uri"] for item in doc["images"] + doc["buffers"]]
        else:
            names = [item.filename for item in z.infolist() if not item.is_dir()]
        for name in names:
            dest = folder / name
            if not dest.resolve().is_relative_to(folder.resolve()):
                raise ValueError(f"Out-of-tree entry: {name}")
            entry = z.getinfo(name)
            if dest.exists():
                crc = 0
                with dest.open("rb") as f:
                    for block in iter(lambda: f.read(1024 * 1024), b""):
                        crc = zlib.crc32(block, crc)
                if dest.stat().st_size != entry.file_size or crc != entry.CRC:
                    raise ValueError(f"Existing file differs from verified archive: {dest}")
                continue
            if verify:
                raise FileNotFoundError(dest)
            dest.parent.mkdir(exist_ok=True, parents=True)
            part = dest.with_name(dest.name + ".part")
            with z.open(entry) as src, part.open("wb") as out:
                shutil.copyfileobj(src, out, 1024 * 1024)
            part.rename(dest)
        print(f"{folder.name}  {len(names)} verified files", flush=True)


def find_blender():
    paths = [shutil.which("blender"),
             "C:/Program Files/Blender Foundation/Blender 5.0/blender.exe",
             "/Applications/Blender.app/Contents/MacOS/Blender"]
    return next((Path(p) for p in paths if p and Path(p).is_file()), None)


def run(command, log):
    print("Running", *command, flush=True)
    with log.open("wb") as out:
        result = subprocess.run(command, stdout=out, stderr=subprocess.STDOUT)
    if result.returncode:
        tail = "\n".join(log.read_text(errors="replace").splitlines()[-10:])
        raise RuntimeError(f"{command[0]} exited with {result.returncode}, see {log}\n{tail}")
    if command[1] == "cook":
        for line in log.read_text(errors="replace").splitlines():
            if line.startswith(("Total ", "Textures ", "Elapsed ")):
                print(line, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=ROOT / "build/benchmarks")
    parser.add_argument("--asset-tool", type=Path,
                        default=ROOT / "build/win/asset_tool.exe")
    parser.add_argument("--blender", type=Path, default=find_blender())
    parser.add_argument("--only", choices=("sponza", "bistro", "khronos"))
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--download-only", action="store_true", help="Skip conversion and cooking")
    mode.add_argument("--verify", action="store_true", help="Offline source integrity check")
    args = parser.parse_args()
    base = args.root.resolve()
    downloads = base / "downloads"
    if args.only in (None, "khronos"):
        khronos(base, args.verify)
    if args.only in (None, "sponza"):
        archive = download("https://cdrdv2.intel.com/v1/dl/getContent/830833",
                           downloads / "main_sponza.zip", 3987608266,
                           "b8bb853884ab1566b3beb35666bd09882a4e0dc16661e4684e103792cf0229b9",
                           args.verify)
        extract(archive, base / "Intel", args.verify, sponza=True)
        print("See Intel/main_sponza/credits_license.txt for usage conditions.")
    if args.only in (None, "bistro"):
        archive = download("https://developer.nvidia.com/bistro",
                           downloads / "Bistro_v5_2.zip", 894377473,
                           "0d50e3c724c6c5da19f8eb99ad3f53e36fec37ffa2df9621f9ccf0603f3934e1",
                           args.verify)
        extract(archive, base / "ORCA", args.verify)
    if args.verify or args.download_only or args.only == "khronos":
        return
    if not args.asset_tool.is_file():
        parser.error("Build asset_tool first or pass --asset-tool PATH. Source files are ready.")
    if args.only in (None, "bistro") and not (args.blender and args.blender.is_file()):
        parser.error("Bistro needs --blender PATH to Blender 5.0. Source files are ready.")

    def cook(name, source):
        run([args.asset_tool, "cook", source, base / "cooked" / (name + ".emodel")],
            base / (name + ".cook.log"))

    if args.only in (None, "sponza"):
        cook("sponza", base / "Intel" / SPONZA)
    if args.only in (None, "bistro"):
        # Never run scripts supplied in the asset archives.
        for fbx, name in [("BistroExterior", "bistro"), ("BistroInterior", "interior")]:
            run([args.blender, "--background", "--factory-startup", "--disable-autoexec",
                 "--python-exit-code", "1", "--python", ROOT / "tools/convert_bistro.py",
                 "--", base, fbx], base / (fbx + ".log"))
            cook(name, base / "Bistro" / (fbx + ".gltf"))


if __name__ == "__main__":
    main()
