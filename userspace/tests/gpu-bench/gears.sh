#!/bin/sh
# gears.sh SECONDS [VAR=VALUE ...]: es2gears_wayland full screen in the Phosh session, frames per second
T=$1; shift
gdbus call --session --dest org.gnome.Mutter.DisplayConfig --object-path /org/gnome/Mutter/DisplayConfig --method org.freedesktop.DBus.Properties.Set org.gnome.Mutter.DisplayConfig PowerSaveMode "<0>" >/dev/null 2>&1
env "$@" timeout $T stdbuf -oL es2gears_wayland -fullscreen 2>&1 | grep -i "fps\|renderer\|error\|fail" | tr '\n' ';'
echo
