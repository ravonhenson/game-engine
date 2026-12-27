"""Run the authoritative server and the interactive Vulkan client on localhost."""
import argparse
from pathlib import Path
import subprocess
import sys
import tempfile


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--players", type=int, default=64)
    parser.add_argument("--player", type=int, default=1)
    parser.add_argument("--ticks", type=int, default=3600)
    parser.add_argument("--seed", type=int, default=2026)
    parser.add_argument("--lead-ticks", type=int, choices=(1, 2, 3), default=2)
    parser.add_argument("--buffer-ticks", type=int, choices=range(9), default=2)
    parser.add_argument("--policy", choices=("strict", "eventual"), default="strict")
    parser.add_argument("--drop-every", type=int, default=13)
    parser.add_argument("--delay-us", type=int, default=3000)
    parser.add_argument("--jitter-us", type=int, default=4000)
    parser.add_argument("--frame-trace", type=Path)
    parser.add_argument("--capture", type=Path)
    parser.add_argument("--time", type=float, default=0)
    args = parser.parse_args()
    if not 1 <= args.player <= args.players <= 8192 or args.ticks < 1:
        parser.error("invalid player or run length")
    if min(args.delay_us, args.jitter_us, args.drop_every) < 0 or args.delay_us + args.jitter_us > 30000:
        parser.error("nonnegative faults and at most 30000 us combined downstream delay required")
    if not 0 <= args.time <= args.ticks / 60 or (args.time and not args.capture):
        parser.error("--time requires --capture and a time within the match")

    with tempfile.TemporaryDirectory() as path:
        recording = Path(path) / "live.trace"
        roster = ["--players", str(args.players), "--ticks", str(args.ticks)]
        subprocess.run([args.build / "breach", *roster, "--seed", str(args.seed),
                        "--record", recording], check=True)
        command = [args.build / "siege_server", *roster, "--port", "0", "--policy",
                   args.policy, "--drop-every", str(args.drop_every), "--drop-player", str(args.player)]
        with subprocess.Popen(command, stdout=subprocess.PIPE, text=True) as server:
            try:
                ready = server.stdout.readline()
                if not ready.startswith("listening port="):
                    raise RuntimeError("could not start the loopback server")
                port = ready.split()[1].split("=")[1]
                view = [args.build / "battlefield", "--live", "--replay", recording, "--port", port,
                        "--player", str(args.player), "--lead-ticks", str(args.lead_ticks),
                        "--buffer-ticks", str(args.buffer_ticks), "--delay-us", str(args.delay_us),
                        "--jitter-us", str(args.jitter_us)]
                if args.capture:
                    view.extend(["--capture", args.capture, "--time", str(args.time)])
                if args.frame_trace:
                    view.extend(["--frame-trace", args.frame_trace])
                result = subprocess.run(view, stdout=subprocess.PIPE, text=True)
                print(result.stdout, end="")
                # Escape closes early. A completed match must include the server's verdict.
                if result.returncode or "cancelled=1" in result.stdout:
                    return result.returncode
                output, _ = server.communicate(timeout=3)
                print(output, end="")
                return result.returncode or server.returncode
            finally:
                if server.poll() is None:
                    server.terminate()


if __name__ == "__main__":
    sys.exit(main())
