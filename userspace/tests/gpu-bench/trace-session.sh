#!/bin/sh
# trace-session.sh OUTDIR [es2gears option ...]: es2gears_wayland in whatever Wayland session
# is running, with GPU scheduler, fence-wait and vblank events recorded for 3 s.
OUT=$1; shift; mkdir -p $OUT; T=/sys/kernel/tracing
EV="gpu_scheduler dma_fence/dma_fence_wait_start dma_fence/dma_fence_wait_end drm"
echo 0 > $T/tracing_on; echo > $T/trace; echo 40000 > $T/buffer_size_kb
echo mono > $T/trace_clock
for e in $EV; do echo 1 > $T/events/$e/enable; done
loginctl unlock-sessions
U="sudo -u #1000 env -u MESA_LOADER_DRIVER_OVERRIDE XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus"
$U gdbus call --session --dest org.gnome.Mutter.DisplayConfig --object-path /org/gnome/Mutter/DisplayConfig --method org.freedesktop.DBus.Properties.Set org.gnome.Mutter.DisplayConfig PowerSaveMode "<0>" >/dev/null 2>&1
sleep 1
$U gnome-session-inhibit --inhibit idle timeout 9 stdbuf -oL es2gears_wayland "$@" > $OUT/client.log 2>&1 &
sleep 4                      # let it settle, then record 3 s
echo 1 > $T/tracing_on; sleep 3; echo 0 > $T/tracing_on
wait
cat $T/trace > $OUT/trace.txt
for e in $EV; do echo 0 > $T/events/$e/enable; done
echo 1408 > $T/buffer_size_kb
grep -i fps $OUT/client.log | tail -2
wc -l < $OUT/trace.txt; grep -c "overrun\|LOST" $OUT/trace.txt
