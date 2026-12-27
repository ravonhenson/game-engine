# Milestone 7 on EC2

Run one server and two load generators in a new VPC and one Availability Zone. A [rack-level spread placement group](https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/placement-strategies.html) puts the three Ubuntu 24.04 VMs on separate racks. AWS manages the underlying machines and switches. Describe the result as a same-zone EC2 benchmark.

In Ohio, budget about **$0.55 per hour** for three [On-Demand Linux c7i.xlarge instances](https://instances.usage.ai/aws/ec2/c7i.xlarge/) and three [public IPv4 addresses](https://aws.amazon.com/vpc/pricing/), plus storage, applicable transfer and taxes. The public addresses serve SSH and package installation. [Security group references](https://docs.aws.amazon.com/vpc/latest/userguide/security-group-rules.html) limit UDP 4040 to the workers and server over private IPv4.

## Before spending

From the repository root, use AWS CLI v2 with a profile authorized for this project. Verify the account locally. These commands read the regional quota and which zones offer the instance type.

```sh
aws configure list-profiles
export AWS_PROFILE=your-project-profile
export AWS_REGION=us-east-2
aws sts get-caller-identity --query Account --output text
aws service-quotas get-service-quota --service-code ec2 --quota-code L-1216C47A \
  --query Quota.Value --output text
aws ec2 describe-instance-type-offerings --location-type availability-zone \
  --filters Name=instance-type,Values=c7i.xlarge --query 'InstanceTypeOfferings[].Location' --output text
```

The account must be on the AWS **Paid plan**. The Free plan rejects `c7i.xlarge` at launch, and `terraform plan` cannot detect that. Check that `accountPlanType` is `PAID` first.

```sh
aws freetier get-account-plan-state --region us-east-1 --query accountPlanType --output text
```

Allow **12 free Standard On-Demand vCPUs** in that region. Terraform checks the [quota](https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/ec2-on-demand-instances.html) against 12. Subtract usage by existing instances yourself. Request an increase through Service Quotas if needed. An offering does not guarantee spare capacity on three racks.

Use an Ed25519 identity dedicated to this lab. Generate it once if needed. Load a passphrase-protected key into your SSH agent for batch mode.

```sh
ssh-keygen -t ed25519 -f "$HOME/.ssh/siege-lab"
ssh-add "$HOME/.ssh/siege-lab"
```

Instances terminate themselves 60 minutes after boot. Set `TF_VAR_shutdown_minutes` (30–180) before planning if the study includes long confirmation trials. The runner refuses to start a series that might outlast the timer.

Replace the account ID with the intended project account and choose an offered zone. The zone determines the Terraform region. Only the public key enters Terraform. SSH allows one operator IPv4 address.

```sh
export TF_VAR_account_id=123456789012
export TF_VAR_zone=us-east-2a
export TF_VAR_operator_cidr="$(curl -4fsS https://checkip.amazonaws.com)/32"
export TF_VAR_public_key="$(cat "$HOME/.ssh/siege-lab.pub")"
terraform -chdir=infra/aws init
terraform -chdir=infra/aws plan
```

## Launch and collect

Approving the apply starts billing. Keep this shell and local Terraform state until cleanup. If any step fails, including a partial apply, proceed to cleanup.

```sh
terraform -chdir=infra/aws apply
python3 -B tools/run_distributed_benchmark.py --key "$HOME/.ssh/siege-lab" --smoke --out build/aws-smoke
```

The [runner](../../tools/run_distributed_benchmark.py) checks live instance addresses, placement, zone and AMI against Terraform. It waits for cloud-init and pins each SSH host key through the [EC2 console output](https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/connection-prereqs-general.html). It sends selected CMake, C++ and Python files from one commit to all three instances over SSH and builds Release binaries with graphics off. The default is **Git HEAD**. Pass `--revision` with a full commit hash to keep a study fixed while other work continues. The controller scores with local Python and refuses to run if those files differ from that commit. Invocations with the same bundle reuse the same remote executables.

Once both 8-player checks pass, capture the full [independent-host study](../../research/BASELINE.md#independent-hosts). Use a fresh output path on every invocation.

```sh
python3 -B tools/run_distributed_benchmark.py --key "$HOME/.ssh/siege-lab" --out build/aws-full
```

Change the matrix with `--players`, `--workers`, `--ticks`, `--warmup` and `--repeats`. Add `--isolate` for long trials. Each trial then becomes its own series with separate ENA counters, and an early exit cannot push later trials out of step. `--server-receive-default BYTES` and `--server-send-default BYTES` temporarily change the default socket buffer sizes on the server only. Keep those experiments apart from the baseline. `--receive-bytes` enables `--send-batch`, `--drain-limit` and `--snapshot-format` for the [capacity study](../../research/CAPACITY.md). `--workers 4` runs two client processes on each worker machine.

```sh
python3 -B tools/run_distributed_benchmark.py --key "$HOME/.ssh/siege-lab" --out build/aws-long \
  --players 320 --ticks 18000 --isolate
python3 -B tools/ec2_summary.py build/aws-full build/aws-long --out build/aws-evidence
```

The [summary tool](../../tools/ec2_summary.py) prints tables and writes evidence without addresses or resource IDs. It stops if it finds any.

## Clean up

```sh
terraform -chdir=infra/aws destroy
terraform -chdir=infra/aws state list
```

Confirm the state is empty and no instances tagged `Project=siege-udp-lab` remain running. As a fallback, bootstrap schedules a [guest shutdown that terminates the instance](https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/Using_ChangingInstanceInitiatedShutdownBehavior.html) after 60 minutes by default. Bootstrap or the timer can fail. Always run destroy to remove the networking, key pair and placement group too.

## Read the evidence

The full series repeats 288, 320, 336 and 432 players three times with one worker, then two. Each trial has 60 warm-up and 600 measured ticks. A pass requires exact delivery and dispatch p99 strictly below 25 ms. Exit 1 preserves failed trials. Exit 2 signals a setup or collection error, including a lost SSH session or a capture timeout. The runner keeps what it collected and stops before the next series.

Keep `lab.json` with the archives for the commit, bundle hash and verified EC2 placement. Each `series-*` has a `report.html`, `results.jsonl`, role exits and raw captures. Compare worker send margins, clock shifts, receive queues and UDP drops at equal loads. Check each role's `before.txt` and `after.txt` for increases in [ENA allowance counters](https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/monitoring-network-performance-ena.html). Compare interface byte deltas over elapsed time with the [1.562 Gbps baseline](https://docs.aws.amazon.com/ec2/latest/instancetypes/co.html). Short runs can [use burst credits](https://docs.aws.amazon.com/AWSEC2/latest/UserGuide/ec2-instance-network-bandwidth.html). Repeat near the failure boundary under sustained load before claiming capacity.

For offline checks, use Terraform 1.7 or later with `terraform -chdir=infra/aws init -backend=false`, `terraform -chdir=infra/aws validate` and `terraform -chdir=infra/aws test`. The tests mock the provider. The headless CTest suite includes `udp_aws_study`, which uses local UDP sockets and simulates AWS and SSH.
