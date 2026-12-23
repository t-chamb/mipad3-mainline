#!/bin/bash
# Ubuntu 26.04 arm64 root file system for the Mi Pad 3's "linux_root" volume: an ext4
# image built on the host from Ubuntu's own ubuntu-base tarball, packages installed in
# a chroot under qemu-user (binfmt). The kernel is the one in the boot image (no
# modules), started by cappu-helper's "Linux" menu entry, which mounts the volume and
# runs /sbin/init. Run as root.
# usage: build-rootfs.sh [stage]     stages: base (default), then "shell" for a chroot
# IMG, MNT, SIZE (MiB) and PKGLIST can be set to build an image somewhere else, and
# RAMLIST to take the firmware list from another place.
# USERNAME, PUBKEY and PASSWORD must be set: the user made on the image (uid 1000), the
# public ssh key put in for that user and root, and the user's first password (Phosh
# unlocks with it on a number pad, so digits are the practical choice; change it later).
# TIMEZONE (default Etc/UTC) is a name under /usr/share/zoneinfo.
# GST_OUT (default /ssd/tmp/gst-build/out) is where gst-good/build-gst-good.sh left the
# patched GStreamer plugins and their SHA256SUMS; PHOC_OUT (default
# /ssd/tmp/cappu-perf/phoc/out) the same for phoc/build-phoc.sh and the patched phoc.
# The tuning in files/tuning.list goes onto a running system with apply-tuning.sh.
set -eu
W=/mnt/aosp/tmp/work/linux
IMG=${IMG:-$W/root.img}; MNT=${MNT:-$W/mnt}; SIZE=${SIZE:-10240}
TAR=$W/dl/ubuntu-base-26.04.1-base-arm64.tar.gz
# the firmware of the stock system (Wi-Fi, its NVRAM file, Bluetooth patch RAM, GPU) under
# the names the kernel asks for: the "file /lib/firmware" lines of the ramdisk list that
# tools/mkandroid-bootimg.sh writes
RAMLIST=${RAMLIST:-/mnt/aosp/mainline/mipad3-dts/spike/android-ramdisk.list}

up() {
  mkdir -p $MNT; mountpoint -q $MNT || mount -o loop $IMG $MNT
  for d in proc sys dev dev/pts; do mountpoint -q $MNT/$d || mount --bind /$d $MNT/$d; done
  grep -v "^#" /etc/resolv.conf > $MNT/etc/resolv.conf.build
  [ -L $MNT/etc/resolv.conf ] && mv $MNT/etc/resolv.conf $MNT/etc/resolv.conf.link
  cp $MNT/etc/resolv.conf.build $MNT/etc/resolv.conf
  printf '#!/bin/sh\nexit 101\n' > $MNT/usr/sbin/policy-rc.d; chmod 755 $MNT/usr/sbin/policy-rc.d
}
down() {
  set +e
  rm -f $MNT/usr/sbin/policy-rc.d $MNT/etc/resolv.conf.build
  if [ -e $MNT/etc/resolv.conf.link ]; then rm -f $MNT/etc/resolv.conf; mv $MNT/etc/resolv.conf.link $MNT/etc/resolv.conf; fi
  for d in dev/pts dev sys proc; do mountpoint -q $MNT/$d && umount $MNT/$d; done
  sync; mountpoint -q $MNT && umount $MNT
}
trap down EXIT
cr() { chroot $MNT /usr/bin/env -i HOME=/root TERM=xterm PATH=/usr/sbin:/usr/bin:/sbin:/bin DEBIAN_FRONTEND=noninteractive LC_ALL=C "$@"; }

if [ "${1:-base}" = shell ]; then up; cr /bin/bash -c "${2:-bash}"; exit; fi
USERNAME=${USERNAME:?set USERNAME}; PUBKEY=${PUBKEY:?set PUBKEY to an ssh public key file}
PASSWORD=${PASSWORD:?set PASSWORD}
TIMEZONE=${TIMEZONE:-Etc/UTC}

if [ ! -e $IMG ]; then
  truncate -s ${SIZE}M $IMG
  mkfs.ext4 -q -L linux_root -m 1 $IMG
  mkdir -p $MNT; mount -o loop $IMG $MNT
  tar -xzf $TAR -C $MNT --numeric-owner
  umount $MNT
fi
up

