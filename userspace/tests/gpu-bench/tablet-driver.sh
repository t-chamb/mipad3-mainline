#!/bin/bash
# tablet-driver.sh: try a build of the PowerVR Vulkan driver on the tablet without installing
# it. The driver goes to /tmp/pvrtest/LABEL (a RAM disk, gone at the next boot) with a loader
# manifest of its own; only the programs started here with VK_DRIVER_FILES use it.
#
#   tablet-driver.sh push LABEL DRIVER.so [LIBDIR]   copy the driver over, write its manifest;
#                                           with LIBDIR (the lib/aarch64-linux-gnu of an unpacked
#                                           mesa-cappu package) also its EGL, gallium (zink) and gbm
#                                           libraries to /tmp/pvrtest/LABEL/lib, which the GL
#                                           programs started here load first (LD_LIBRARY_PATH)
#   tablet-driver.sh awake SECONDS          hold off suspend on the tablet for that long
#   tablet-driver.sh fillbench LABEL        bench/fillbench with that driver -> bench/rt/fillbench-LABEL.txt
#   tablet-driver.sh rendertest LABEL       bench/rendertest with that driver -> bench/rt/LABEL/
#   tablet-driver.sh sh LABEL CMD...        any command in the user's session with that driver
#   tablet-driver.sh deqp-push DEQP_DIR CASES   deqp-vk, its data and the case list -> /var/tmp/pvrtest-deqp
#   tablet-driver.sh deqp-start LABEL       run the case list with that driver, detached (hours)
#   tablet-driver.sh deqp-status LABEL      how far it is
#   tablet-driver.sh deqp-fetch LABEL       results -> bench/rt/deqp-LABEL.tsv
#   tablet-driver.sh gles-push MODULE BUILD CASES   deqp-MODULE (gles2, gles3 or gles31) from the
#                                           build-deqp-gles.sh build dir BUILD, its data and the case
#                                           list -> /var/tmp/pvrtest-gles/MODULE
#   tablet-driver.sh gles-start LABEL MODULE   that case list through zink on that driver, detached
#   tablet-driver.sh gles-status LABEL MODULE  how far it is
#   tablet-driver.sh gles-fetch LABEL MODULE   results -> bench/rt/gles-MODULE-LABEL.tsv
#   tablet-driver.sh clean                  end the awake hold; the drivers in /tmp/pvrtest go at the
#                                           next boot, /var/tmp/pvrtest-deqp and pvrtest-gles stay for the next run
#                                           (systemd-tmpfiles removes it after 30 days unused)
set -euo pipefail
B=$(dirname "$(readlink -f "$0")")
T=root@10.77.0.2
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile="$B/known_hosts.mipad3" -o HostKeyAlias=mipad3-ubuntu)
SCP=(scp -q -o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile="$B/known_hosts.mipad3" -o HostKeyAlias=mipad3-ubuntu)
R=/tmp/pvrtest
D=/var/tmp/pvrtest-deqp
G=/var/tmp/pvrtest-gles
# the GLES tests render into 256x256 pbuffers through EGL_MESA_platform_surfaceless (as in
# Mesa's own CI for surfaceless GLES runs). They dlopen() libEGL.so and libGLESv2.so, the
# names only the -dev packages install: $G/lib holds those two names as links to libglvnd's
# libraries, for the test runs alone (LD_LIBRARY_PATH).
GLES_ARGS="--deqp-surface-type=pbuffer --deqp-gl-config-name=rgba8888d24s8ms0 --deqp-surface-width=256 --deqp-surface-height=256 --deqp-visibility=hidden"
# the user's session, zink on the PowerVR Vulkan driver named by the manifest
# (the label "installed" stands for whatever driver the system has: no manifest is named)
env_for() {
  local icd="VK_DRIVER_FILES=$R/$1.json LD_LIBRARY_PATH=$R/$1/lib"
  [ "$1" = installed ] && icd=
  echo "sudo -u \\#1000 env XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 ZINK_DEBUG=rp $icd"
}
cmd=$1; shift
case $cmd in
push)
  label=$1 so=$2
  "${SSH[@]}" $T "mkdir -p $R/$label && printf '{\n \"ICD\": {\n  \"api_version\": \"1.2.0\",\n  \"library_path\": \"$R/$label/libvulkan_powervr_mesa.so\"\n },\n \"file_format_version\": \"1.0.1\"\n}\n' > $R/$label.json" < /dev/null
  "${SCP[@]}" "$so" $T:$R/$label/libvulkan_powervr_mesa.so < /dev/null
  if [ -n "${3:-}" ]; then
    gal=$(cd "$3" && ls libgallium-*.so | head -1)
    gl=(libEGL_mesa.so.0 "$gal" libgbm.so.1)
    "${SSH[@]}" $T "mkdir -p $R/$label/lib && rm -f $R/$label/lib/*" < /dev/null
    "${SCP[@]}" "${gl[@]/#/$3/}" $T:$R/$label/lib/ < /dev/null
  fi
  "${SSH[@]}" $T "chmod -R a+rX $R; sha256sum $R/$label/libvulkan_powervr_mesa.so $R/$label/lib/* 2>/dev/null" < /dev/null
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
  "${SSH[@]}" $T "chmod a+rx $R/rendertest; mkdir -p $R/out-$label; rm -f $R/out-$label/*.rgba; chown 1000 $R/out-$label; $(env_for $label) timeout 170 $R/rendertest $R/out-$label /dev/dri/renderD128 > $R/out-$label.txt 2> $R/out-$label.err; echo exit=\$?; cat $R/out-$label.err" < /dev/null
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
  # only the test run goes to the background, with all of its output in the log: a
  # background list ("a && b &") would keep ssh's channel open until the run ends
  "${SSH[@]}" $T "cd $D && rm -f $label.tsv $label.log || exit 1; $(env_for $label) setsid nohup python3 $D/deqp-batch.py $D $D/cases.txt $D/$label.tsv 180 > $D/$label.log 2>&1 < /dev/null & sleep 2; pgrep -f deqp-batch.py | head -1" < /dev/null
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
gles-push)
  m=$1 build=$2 cases=$3
  case $m in gles2|gles3|gles31) ;; *) echo "no module $m" >&2; exit 2;; esac
  "${SSH[@]}" $T "mkdir -p $G/$m && df -h /var/tmp | tail -1" < /dev/null
  tar -C "$build/modules/$m" -cf - "deqp-$m" "$m" | "${SSH[@]}" $T "tar -C $G/$m -xf -"
  "${SCP[@]}" "$B/deqp-batch.py" $T:$G/ < /dev/null
  "${SCP[@]}" "$cases" $T:$G/$m/cases.txt < /dev/null
  "${SSH[@]}" $T "mkdir -p $G/lib && ln -sfn /usr/lib/aarch64-linux-gnu/libEGL.so.1 $G/lib/libEGL.so && ln -sfn /usr/lib/aarch64-linux-gnu/libGLESv2.so.2 $G/lib/libGLESv2.so; chown -R 1000 $G; du -sh $G/$m; wc -l < $G/$m/cases.txt" < /dev/null
  ;;
