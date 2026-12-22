#!/bin/sh
# trace-gears.sh OUTDIR [VAR=VALUE ...]: es2gears_wayland full screen for 9 s; after 4 s to
# settle, 3 s of GPU scheduler, fence-wait and vblank events are recorded (OUTDIR/trace.txt),
# plus the client's Wayland protocol log.
OUT=$1; shift; mkdir -p $OUT; T=/sys/kernel/tracing
echo 0 > $T/tracing_on; echo > $T/trace; echo 40000 > $T/buffer_size_kb
echo mono > $T/trace_clock
for e in gpu_scheduler dma_fence/dma_fence_wait_start dma_fence/dma_fence_wait_end drm; do echo 1 > $T/events/$e/enable; done
loginctl unlock-sessions
U="sudo -u #1000 env XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1 MESA_LOADER_DRIVER_OVERRIDE=zink ZINK_DEBUG=rp"
$U gdbus call --session --dest org.gnome.Mutter.DisplayConfig --object-path /org/gnome/Mutter/DisplayConfig --method org.freedesktop.DBus.Properties.Set org.gnome.Mutter.DisplayConfig PowerSaveMode "<0>" >/dev/null 2>&1
sleep 1
$U env WAYLAND_DEBUG=1 "$@" timeout 9 stdbuf -oL es2gears_wayland -fullscreen > $OUT/client.log 2>&1 &
sleep 4                      # let it settle, then record 3 s
echo 1 > $T/tracing_on; sleep 3; echo 0 > $T/tracing_on
wait
cat $T/trace > $OUT/trace.txt
for e in gpu_scheduler dma_fence/dma_fence_wait_start dma_fence/dma_fence_wait_end drm; do echo 0 > $T/events/$e/enable; done
echo 1408 > $T/buffer_size_kb
pgrep -x phoc > $OUT/phoc.pid; grep -i fps $OUT/client.log | tail -2
wc -l $OUT/trace.txt $OUT/client.log | head -2; grep -c "overrun\|LOST" $OUT/trace.txt