# Packages a Wi-Fi-only tablet has no use for and that come in only as recommended
# packages: ModemManager and cellbroadcastd (no modem), fwupd with its hourly refresh
# (LK boots this tablet; nothing on it is updatable), switcheroo-control (one GPU),
# whoopsie and apport (systemd-coredump keeps crashes here). Each one ran as a daemon or
# on a timer. An APT pin below zero keeps them out of the image and out of later upgrades;
# the file says more. It goes in before the first install.
install -D -m 644 $W/files/apt-cappu-not-wanted.pref $MNT/etc/apt/preferences.d/cappu-not-wanted.pref

cr apt-get update
cr apt-get -y dist-upgrade
cr apt-get -y install systemd-sysv udev dbus dbus-user-session sudo openssh-server locales tzdata \
  network-manager wpasupplicant iw rfkill bluez iproute2 iputils-ping ca-certificates curl \
  lvm2 e2fsprogs kmod nano less psmisc procps usbutils pciutils htop file \
  systemd-zram-generator systemd-timesyncd polkitd \
  libgl1-mesa-dri mesa-vulkan-drivers libegl1 libgles2 libgbm1 vulkan-tools mesa-utils kmscube \
  libinput-tools evtest alsa-utils fonts-noto-core fonts-noto-color-emoji
# the shell: Phosh with its compositor and on-screen keyboard, and a few applications
cr apt-get -y install phosh phoc squeekboard phosh-mobile-settings gnome-console gnome-control-center \
  gnome-settings-daemon nautilus gnome-text-editor epiphany-browser gnome-system-monitor \
  adwaita-icon-theme xdg-user-dirs gvfs upower
# two more sessions beside Phosh, chosen at GDM's login screen:
#   Ubuntu   the desktop (GNOME Shell). Without the recommended packages: those bring
#            snapd, Firefox as a snap, cloud-init, CUPS and apport.
#   Lomiri   the touch desktop (Mir). Its keyboard segfaults without a language package,
#            and the shell is bound to the keyboard's unit, so it restarts with it.
cr apt-get -y install --no-install-recommends ubuntu-desktop-minimal
cr apt-get -y install --no-install-recommends lomiri lomiri-desktop-session mir-platform-graphics-gbm-kms \
  lomiri-keyboard lomiri-keyboard-english lomiri-keyboard-emoji lomiri-polkit-agent
# for looking at problems on the tablet itself
cr apt-get -y install --no-install-recommends strace gdb systemd-coredump wlr-randr

# --- settings -------------------------------------------------------------------
echo mipad3 > $MNT/etc/hostname
printf '127.0.0.1 localhost\n127.0.1.1 mipad3\n::1 localhost ip6-localhost ip6-loopback\n' > $MNT/etc/hosts
echo 'LABEL=linux_root / ext4 noatime,errors=remount-ro 0 0' > $MNT/etc/fstab
cr ln -sf /usr/share/zoneinfo/$TIMEZONE /etc/localtime
echo $TIMEZONE > $MNT/etc/timezone
sed -i 's/^# *en_US.UTF-8 UTF-8/en_US.UTF-8 UTF-8/' $MNT/etc/locale.gen
cr locale-gen
echo 'LANG=en_US.UTF-8' > $MNT/etc/default/locale

cr id $USERNAME > /dev/null 2>&1 || cr useradd -m -u 1000 -s /bin/bash -G sudo,video,render,input,audio,netdev,plugdev,bluetooth,dialout $USERNAME
echo "$USERNAME:$PASSWORD" | cr chpasswd
install -d -m 700 -o 1000 -g 1000 $MNT/home/$USERNAME/.ssh
install -m 600 -o 1000 -g 1000 $PUBKEY $MNT/home/$USERNAME/.ssh/authorized_keys
install -d -m 700 $MNT/root/.ssh; install -m 600 $PUBKEY $MNT/root/.ssh/authorized_keys
cr ssh-keygen -A

# firmware: the same files the boot image carries (Wi-Fi, Bluetooth, GPU)
grep -E '^file /lib/firmware' $RAMLIST | while read -r _ dst src _; do
  install -D -m 644 "$src" "$MNT/usr$dst"
done

# the USB network link the boot helper sets up (host 10.77.0.1): keep its address
install -d $MNT/etc/NetworkManager/system-connections
cat > $MNT/etc/NetworkManager/system-connections/usb0.nmconnection <<'E'
[connection]
id=usb0
type=ethernet
interface-name=usb0
autoconnect=true

[ipv4]
method=manual
address1=10.77.0.2/24
never-default=true

[ipv6]
method=link-local
E
chmod 600 $MNT/etc/NetworkManager/system-connections/usb0.nmconnection
printf '[main]\nplugins=keyfile\n[ifupdown]\nmanaged=true\n[device]\nwifi.scan-rand-mac-address=no\n' > $MNT/etc/NetworkManager/conf.d/cappu.conf

