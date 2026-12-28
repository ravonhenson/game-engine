"""Exercise the fixed-tick path used by the local match, stills and video."""
from pathlib import Path
import subprocess
import sys
import tempfile

viewer = Path(sys.argv[1])
with tempfile.TemporaryDirectory() as temp:
    frame = Path(temp) / "round.png"
    play = [viewer, "--play"]
    for args in (["--players", "3"], ["--tick", "1"], ["--capture", frame, "--tick", "1801"]):
        result = subprocess.run(play + args, capture_output=True, timeout=4)
        if result.returncode != 1 or frame.exists():
            raise AssertionError("invalid match arguments accepted")

    result = subprocess.check_output(play + ["--capture", frame, "--tick", "1800"], text=True)
    if "melee tick=1800 fighters=256" not in result or "coral=0 " in result or "lagoon=0\n" in result:
        raise AssertionError(result)
    end = frame.read_bytes()
    if not end.startswith(b"\x89PNG\r\n\x1a\n"):
        raise AssertionError("invalid round capture")
    if len(sys.argv)>2:
        subprocess.run([sys.executable, "-B", sys.argv[2], "--build", viewer.parent,
                        "--capture", frame], check=True)
        if end == frame.read_bytes():
            raise AssertionError("the study view did not change the image")