gles-start)
  label=$1 m=$2
  # as deqp-start: only the test run goes to the background
  "${SSH[@]}" $T "cd $G/$m && rm -f $label.tsv $label.log || exit 1; $(env_for $label) LD_LIBRARY_PATH=$R/$label/lib:$G/lib DEQP_BIN=./deqp-$m DEQP_ARGS='$GLES_ARGS' setsid nohup python3 $G/deqp-batch.py $G/$m $G/$m/cases.txt $G/$m/$label.tsv 180 > $G/$m/$label.log 2>&1 < /dev/null & sleep 2; pgrep -f deqp-batch.py | head -1" < /dev/null
  ;;
gles-status)
  label=$1 m=$2
  "${SSH[@]}" $T "tail -n 2 $G/$m/$label.log; wc -l < $G/$m/$label.tsv; pgrep -f '[d]eqp-batch.py' > /dev/null && echo running || echo not-running" < /dev/null
  ;;
gles-fetch)
  label=$1 m=$2; mkdir -p "$B/rt"
  "${SCP[@]}" $T:$G/$m/$label.tsv "$B/rt/gles-$m-$label.tsv" < /dev/null
  "${SCP[@]}" $T:$G/$m/$label.log "$B/rt/gles-$m-$label.log" < /dev/null
  cut -f2 "$B/rt/gles-$m-$label.tsv" | sort | uniq -c
  ;;
clean)
  "${SSH[@]}" $T "systemctl stop pvrtest-awake 2>/dev/null; du -sh $R $D $G 2>/dev/null" < /dev/null
  ;;
*) echo "usage: see the head of $0" >&2; exit 2;;
esac