# GPU: there is no Gallium driver for this PowerVR; GLES is zink on the Vulkan driver,
# which hides the GPU unless told otherwise (same setting as the Android build).
#
# MESA_LOADER_DRIVER_OVERRIDE=zink must NOT be set here. Mesa's loader picks zink for the
# "powervr" kernel driver by itself, and for the display controller (mediatek-drm, which
# has no GPU) it picks kmsro, which renders on the PowerVR and scans out from dumb
# buffers. With the override, GBM on the display device is zink too, zink finds no Vulkan
# device for it, and anything that opens the display device to render fails: mutter (GDM,
# the Ubuntu session) reports "No GPUs found", Mir finds no display.
#
# wlroots (phoc) is pointed at the render device. It also ran without this, through
# kmsro, at the same frame rate, so this is not required.
# The two WLR_ lines are in /etc/environment for the Phosh session that GDM starts.
install -d $MNT/etc/environment.d
cat > $MNT/etc/environment.d/50-cappu-gpu.conf <<'E'
PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1
ZINK_DEBUG=rp
E
cat >> $MNT/etc/environment <<'E'
PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1
ZINK_DEBUG=rp
WLR_RENDER_DRM_DEVICE=/dev/dri/renderD128
WLR_RENDERER=gles2
E

# The same for phosh.service, which starts Phosh without a login screen (not enabled, kept
# for tests): files/phosh-service-cappu.conf, installed with the tuning below, so that
# apply-tuning.sh brings a running system to the same file.

# Mesa with the PowerVR changes, built by build-mesa.sh (the newest package there is). It
# goes in beside Ubuntu's Mesa and in front of it; "apt purge mesa-cappu" undoes it. With
# it full-screen opaque layers are shaded once however many there are under them.
# mesa-cappu Conflicts with mesa-vulkan-drivers (installed above for the tools that want a
# Vulkan driver at all) and takes its place: apt removes it here.
MESA_DEB=$(ls -t $W/mesa-cappu_*_arm64.deb | head -1)
sha256sum -c "$MESA_DEB.sha256"
cp "$MESA_DEB" $MNT/var/tmp/
cr apt-get install -y --no-install-recommends "/var/tmp/$(basename "$MESA_DEB")"
rm -f "$MNT/var/tmp/$(basename "$MESA_DEB")"

# Video (docs/ubuntu.md, "Video"). The VPU's firmware is in Ubuntu's
# linux-firmware-mediatek (mediatek/mt8173/vpu_d.bin.zst, vpu_p.bin.zst; the kernel reads
# the compressed files); without it the encoders and the MDP do not start ("vpu_p.bin" -2
# at boot). v4l-utils for looking at the devices.
cr apt-get -y install --no-install-recommends linux-firmware-mediatek v4l-utils
# GStreamer as Ubuntu builds it crashes in v4l2h264enc and v4l2vp8enc on the first frame:
# gstreamer1.0-plugins-good rebuilt with three patches (gst-good/build-gst-good.sh), the
# newest +cappu package there, checked against its SHA256SUMS. It must be newer than the
# archive's own version, or it would take back fixes Ubuntu made since; then rebuild it on
# that version first. files/apt-cappu-gst-good.pref (from the tuning list below) keeps it
# over Ubuntu's later updates.
GST_OUT=${GST_OUT:-/ssd/tmp/gst-build/out}
GST_DEB=$(ls -t $GST_OUT/gstreamer1.0-plugins-good_*+cappu*_arm64.deb | head -1)
[ -n "$GST_DEB" ] || { echo "no gstreamer1.0-plugins-good +cappu package in $GST_OUT" >&2; exit 1; }
(cd $GST_OUT && grep " $(basename "$GST_DEB")\$" SHA256SUMS | sha256sum -c -)
GST_VER=$(dpkg-deb -f "$GST_DEB" Version)
newest() { local v n=""; while read -r v; do [ -n "$v" ] || continue; { [ -z "$n" ] || dpkg --compare-versions "$v" gt "$n"; } && n=$v; done; echo "$n"; }
GST_ARCHIVE=$(cr apt-cache madison gstreamer1.0-plugins-good | awk -F'|' '{gsub(/ /,"",$2); print $2}' | newest)
if [ -n "$GST_ARCHIVE" ] && ! dpkg --compare-versions "$GST_VER" gt "$GST_ARCHIVE"; then
  echo "gstreamer1.0-plugins-good $GST_ARCHIVE in the archive is not older than $GST_VER:" \
    "rebuild with gst-good/build-gst-good.sh VERSION=$GST_ARCHIVE" >&2
  exit 1
