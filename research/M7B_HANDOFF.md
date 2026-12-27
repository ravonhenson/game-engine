# Claude handoff for Milestone 7b

Own the independent-host validation of our proprietary C++20 engine's dense-scene UDP baseline. Siege is the demo. At a wall breach, every player needs every other player's state every tick. **What is the largest player count our single authoritative server can sustain on this EC2 setup with dispatch p99 below 25 ms and exact delivery?** Produce a reproducible baseline for Milestone 8. Leave rendering, protocol optimizations and distributed simulation to the main development thread.

## Start here

Use the existing checkout at `/Users/ravonhenson/repos/game-engine`. Read the [measurement contract and Milestone 7](../ROADMAP.md#measurement-contract), [baseline](BASELINE.md), [receive analysis](RECEIVE.md) and [AWS runbook](../infra/aws/README.md). Check `git status -uall` first. At handoff, HEAD was `dfabdda` and the Terraform lab, [runner](../tools/run_distributed_benchmark.py) and [offline test](../tests/aws_study.py) were still uncommitted. A fresh clone of that commit alone will lack them.

Terraform validation, three mock tests and 23 headless tests passed locally. No live AWS calls, provisioning or uploads have occurred. The Linux bridge shared one VM. At 336 players, increasing only the server receive buffer changed strict passes from 0/3 to 3/3. All six runs met the latency target. Treat that as a hypothesis to investigate on EC2.

## Run the study

1. Confirm the project AWS profile with me. Use local authentication and keep credentials out of chat. Check the intended account, 12 free Standard On-Demand vCPUs and zone offerings in `us-east-2`. Review the Terraform plan and estimated cost with me. Get approval for paid resources, the run budget, sending selected proprietary sources and cleanup before launch.
2. Pin the baseline revision for the entire study so parallel development cannot change it. The runner sends files from **Git HEAD** and scores with local Python. Verify both versions agree. Preserve unrelated edits. Test any necessary tooling fixes offline first.
3. Follow the runbook. Verify three `c7i.xlarge` instances in one zone on separate racks, operator-only SSH and private UDP 4040. Run both 8-player smoke checks. Then run **288, 320, 336 and 432 players × one and two workers × three repeats**. Split the same N sockets across workers. Keep the recorded inputs, two-tick lead, injected faults and default socket settings fixed.
4. Keep all 24 trials, including failures. Runner exit 1 can mean a measured failure. Inspect the archives and role exits. Exit 2 indicates a setup or collection problem. Preserve partial evidence and distinguish infrastructure errors from game failures.
5. Repeat around the transition between clean and failing counts. Extend the range if needed within budget. Predeclare a longer confirmation run and check for queue growth and network burst effects. The runner currently hardcodes the sweep and a 900-second capture timeout. Expose parameters with tests if needed. Account for the one-hour shutdown timer. Keep any server-only receive-buffer comparison separate from the baseline.
6. Collect artifacts locally before teardown. Run Terraform destroy for this lab even after partial failure. Verify empty state and no remaining billable lab resources. Report any cleanup failure immediately.

## Score and explain

Use [host_study.py](../tools/host_study.py) and [baseline_report.py](../tools/baseline_report.py). Keep absolute 60 Hz pacing. For each initial trial exclude 60 warm-up ticks from latency and measure 600 ticks. Dispatch runs from scheduled input cutoff through the last initial send on the server clock. Require **p99 < 25,000 µs**. Count correctness across all 660 ticks. Every input batch, checksum, ACK and N(N−1) exact remote updates per tick must verify. Timeouts and incomplete trials fail.

Report per-run p50/p95/p99, sample sizes and pass counts by N and worker count. Call a point clean at 3/3 for that configuration. Show the highest clean and first failing counts, mixed outcomes and any lower-count failures. Explain worker CPU, send margin after clock uncertainty, drift, backlog, server receive windows, repairs, UDP drops, interface throughput and ENA allowance counters. Cite specific trials and ticks. Separate observed bottlenecks from hypotheses.

## Return to the main thread

Write `research/EC2.md` with reproduction steps, revision, environment, results table, limitations and links to sanitized machine-readable evidence. Preserve raw logs, CSVs, manifests and HTML reports locally. Keep keys, Terraform state and identifying cloud metadata out of Git.

Close the deferred item in `ROADMAP.md` only when the independent-host comparison and generator, link and clock checks are supported by evidence. A short sweep supports a tested bound. If sustained capacity remains unresolved, say why. Return a short summary with the supported range, first limiting resource or uncertainty, cleanup status, artifact paths and the single most informative experiment for Milestone 8. Stop there.
