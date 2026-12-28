"""A rejected output alias must leave the original recording intact."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    build = Path(sys.argv[1]).resolve()
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        replay = root / "original.trace"
        subprocess.run([build / "breach", "--players", "2", "--ticks", "3",
                        "--record", replay], check=True)
        original = replay.read_bytes()
        (root / "sym").symlink_to(replay)
        os.link(replay, root / "hard")
        (root / "folder").mkdir()
        (root / "alias").symlink_to(root / "folder", target_is_directory=True)

        def reject(*args):
            run = subprocess.run(args, cwd=root, capture_output=True, text=True, timeout=3)
            if replay.read_bytes() != original:
                raise AssertionError(f"replay was overwritten by {args}")
            if run.returncode != 1 or "paths must be distinct" not in run.stderr:
                raise AssertionError((args, run.returncode, run.stdout, run.stderr))

        server, client = build / "siege_server", build / "siege_client"
        for output in ("original.trace", "./original.trace", "folder/../original.trace",
                       "sym", "hard"):
            reject(server, "--replay", replay.name, "--trace", output)
            reject(server, "--replay", replay.name, "--metrics", output)
            reject(client, "--replay", replay.name, "--batch-trace", output)
            if len(sys.argv) > 2:
                reject(sys.argv[2], "--replay", replay.name, "--capture", output)
                reject(sys.argv[2], "--live", "--replay", replay.name, "--frame-trace", output)
        # Two outputs can also alias before either file has been created.
        reject(client, "--replay", replay, "--trace", "folder/new", "--batch-trace", "alias/new")
        reject(server, "--trace", "folder/new", "--metrics", "alias/new")
        if len(sys.argv) > 2:
            reject(sys.argv[2], "--live", "--replay", replay, "--frame-trace", "folder/new",
                   "--capture", "alias/new")
        if (root / "folder/new").exists():
            raise AssertionError("created an output before validating the other path")


if __name__ == "__main__":
    main()