fi
cp "$GST_DEB" $MNT/var/tmp/
cr apt-get install -y --no-install-recommends "/var/tmp/$(basename "$GST_DEB")"
rm -f "$MNT/var/tmp/$(basename "$GST_DEB")"

# phoc as Ubuntu builds it blends every surface with an alpha channel, opaque or not. On
# the GX6250 a blended layer makes the hardware shade everything under it: the output's
# clear and Phosh's wallpaper under each maximised client, 3 ms of every frame (phoc's
# GPU job 10.8 -> 7.8 ms at 60 fps). phoc rebuilt with one patch (phoc/build-phoc.sh), the
# newest +cappu package there, checked against its SHA256SUMS. It must be built on the
# archive's newest version: an Ubuntu update of 0.54.0-1 (0.54.0-1ubuntu0.1) sorts below
# 0.54.0-1+cappu1, so apt would never offer it, and the patched build would hold back
# Ubuntu's fixes without a word. No pin is needed for the same reason.
PHOC_OUT=${PHOC_OUT:-/ssd/tmp/cappu-perf/phoc/out}
PHOC_DEB=$(ls -t $PHOC_OUT/phoc_*+cappu*_arm64.deb | head -1)
[ -n "$PHOC_DEB" ] || { echo "no phoc +cappu package in $PHOC_OUT" >&2; exit 1; }
(cd $PHOC_OUT && grep " $(basename "$PHOC_DEB")\$" SHA256SUMS | sha256sum -c -)
PHOC_VER=$(dpkg-deb -f "$PHOC_DEB" Version)
PHOC_ARCHIVE=$(cr apt-cache madison phoc | awk -F'|' '{gsub(/ /,"",$2); print $2}' | newest)
if [ -n "$PHOC_ARCHIVE" ] && dpkg --compare-versions "$PHOC_ARCHIVE" gt "${PHOC_VER%+cappu*}"; then
  echo "phoc $PHOC_ARCHIVE in the archive is newer than ${PHOC_VER%+cappu*}, which $PHOC_VER is built on:" \
    "rebuild with phoc/build-phoc.sh VERSION=$PHOC_ARCHIVE" >&2
  exit 1
fi
cp "$PHOC_DEB" $MNT/var/tmp/
cr apt-get install -y --no-install-recommends "/var/tmp/$(basename "$PHOC_DEB")"
rm -f "$MNT/var/tmp/$(basename "$PHOC_DEB")"

# sound stays off for now: the speaker amplifiers have no protection DSP, and nothing
# here knows the safe routes and levels yet (Android has a script for it)
cr systemctl --global mask pipewire.service pipewire.socket pipewire-pulse.service pipewire-pulse.socket wireplumber.service 2>/dev/null || true
cat > $MNT/etc/asound.conf <<'E'
# Sound is off on this tablet for now: the speaker amplifiers have no protection DSP and
# the safe routes and levels are not ported yet. The sound servers are masked; this
# keeps programs that fall back to ALSA directly (event sounds) away from the card too.
pcm.!default { type null }
ctl.!default { type hw card 0 }
E

# a restart without an argument ends in the bootloader's fastboot screen on this
# tablet; "recovery" is the word that starts the boot slot (LineageOS 19.1)
echo 'f /run/systemd/reboot-param 0644 root root - recovery' > $MNT/etc/tmpfiles.d/cappu-reboot.conf

install -d $MNT/etc/systemd/journald.conf.d
printf '[Journal]\nSystemMaxUse=100M\n' > $MNT/etc/systemd/journald.conf.d/cappu.conf

