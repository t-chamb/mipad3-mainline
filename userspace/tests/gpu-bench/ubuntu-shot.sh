#!/bin/bash
# ubuntu-shot.sh NAME: a screenshot of the tablet's Phosh session (wakes the output, unlocks the
# session, asks Phosh's org.gnome.Shell.Screenshot), copied to $OUT/shots/NAME.png (OUT:
# /mnt/aosp/logs/bench).
set -euo pipefail
N=${1:?name}
B=$(dirname "$(readlink -f "$0")")
OUT=${OUT:-/mnt/aosp/logs/bench}/shots
mkdir -p "$OUT"
O=(-o BatchMode=yes -o ConnectTimeout=5 -o UserKnownHostsFile=$B/known_hosts.mipad3 -o HostKeyAlias=mipad3-ubuntu)
U="sudo -u \\#1000 env XDG_RUNTIME_DIR=/run/user/1000 DBUS_SESSION_BUS_ADDRESS=unix:path=/run/user/1000/bus"
ssh "${O[@]}" root@10.77.0.2 "loginctl unlock-sessions
$U gdbus call --session --dest org.gnome.Mutter.DisplayConfig --object-path /org/gnome/Mutter/DisplayConfig --method org.freedesktop.DBus.Properties.Set org.gnome.Mutter.DisplayConfig PowerSaveMode '<0>' >/dev/null 2>&1 || true
sleep 1
rm -f /tmp/cappu-shot.png
$U gdbus call --session --dest org.gnome.Shell.Screenshot --object-path /org/gnome/Shell/Screenshot --method org.gnome.Shell.Screenshot.Screenshot false false /tmp/cappu-shot.png" < /dev/null
scp -q "${O[@]}" root@10.77.0.2:/tmp/cappu-shot.png "$OUT/$N.png" < /dev/null
python3 -c "import struct,sys; d=open(sys.argv[1],'rb').read(24); print(sys.argv[1], 'png %dx%d' % struct.unpack('>II', d[16:24]))" "$OUT/$N.png"
