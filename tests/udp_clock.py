"""Share a virtual clock between the server and its replay workers over real UDP."""
from concurrent.futures import ThreadPoolExecutor
from contextlib import contextmanager, ExitStack
import os
import socket
from unittest.mock import patch


def clocked_build(build, root):
    # Keep the benchmark launchers unchanged. Only these two executables link
    # snapshot_clock.cpp in place of the host clock and blocking poll.
    build = build.resolve()
    fixture = root / "bin"
    fixture.mkdir()
    (fixture / "breach").symlink_to(build / "breach")
    for role in ("server", "client"):
        (fixture / f"siege_{role}").symlink_to(build / f"snapshot_{role}")
    return fixture


def _drive_clock(listener, participants, matches):
    # Advance only when every process has drained its ready sockets.
    # A worker that finishes its final ACK interval retires on EOF.
    for _ in range(matches):
        with ExitStack() as stack:
            peers = []
            for _ in range(participants):
                peer = stack.enter_context(listener.accept()[0])
                peer.settimeout(5)
                peers.append(peer)
            while peers:
                requests = {peer: step for peer in peers if (step := peer.recv(1))}
                if not requests:
                    break
                earliest = min(requests.values())
                peers = list(requests)
                for peer in peers:
                    peer.sendall(earliest)


@contextmanager
def match_clock(path, *, workers, matches=1):
    """Run matches in virtual time. Their timings cannot measure capacity."""
    participants = 1 + workers
    with socket.socket(socket.AF_UNIX) as listener, ThreadPoolExecutor(1) as pool:
        listener.bind(str(path))
        listener.listen(participants)
        listener.settimeout(5)
        clock = pool.submit(_drive_clock, listener, participants, matches)
        with patch.dict(os.environ, SNAPSHOT_TEST_CLOCK=str(path)):
            yield
        clock.result()
