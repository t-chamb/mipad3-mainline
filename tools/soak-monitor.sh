#!/bin/bash
# Host side of a soak: every 2 minutes ask the tablet whether anything happened, stop
# at the first event or after HOURS. usage: soak-monitor.sh LABEL HOURS, where the soak
# writes to /data/local/tmp/LABEL (a full path to that directory works as well)
N=10.77.0.2:5555; case $1 in /*) D=$1 ;; *) D=/data/local/tmp/$1 ;; esac; end=$((SECONDS + $2 * 3600)); lastup=0; miss=0
while [ $SECONDS -lt $end ]; do
  o=$(timeout 25 adb -s $N shell "cut -d. -f1 /proc/uptime; ls -d /data/local/tmp/hang-2* /data/local/tmp/stall-2* 2>/dev/null | wc -l; grep -c '^==' $D/hwr-watch.log; grep -c . $D/ovl-watch.log; ps -A -o ARGS | grep -c "[a]ndroid-ui-stress"; cat /sys/class/power_supply/bq27520-0/capacity; tail -1 $D/ui-stress.log" 2>/dev/null | tr -d '\r')
  set -- $(echo "$o" | head -6)
  if [ $# -lt 6 ]; then
    miss=$((miss+1)); timeout 5 adb connect $N >/dev/null 2>&1
    [ $miss -ge 6 ] && { echo "$(date +%T) EVENT: the tablet has not answered for $miss checks"; exit 1; }
    sleep 60; continue
  fi
  miss=0
  [ $1 -lt $lastup ] && { echo "$(date +%T) EVENT: the tablet restarted (uptime $lastup -> $1)"; exit 1; }
  lastup=$1
  [ $2 != 0 ] && { echo "$(date +%T) EVENT: $2 hang/stall capture(s)"; exit 1; }
  [ $3 != 0 ] && { echo "$(date +%T) EVENT: GPU recovery ($3)"; exit 1; }
  [ $4 != 0 ] && { echo "$(date +%T) EVENT: overlay watch wrote something"; exit 1; }
  [ $5 = 0 ] && { echo "$(date +%T) EVENT: the load script is gone; last line: $(echo "$o" | tail -1)"; exit 1; }
  [ $6 -lt 20 ] && { echo "$(date +%T) EVENT: battery at $6 %"; exit 1; }
  echo "$(date +%T) ok up ${1}s bat $6% | $(echo "$o" | tail -1)" > ${TMPDIR:-/tmp}/soak-monitor.last
  sleep 120
done
echo "$(date +%T) CLEAN: no event; $(cat ${TMPDIR:-/tmp}/soak-monitor.last)"
