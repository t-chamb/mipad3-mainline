#!/bin/bash
# Boot a spike image variant from whatever state the tablet is in (fastboot or a running
# spike): write it to recovery over the serial channel, restart, boot it.
# usage: boot-variant.sh IMAGE
set -u
[ -f "$(dirname "$0")/local.env" ] && . "$(dirname "$0")/local.env"
SER=${ANDROID_SERIAL:?set ANDROID_SERIAL to the adb and fastboot serial of the tablet}
W=/mnt/aosp/tmp/work; IMG=$1
sh_spike() { sudo -n python3 -I -u $W/spike-shell.py "$@"; }
in_fastboot() { timeout 5 fastboot devices 2>/dev/null | grep -q $SER; }
if in_fastboot; then timeout 20 fastboot -s $SER oem reboot-recovery >/dev/null 2>&1; fi
sh_spike --wait 90 --timeout 20 'uname -r' >/dev/null 2>&1
sh_spike --wait 10 --timeout 90 --upload $IMG recovery '!cappu-helper restart || echo b > /proc/sysrq-trigger' 2>&1 | grep -E 'upload' | cut -c1-140
sleep 4; until in_fastboot; do sleep 2; done
timeout 20 fastboot -s $SER oem reboot-recovery >/dev/null 2>&1
sh_spike --wait 90 --timeout 20 'cat /proc/uptime' 2>&1 | tail -1
