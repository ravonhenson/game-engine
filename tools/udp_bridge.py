"""Run the headless server and two client groups on an isolated Docker bridge."""
import argparse
from pathlib import Path
import subprocess
import tempfile

from verify_match import verify


def docker(*args):
    return subprocess.check_output(["docker", *args], text=True, timeout=60).strip()


def exercise(image, folder, out):
    # Build once with the repository read-only. Only the executables and the
    # verified recording are visible to the three isolated runtime containers.
    root = Path(__file__).resolve().parents[1]
    subprocess.run(["docker", "run", "--pull=never", "--rm", "--network", "none",
                    "-v", f"{root}:/src:ro", "-v", f"{folder}:/out", image, "sh", "-ec", """
        cmake -S /src -B /tmp/b -DENGINE_BUILD_GRAPHICS=OFF -DCMAKE_BUILD_TYPE=Release \
              -DCMAKE_CXX_FLAGS="-Wall -Wextra -Wpedantic -Werror"
        cmake --build /tmp/b --parallel 4
        ctest --test-dir /tmp/b --output-on-failure --no-tests=error
        cp /tmp/b/siege_server /tmp/b/siege_client /out/
        /tmp/b/breach --players 145 --ticks 120 --seed 2026 --record /out/match.trace
    """], check=True)

    bridge = docker("network", "create", "--internal", f"siege-{folder.name}")
    containers = {}

    def launch(name, *cmd):
        cid = docker("run", "--pull=never", "-d", "--read-only", "--network", bridge,
                     "-v", f"{folder}:/match:ro", image, *cmd)
        containers[name] = cid
        address = docker("inspect", "-f", "{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}", cid)
        print(name, address, flush=True)
        return address

    try:
        server = launch("server", "sh", "-ec",
                        'exec /match/siege_server --bind "$(hostname -i)" --players 145 '
                        '--ticks 120 --policy strict --drop-every 13 --drop-player 73')
        for name, first, count in [("left", 1, 72), ("right", 73, 73)]:
            launch(name, "/match/siege_client", "--replay", "/match/match.trace",
                   "--server", server, "--player", str(first), "--count", str(count),
                   "--lead-ticks", "2", "--delay-us", "3000", "--jitter-us", "4000")
        failed = []
        for name, cid in containers.items():
            if docker("wait", cid) != "0":
                failed.append(name)
            log = docker("logs", cid)
            (out / f"{name}.txt").write_text(log + "\n")
            print(log)
        if failed:
            raise RuntimeError(f"failed processes {failed}")
    finally:
        for cid in containers.values():
            subprocess.run(["docker", "rm", "-f", cid], stdout=subprocess.DEVNULL)
        docker("network", "rm", bridge)
    return verify(out / "server.txt", [out / "left.txt", out / "right.txt"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, help="existing Linux C++20 and CMake image")
    parser.add_argument("--out", type=Path, required=True, help="new directory for the three logs")
    args = parser.parse_args()
    args.out.mkdir(parents=True)
    with tempfile.TemporaryDirectory(dir=args.out.resolve()) as path:
        result = exercise(args.image, Path(path), args.out)
    print("match", *(f"{key}={value}" for key, value in result.items()))
    return 0 if result["budget_met"] else 1


if __name__ == "__main__":
    raise SystemExit(main())
