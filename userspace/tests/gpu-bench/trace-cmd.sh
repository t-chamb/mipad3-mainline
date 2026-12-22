#!/bin/sh
# cappu-trace OUTDIR SETTLE RECORD CMD...: run CMD in the Phosh session, wait SETTLE seconds,
# record GPU scheduler and vblank events for RECORD seconds, then stop CMD.
OUT=$1; SETTLE=$2; REC=$3; shift 3; mkdir -p $OUT; T=/sys/kernel/tracing
echo 0 > $T/tracing_on; echo > $T/trace; echo 40000 > $T/buffer_size_kb; echo mono > $T/trace_clock
for e in gpu_scheduler drm; do echo 1 > $T/events/$e/enable; done
loginctl unlock-sessions
U="sudo -u #1000 env XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 MESA_LOADER_DRIVER_OVERRIDE=zink ZINK_DEBUG=rp"
$U gdbus call --session --dest org.gnome.Mutter.DisplayConfig --object-path /org/gnome/Mutter/DisplayConfig --method org.freedesktop.DBus.Properties.Set org.gnome.Mutter.DisplayConfig PowerSaveMode "<0>" >/dev/null 2>&1
sleep 1
$U timeout $((SETTLE + REC + 2)) "$@" > $OUT/client.log 2>&1 &
sleep $SETTLE
echo 1 > $T/tracing_on; sleep $REC; echo 0 > $T/tracing_on
wait
cat $T/trace > $OUT/trace.txt
for e in gpu_scheduler drm; do echo 0 > $T/events/$e/enable; done
echo 1408 > $T/buffer_size_kb
wc -l < $OUT/trace.txt