# The tuning, from files/tuning.list; apply-tuning.sh puts the same files and masks on a
# running system. Each file's header says why; in short:
#  - kernel settings (/etc/sysctl.d/60-cappu.conf): the boot's crash policy (a panic on
#    a task blocked for 30 s, on a soft lockup, on any oops) ends with the boot, as it
#    does under LineageOS (a panic under Ubuntu probably ends on the fastboot screen).
#    Swap settings for zram (swappiness 100, page-cluster 0).
#  - zram: half of the RAM, with lz4 named, the only algorithm this kernel has.
#  - systemd's boot status lines only for errors: the command line is forced and has no
#    "quiet", so every unit's line was drawn on the panel's framebuffer console.
#  - apt's daily jobs and the Ubuntu Pro jobs they start, at the lowest CPU and I/O
#    priority, as Ubuntu runs man-db.
#  - the Phosh session without IBus (Phosh's keyboards do not use it), without the GNOME
#    settings helpers for smartcards, WWAN, printing and USB protection (masked for every
#    user), and without the calendar reminders or Lomiri's network indicator (autostart
#    files hidden in /etc/xdg/xdg-phosh, which only the Phosh session reads).
#  - phosh.service's environment: the GPU variables, and DESKTOP_SESSION=phosh as GDM
#    sets it, so that a Phosh session started without GDM reads /etc/xdg/xdg-phosh too.
#  - LVM autoactivates only linux_root, so LineageOS 24's volumes stay inactive here.
#    This file replaces lvm2's own /etc/lvm/lvmlocal.conf, so it goes in after lvm2.
#  - the APT pins: the packages kept out above, and the patched GStreamer plugins kept.
#  - a CPU floor (cpu.uclamp.min 65) for the shells and the applications, as LineageOS 24
#    gives its foreground app: GNOME Shell composited 181 of 181 refreshes with it, 169
#    to 172 without (files/uclamp/README).
grep -Ev '^[[:space:]]*(#|$)' $W/files/tuning.list | while read -r kind a b; do
  case $kind in
    file) install -D -m 644 "$W/files/$a" "$MNT$b" ;;
    mask-user) cr systemctl --global mask "$a" < /dev/null ;;
    enable-user) cr systemctl --global enable "$a" < /dev/null ;;
    *) echo "files/tuning.list: unknown entry $kind" >&2; exit 1 ;;
  esac
done
# GSettings defaults from the list take effect once the schemas are compiled again
cr glib-compile-schemas /usr/share/glib-2.0/schemas

# 2048x1536 on 7.9 inches
install -d $MNT/etc/phosh
printf '[output:DSI-1]\nscale = 2\n' > $MNT/etc/phosh/phoc.ini
# Lomiri takes its scale from the grid unit: 16 is scale 2. It has to divide 1536x2048
# without a remainder: at 18 (2.25) Mir rounds the logical size to 683x910 and qtmir to
# 682x910, qtmir then never gives its screen a render target and the shell crashes in
# PlatformScreen::makeCurrent() (qtmir 0.8.0~git20260226, Mir 2.25.2).
install -d $MNT/etc/deviceinfo/devices
cat > $MNT/etc/deviceinfo/devices/xiaomi-cappu.yaml <<'E'
# Xiaomi Mi Pad 3 (cappu): 7.9 inch, 1536x2048, 324 dpi. "MT8176" is the model string of
# the device tree this kernel boots with.
xiaomi-cappu:
  Names:
    - MT8176
  PrettyName: Xiaomi Mi Pad 3
  DeviceType: tablet
  GridUnit: 16
  WebkitDpr: 2
  PrimaryOrientation: Portrait
E

# auto-rotation: iio-sensor-proxy reads x and y with the opposite sign from the kernel's
# mount-matrix binding, which the device tree (and Android) follow; see the file
install -m 644 $W/files/61-sensor-local.hwdb $MNT/etc/udev/hwdb.d/61-sensor-local.hwdb
cr systemd-hwdb update

cr systemctl enable ssh NetworkManager systemd-timesyncd
# GDM starts the session. It logs the user in without asking, into the session saved for
# them: the Ubuntu desktop (GNOME Shell, with its touch on-screen keyboard and automatic
# rotation) since 2026-12-23, Phosh before. The other two sessions are chosen at GDM's
# login screen after logging out, or from a shell:
#   busctl call org.freedesktop.Accounts /org/freedesktop/Accounts/User1000 \
#     org.freedesktop.Accounts.User SetSession s phosh      (or lomiri, ubuntu)
#   systemctl restart gdm3
# All three ran on the tablet on 2026-12-21 (mesa-cappu 26.3.1+cappu14-2).
cr systemctl disable phosh 2>/dev/null || true
cr systemctl enable gdm3
sed -i "/^\[daemon\]/a AutomaticLoginEnable=true\nAutomaticLogin=$USERNAME" $MNT/etc/gdm3/custom.conf
install -d $MNT/var/lib/AccountsService/users
printf '[User]\nSession=ubuntu\nSystemAccount=false\n' > $MNT/var/lib/AccountsService/users/$USERNAME
cr systemctl set-default graphical.target
cr apt-get clean
rm -rf $MNT/var/lib/apt/lists/*
cr dpkg-query -W -f '${Package} ${Version}\n' > ${PKGLIST:-$W/packages.txt}
df -h $MNT | tail -1
echo ROOTFS-DONE
