"""Exercise the actual server and scoring path with a failing UDP test double."""
import errno
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from baseline import read_trial, score
from verify_match import send_failure


def check(server, trace, scenario, code, dispatch, failed, completed):
    result = subprocess.run([server, "--players", "145", "--ticks", "3", "--trace", trace],
                            env=dict(os.environ, TEST_SEND_FAILURE=scenario),
                            capture_output=True, text=True, timeout=3)
    if result.returncode != 1 or "UDP sendto" not in result.stderr or "dispatch_p99" in result.stdout:
        raise AssertionError(result)
    failure = send_failure(result.stdout, trace)
    info = failure["server_failure"]
    expected = dict(phase="initial" if scenario in ("first", "initial") else "repair", player="2",
                    dispatch_tick=str(dispatch), failed_tick=str(failed), fragment="1",
                    last_complete_tick=str(completed), errno=str(code), sndbuf_bytes="4096",
                    rcvbuf_bytes="8192", temporary="0" if code == errno.EACCES else "1")
    if any(info.get(key) != value for key, value in expected.items()):
        raise AssertionError((info, expected))
    if [r["tick"] for r in failure["partial_trace"]] != list(range(1, completed + 1)):
        raise AssertionError("lost completed rows or included an unfinished tick")
    trial = dict(mode="integrated", n=145, workers=1, exit_codes=[1, 1])
    try:
        read_trial(trial, 0, 3, trace, [result.stdout + result.stderr, ""], [None])
    except RuntimeError as exc:
        if str(exc) != failure["error"]:
            raise
    else:
        raise AssertionError("imported a failed dispatch as complete")
    if any(trial.get(k) != v for k, v in failure.items()) or "timings_us" in trial:
        raise AssertionError(trial)
    try:
        score(trial, 0)
    except ValueError:
        return
    raise AssertionError("rescored a failed dispatch")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        check(sys.argv[1], Path(folder) / "first.csv", "first", errno.EWOULDBLOCK, 1, 1, 0)
        check(sys.argv[1], Path(folder) / "initial.csv", "initial", errno.ENOBUFS, 2, 2, 1)
        check(sys.argv[1], Path(folder) / "repair.csv", "repair", errno.EAGAIN, 2, 1, 1)
        check(sys.argv[1], Path(folder) / "drain.csv", "drain", errno.EACCES, 4, 3, 3)
