#!/bin/bash
# tablet-driver.sh: try a build of the PowerVR Vulkan driver on the tablet without installing
# it. The driver goes to /tmp/pvrtest/LABEL (a RAM disk, gone at the next boot) with a loader
# manifest of its own; only the programs started here with VK_DRIVER_FILES use it.
#
#   tablet-driver.sh push LABEL DRIVER.so   copy the driver over, write its manifest
#   tablet-driver.sh awake SECONDS          hold off suspend on the tablet for that long
#   tablet-driver.sh fillbench LABEL        bench/fillbench with that driver -> bench/rt/fillbench-LABEL.txt
#   tablet-driver.sh rendertest LABEL       bench/rendertest with that driver -> bench/rt/LABEL/
#   tablet-driver.sh sh LABEL CMD...        any command in the user's session with that driver
#   tablet-driver.sh deqp-push DEQP_DIR CASES   deqp-vk, its data and the case list -> /var/tmp/pvrtest-deqp
#   tablet-driver.sh deqp-start LABEL       run the case list with that driver, detached (hours)
#   tablet-driver.sh deqp-status LABEL      how far it is
#   tablet-driver.sh deqp-fetch LABEL       results -> bench/rt/deqp-LABEL.tsv
#   tablet-driver.sh clean                  remove everything this script put on the tablet
set -euo pipefail
B=$(dirname "$(readlink -f "$0")")
T=root@10.77.0.2
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile="$B/known_hosts.mipad3" -o HostKeyAlias=mipad3-ubuntu)
SCP=(scp -q -o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile="$B/known_hosts.mipad3" -o HostKeyAlias=mipad3-ubuntu)
R=/tmp/pvrtest
D=/var/tmp/pvrtest-deqp
# the user's session, zink on the PowerVR Vulkan driver named by the manifest
# (the label "installed" stands for whatever driver the system has: no manifest is named)
env_for() {
  local icd="VK_DRIVER_FILES=$R/$1.json"
  [ "$1" = installed ] && icd=
  echo "sudo -u \\#1000 env XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 ZINK_DEBUG=rp $icd"
}
cmd=$1; shift
case $cmd in
push)
  label=$1 so=$2
  "${SSH[@]}" $T "mkdir -p $R/$label && printf '{\n \"ICD\": {\n  \"api_version\": \"1.2.0\",\n  \"library_path\": \"$R/$label/libvulkan_powervr_mesa.so\"\n },\n \"file_format_version\": \"1.0.1\"\n}\n' > $R/$label.json" < /dev/null
  "${SCP[@]}" "$so" $T:$R/$label/libvulkan_powervr_mesa.so < /dev/null
  "${SSH[@]}" $T "chmod -R a+rX $R; sha256sum $R/$label/libvulkan_powervr_mesa.so" < /dev/null
  sha256sum "$so"
  ;;
awake)
  "${SSH[@]}" $T "systemd-run --quiet --unit=pvrtest-awake --collect systemd-inhibit --what=sleep:idle --who=pvrtest --why='GPU driver tests' sleep $1; systemd-inhibit --list --no-pager | grep pvrtest" < /dev/null
  ;;
fillbench)
  label=$1; mkdir -p "$B/rt"
  "${SCP[@]}" "$B/fillbench" $T:$R/fillbench < /dev/null
  "${SSH[@]}" $T "chmod a+rx $R/fillbench; $(env_for $label) timeout 170 $R/fillbench /dev/dri/renderD128 1536 2048 20 2>&1" < /dev/null | tee "$B/rt/fillbench-$label.txt"
  ;;
rendertest)
  label=$1; mkdir -p "$B/rt/$label"
  "${SCP[@]}" "$B/rendertest" $T:$R/rendertest < /dev/null
  "${SSH[@]}" $T "chmod a+rx $R/rendertest; rm -rf $R/out-$label; mkdir -p $R/out-$label; chown 1000 $R/out-$label; $(env_for $label) timeout 170 $R/rendertest $R/out-$label /dev/dri/renderD128 > $R/out-$label.txt 2> $R/out-$label.err; echo exit=\$?; cat $R/out-$label.err" < /dev/null
  rm -f "$B/rt/$label"/*.rgba
  "${SCP[@]}" "$T:$R/out-$label/*.rgba" "$B/rt/$label/" < /dev/null
  "${SCP[@]}" "$T:$R/out-$label.txt" "$B/rt/$label.txt" < /dev/null
  wc -l < "$B/rt/$label.txt"
  ;;
sh)
  label=$1; shift
  "${SSH[@]}" $T "$(env_for $label) $*" < /dev/null
  ;;
deqp-push)
  dir=$1 cases=$2
  "${SSH[@]}" $T "mkdir -p $D && df -h /var/tmp | tail -1" < /dev/null
  tar -C "$dir" -cf - deqp-vk vulkan | "${SSH[@]}" $T "tar -C $D -xf -"
  "${SCP[@]}" "$B/deqp-batch.py" "$cases" $T:$D/ < /dev/null
  "${SSH[@]}" $T "mv $D/$(basename "$cases") $D/cases.txt; chown -R 1000 $D; du -sh $D; wc -l < $D/cases.txt" < /dev/null
  ;;
deqp-start)
  label=$1
  "${SSH[@]}" $T "cd $D && rm -f $label.tsv $label.log && $(env_for $label) setsid nohup python3 $D/deqp-batch.py $D $D/cases.txt $D/$label.tsv 180 > $D/$label.log 2>&1 < /dev/null & sleep 2; pgrep -f deqp-batch.py | head -1" < /dev/null
  ;;
deqp-status)
  label=$1
  "${SSH[@]}" $T "tail -n 2 $D/$label.log; wc -l < $D/$label.tsv; pgrep -f '[d]eqp-batch.py' > /dev/null && echo running || echo not-running" < /dev/null
  ;;
deqp-fetch)
  label=$1; mkdir -p "$B/rt"
  "${SCP[@]}" $T:$D/$label.tsv "$B/rt/deqp-$label.tsv" < /dev/null
  "${SCP[@]}" $T:$D/$label.log "$B/rt/deqp-$label.log" < /dev/null
  cut -f2 "$B/rt/deqp-$label.tsv" | sort | uniq -c
  ;;
clean)
  "${SSH[@]}" $T "systemctl stop pvrtest-awake 2>/dev/null; rm -rf $R $D; ls -d $R $D 2>&1 | head -2" < /dev/null
  ;;
*) echo "usage: see the head of $0" >&2; exit 2;;
esac
