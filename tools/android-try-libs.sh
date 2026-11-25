#!/bin/bash
# Run a command on the tablet with other vendor libraries, without touching what the
# running system uses: the libraries are bind-mounted in a mount namespace of their own
# that goes away with the command (made private first: Android's mounts are shared, and
# without that the bind mounts show up for everybody). For trying a rebuilt graphics driver with a test
# program before SurfaceFlinger has to start with it.
# usage: android-try-libs.sh DIR 'COMMAND'     (DIR: a Mesa out-android directory)
A="adb -s ${ADB_ADDR:-10.77.0.2:5555}"; D=${1:?out-android directory}; shift
T=/data/local/tmp/try-libs
$A shell "mkdir -p $T" && $A push $D/libvulkan_powervr_mesa.so $D/libgallium_dri.so $D/libEGL.so $D/libGLESv2.so $T/ >/dev/null || exit 1
$A shell "chmod 644 $T/*.so; unshare -m sh -c 'mount -o rprivate none / && mount -o bind $T/libvulkan_powervr_mesa.so /vendor/lib64/hw/vulkan.powervr.so && mount -o bind $T/libgallium_dri.so /vendor/lib64/libgallium_dri.so && mount -o bind $T/libEGL.so /vendor/lib64/egl/libEGL_mesa.so && mount -o bind $T/libGLESv2.so /vendor/lib64/egl/libGLESv2_mesa.so && $*'"
