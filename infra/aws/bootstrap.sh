#!/bin/bash
set -euo pipefail
trap 'echo SIEGE_BOOT_FAILED >/dev/console' ERR

# Fallback for an interrupted study. Terraform still owns cleanup of the VPC.
# Terraform renders the number of minutes. The runner reads the deadline file.
systemd-run --unit=siege-shutdown --on-active=${shutdown_minutes}m /usr/bin/systemctl poweroff
awk '{print int($1) + ${shutdown_minutes} * 60}' /proc/uptime >/run/siege-deadline

# Ubuntu would otherwise start package updates in the background during trials.
systemctl mask --now apt-daily.timer apt-daily-upgrade.timer apt-daily.service \
    apt-daily-upgrade.service unattended-upgrades.service
export DEBIAN_FRONTEND=noninteractive
apt-get -o Acquire::Retries=3 -o DPkg::Lock::Timeout=120 update
apt-get -o Acquire::Retries=3 -o DPkg::Lock::Timeout=120 -y install --no-install-recommends cmake make g++ python3 ethtool chrony
%{ if link_test ~}
apt-get -o Acquire::Retries=3 -o DPkg::Lock::Timeout=120 -y install --no-install-recommends iperf3
systemctl disable --now iperf3.service || true
%{ endif ~}
echo 'server 169.254.169.123 prefer iburst minpoll 4 maxpoll 4' >/etc/chrony/sources.d/ec2.sources
systemctl restart chrony
chronyc waitsync 60 0.01 0 2
systemctl stop snapd.socket snapd.service || true

# Pin each instance's SSH host key through the authenticated EC2 console API.
printf 'SIEGE_READY %s\n' "$(cut -d' ' -f1,2 /etc/ssh/ssh_host_ed25519_key.pub)" >/dev/console
