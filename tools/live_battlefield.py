"""Run the authoritative server and the interactive Vulkan client on localhost."""
import argparse
from contextlib import ExitStack
from itertools import combinations
from pathlib import Path
import subprocess
import sys
import tempfile


def launch(stack, command):
    process = stack.enter_context(subprocess.Popen(command, stdout=subprocess.PIPE, text=True))
    stack.callback(lambda: process.terminate() if process.poll() is None else None)
    return process


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build", type=Path, default=Path("build"))
    parser.add_argument("--split", action="store_true",
                        help="join as one player and drive the other IDs in headless processes")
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
    parser.add_argument("--server-trace", type=Path, help="keep the per-tick server CSV")
    parser.add_argument("--metrics", type=Path, help="keep one CSV row per 60 server ticks")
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
        metrics = args.metrics or Path(path) / "dispatch.csv"
        paths = [metrics, args.server_trace, args.frame_trace, args.capture]
        for a, b in combinations(filter(None, paths), 2):
            if a.resolve() == b.resolve() or (a.exists() and b.exists() and a.samefile(b)):
                parser.error("trace and capture paths must be distinct")
        roster = ["--players", str(args.players), "--ticks", str(args.ticks)]
        if not args.split or args.players > 1:
            subprocess.run([args.build / "breach", *roster, "--seed", str(args.seed),
                            "--record", recording], check=True)
        command = [args.build / "siege_server", *roster, "--metrics", metrics, "--port", "0", "--policy",
                   args.policy, "--drop-every", str(args.drop_every), "--drop-player", str(args.player)]
        if args.server_trace:
            command.extend(["--trace", args.server_trace])
        with ExitStack() as stack:
            server = launch(stack, command)
            ready = server.stdout.readline()
            if not ready.startswith("listening port="):
                raise RuntimeError("could not start the loopback server")
            port = ready.split()[1].split("=")[1]
            connection = ["--port", port, "--lead-ticks", str(args.lead_ticks),
                          "--delay-us", str(args.delay_us), "--jitter-us", str(args.jitter_us)]
            workers = []
            if args.split:
                # Split at the controlled ID. Nobody else may claim that endpoint.
                for first, count in ((1, args.player - 1),
                                     (args.player + 1, args.players - args.player)):
                    if count:
                        workers.append(launch(stack, [args.build / "siege_client", "--bots",
                                              "--replay", recording, "--player", str(first),
                                              "--count", str(count), *connection]))
            source = roster if args.split else ["--replay", recording]
            view = [args.build / "battlefield", "--live", *source, *connection, "--metrics", metrics,
                    "--player", str(args.player), "--buffer-ticks", str(args.buffer_ticks)]
            if args.capture:
                view.extend(["--capture", args.capture, "--time", str(args.time)])
            if args.frame_trace:
                view.extend(["--frame-trace", args.frame_trace])
            result = subprocess.run(view, stdout=subprocess.PIPE, text=True)
            print(result.stdout, end="")
            if result.returncode or "cancelled=1" in result.stdout:
                return result.returncode
            for process in [*workers, server]:
                output, _ = process.communicate(timeout=3)
                print(output, end="")
                if process.returncode:
                    return process.returncode
            return 0


if __name__ == "__main__":
    sys.exit(main())
