#!/bin/sh
# trace-shm.sh OUTDIR: 3 s of GPU scheduler events while a terminal that draws on the CPU
# (GTK's cairo renderer) scrolls text, so that the only GPU work is the compositor's.
OUT=$1; mkdir -p $OUT; T=/sys/kernel/tracing
echo 0 > $T/tracing_on; echo > $T/trace; echo 40000 > $T/buffer_size_kb
echo mono > $T/trace_clock
for e in gpu_scheduler drm; do echo 1 > $T/events/$e/enable; done
loginctl unlock-sessions
U="sudo -u #1000 env XDG_RUNTIME_DIR=/run/user/1000 WAYLAND_DISPLAY=wayland-0 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus"
$U gdbus call --session --dest org.gnome.Mutter.DisplayConfig --object-path /org/gnome/Mutter/DisplayConfig --method org.freedesktop.DBus.Properties.Set org.gnome.Mutter.DisplayConfig PowerSaveMode "<0>" >/dev/null 2>&1
sleep 1
$U env GSK_RENDERER=cairo WAYLAND_DEBUG=1 timeout 12 kgx -e sh -c 'while :; do seq 1 400; sleep 0.01; done' > $OUT/client.log 2>&1 &
sleep 6
echo 1 > $T/tracing_on; sleep 3; echo 0 > $T/tracing_on
wait
cat $T/trace > $OUT/trace.txt
for e in gpu_scheduler drm; do echo 0 > $T/events/$e/enable; done
echo 1408 > $T/buffer_size_kb
wc -l $OUT/trace.txt $OUT/client.log | head -2
