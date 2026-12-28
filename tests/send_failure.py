"""Exercise the actual server and scoring path with a failing UDP test double."""
import errno
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from baseline import read_trial, score, stages
from network_study import rows
from verify_match import report, send_failure


def run(server, trace, scenario, batch, limit=0, repairs=0, threads=1):
    return subprocess.run([server, "--players", "145", "--ticks", "3", "--trace", trace,
                           "--send-batch", str(batch), "--drop-every", "1", "--drain-limit", str(limit),
                           "--repair-limit", str(repairs), "--fanout-threads", str(threads)],
                          env=dict(os.environ, TEST_SEND_FAILURE=scenario),
                          capture_output=True, text=True, timeout=3)


def check(server, trace, scenario, code, dispatch, failed, completed, batch):
    result = run(server, trace, scenario, batch)
    api = "sendto" if batch == 1 else "sendmmsg"
    if result.returncode != 1 or f"UDP {api}" not in result.stderr or "dispatch_p99" in result.stdout:
        raise AssertionError(result)
    failure = send_failure(result.stdout, trace)
    info = failure["server_failure"]
    initial = scenario in ("first", "initial")
    # Two fragments per player, with player one's first fragment suppressed
    # on initial sends. Each interruption is at player two's second fragment.
    initial_sent, repair_sent = {
        "first": (2, 0), "initial": (289 + 2, 0),
        "repair": (2 * 289, 3), "drain": (3 * 289, 3 * 290 + 3),
    }[scenario]
    expected = dict(phase="initial" if initial else "repair", player="2", send_api=api,
                    send_batch=str(batch), initial_partial=str(int(batch > 1 and initial)),
                    repair_partial=str(int(batch > 1 and not initial)),
                    initial_packets=str(initial_sent), repair_packets=str(repair_sent),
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


def worker_error(server, trace, batch):
    # Sender zero finishes 72 players minus one dropped fragment. Sender
    # one accepts three packets before the second fragment for player 74 fails.
    result = run(server, trace, "worker", batch, threads=2)
    failure = send_failure(result.stdout, trace)
    info = failure["server_failure"]
    expected = dict(player="74", fragment="1", dispatch_tick="1", errno=str(errno.ENOBUFS),
                    initial_packets="146", initial_partial=str(int(batch > 1)), fanout_threads="2")
    if (result.returncode != 1 or failure["partial_trace"] or
            any(info.get(key) != value for key, value in expected.items())):
        raise AssertionError(result)


def interleave(server, folder, batch):
    trace, log = folder / "reads.csv", folder / "reads.txt"
    result = run(server, trace, "interleave", batch, 2)
    log.write_text(result.stdout)
    info = report(log, "server")
    timeline = list(rows(trace))
    # A forged player, a sealed command and duplicates must never change
    # the input set. Exactly one future command and one ACK were accepted.
    if (result.returncode != 1 or info["acked"] != "1/435" or info["drain_inputs"] != "1" or
            int(info["drain_packets"]) != 102 or (int(info["initial_partial"]) > 0) != (batch > 1)):
        raise AssertionError(result)
    data = stages(timeline, 0, 3, False)
    expected = dict(missing_inputs=[145, 144, 145], drain_inputs=[1, 0, 0],
                    drain_gaps=[9, 17, 25], drain_full=[9, 17, 25], drain_packets=[18, 34, 50],
                    dispatch_us=[18]*3, initial_drain_us=[18]*3, repair_drain_us=[0, 16, 32],
                    repair_packets=[0, 288, 578], datagrams_read=[0]*3)
    if any(data[k] != v for k, v in expected.items()):
        raise AssertionError(data)
    if timeline[1]["first_input_us"] != timeline[0]["cutoff_us"] + 1:
        raise AssertionError("lost the original receipt timestamp")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        for batch in (1, 32):
            interleave(sys.argv[1], Path(folder), batch)
        for batch in (1, 8):
            worker_error(sys.argv[1], Path(folder) / "worker.csv", batch)
            check(sys.argv[1], Path(folder) / "first.csv", "first", errno.EWOULDBLOCK, 1, 1, 0, batch)
            check(sys.argv[1], Path(folder) / "initial.csv", "initial", errno.ENOBUFS, 2, 2, 1, batch)
            check(sys.argv[1], Path(folder) / "repair.csv", "repair", errno.EAGAIN, 2, 1, 1, batch)
            check(sys.argv[1], Path(folder) / "drain.csv", "drain", errno.EACCES, 4, 3, 3, batch)

        # No ACKs in this fixture. Both transports must send 3 initial and 6
        # complete repair passes despite repeated three-packet short writes.
        summaries = []
        for batch in (1, 8):
            result = run(sys.argv[1], Path(folder) / "short.csv", "short", batch)
            log = Path(folder) / "short.txt"
            log.write_text(result.stdout)
            summaries.append(report(log, "server"))
        scalar, batched = summaries
        for key in ("initial_packets", "initial_bytes", "repair_packets", "payload_bytes"):
            if scalar[key] != batched[key]:
                raise AssertionError((key, scalar, batched))
        for phase, passes in (("initial", 3), ("repair", 6)):
            if (int(batched[phase + "_calls"]) != passes * (36 * 3 + 1) or
                    int(batched[phase + "_partial"]) != passes * 36 * 2):
                raise AssertionError(batched)

        # Nobody acknowledges. Each simulated tick resends ten whole snapshots
        # and counts the rest. The final drain is exempt and still sends both passes.
        for batch in (1, 8):
            trace, log = Path(folder) / "limit.csv", Path(folder) / "limit.txt"
            result = run(sys.argv[1], trace, "limit", batch, repairs=10)
            log.write_text(result.stdout)
            info, data = report(log, "server"), stages(list(rows(trace)), 0, 3, False)
            if (result.returncode != 1 or data["repair_packets"] != [0, 20, 20] or
                    data["repair_deferred"] != [0, 135, 280] or info["repair_limit"] != "10" or
                    info["repair_deferred"] != "415" or int(info["repair_packets"]) != 40 + 3 * 290):
                raise AssertionError((result, data))
