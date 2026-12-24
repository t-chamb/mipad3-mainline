# Ubuntu 26.04 on the Mi Pad 3

Ubuntu 26.04.1 for arm64 runs on the tablet from a logical volume, beside LineageOS 24
and LineageOS 19.1. It boots into the Ubuntu desktop (GNOME Shell) through GDM, with Phosh and Lomiri as
two more sessions, and draws on the GPU through a Mesa package of its own, mesa-cappu. The
scripts are in `ubuntu/` ([../ubuntu/README.md](../ubuntu/README.md)); the volume group,
the boot menu and the ways between the systems are in [multiboot.md](multiboot.md).

The scripts carry the paths of the machine they were written on. They are copies, made
by `tools/sync-from-work.sh`, of the scripts in `/mnt/aosp/tmp/work/linux`, where the
downloads (`dl/`), `files/`, the sysroot and the packages sit beside them. Read them as a
record of the method; to run them elsewhere, change the paths in this table first.

| file | runs on | paths written in |
|---|---|---|
| `ubuntu/build-rootfs.sh` | the x86 host, as root | `W=/mnt/aosp/tmp/work/linux`; `RAMLIST` defaults to `/mnt/aosp/mainline/mipad3-dts/spike/android-ramdisk.list` |
| `ubuntu/build-sysroot.sh` | the x86 host, as root | `W=/mnt/aosp/tmp/work/linux` |
| `ubuntu/mesa-aarch64-ubuntu.cross` | meson, for `build-mesa.sh` | `sysroot = '/mnt/aosp/tmp/work/linux/sysroot'` |
| `ubuntu/build-mesa.sh` | the x86 host | `W` is the script's own directory; `MESA_SRC` and `SPIRV_PC` default to trees under `/mnt/aosp/mainline` |
| `ubuntu/build-deqp.sh` | the x86 host | `W` is the script's own directory, with a Mesa tree in `$W/mesa-dev`; `OUT` defaults to `/ssd/tmp/deqp-vk` |
| `ubuntu/build-deqp-gles.sh` | the x86 host | the test suite's source and build directories under `/ssd/tmp/deqp-vk`; the sysroot under `/mnt/aosp/tmp/work/linux` |
| `ubuntu/apply-tuning.sh` | the host (`bundle`), then the tablet as root | `GST_OUT` defaults to `/ssd/tmp/gst-build/out` |
| `ubuntu/ubuntu-write-volume.sh`, `ubuntu/ubuntu-write-vendor.sh`, `ubuntu/ubuntu-write-recovery.sh` | the x86 host, with Ubuntu running on the tablet | the ssh `known_hosts` file in `bench/` beside them |
| `ubuntu/gst-plugins-good/build-gst-good.sh` | the x86 host, as root | `B` defaults to `/ssd/tmp/gst-build`; the ubuntu-base tarball under `/mnt/aosp/tmp/work/linux/dl` |

## What runs

| part | state |
|---|---|
| system | Ubuntu 26.04.1 LTS, arm64, from Ubuntu's `ubuntu-base-26.04.1-base-arm64.tar.gz`; systemd 259 |
| where | the logical volume `linux_root` (10 GiB) in the volume group `cappu` on GPT entry 27; ext4 with the label `linux_root` |
| started by | the boot menu, which since 2026-12-24 is in the boot slot (the recovery slot before; [multiboot.md](multiboot.md), "The two slots") and starts Ubuntu's own boot entry with kexec ("Its own kernel" below); the built-in "Linux" entry remains as the fallback |
| kernel | since 2026-12-24 Ubuntu's own package, now `linux-image-7.4.0-rc7-cappu-00134-gf3f84e86b395` (`cappu-rc7-perf2` with `cappu-target.config`; the first package, `00133-g41dc832ed4ea`, had 645 modules), with an initramfs-tools initrd; before that the boot image's, everything built in, no modules; then `cappu-rc7-next` as `7.4.0-rc7-00132-gcbb0ece566e0`: its five commits of 2026-12-22 change the display driver, cgroup moves and I/O settings ([lineageos-24.md](lineageos-24.md), "Interface speed"), and the top two (2026-12-23) give the video decoder's visible rectangle to GStreamer and fix a use-after-free in the GPU driver's job submission |
| login | GDM, which logs the user in to the Ubuntu desktop without asking (Phosh until 2026-12-23) |
| sessions | Ubuntu (GNOME Shell, from `ubuntu-desktop-minimal`; the default, with GNOME's touch keyboard and automatic rotation), Phosh, Lomiri |
| keys | power; the touch keys as under Android in GNOME: left = overview, Home = application grid, Back = Escape (GSettings default + XKB option `cappu:back_as_escape`); volume keys reach GNOME but have no sound device |
| GPU | mesa-cappu `26.3.3+cappu27.g53ed71b-1`: zink on the PowerVR Vulkan driver, OpenGL ES 3.1 |
| compositor | Phosh's phoc `0.54.0-1+cappu1`: Ubuntu's build with one patch, opaque surfaces drawn without blending |
| shell | GNOME Shell `50.1-0ubuntu1.5+cappu1`: Ubuntu's build with two patches to the on-screen keyboard ("GNOME's on-screen keyboard" below) |
| video | the decoders (H.264, VP8, VP9), the encoders and the MDP through GStreamer (gst-plugins-good `+cappu5`) |
| sound | off on purpose |
| network | the USB network link (`usb0`, 10.77.0.2); Wi-Fi has worked, but the image has no profile for it |
| sleep | `systemctl suspend` is deep sleep through the SPM |

Ubuntu first started on 2026-12-20, on kernel `7.4.0-rc7-00108-gc1526e8aa3fa`
(`cappu-rc7`), from a recovery image whose menu default was Linux. At that boot systemd
reported "running" with no failed units; `/` was `/dev/mapper/cappu-linux_root`, ext4,
`rw,noatime,errors=remount-ro`; there were 3870 MiB of RAM and 1.9 GiB of zram swap; ssh
worked as the user and as root over `usb0`; `/dev/dri` had `card0` (powervr), `card1`
(mediatek) and `renderD128`; libinput listed `gpio-keys`, `mtk-pmic-keys`,
`mt6779-keypad` and the touch panel, "generic ft5x06 (01)".

### From the menu to systemd

When "Linux" is picked, cappu-helper (`tools/cappu-helper.c`, `linux_boot()`) sets up
the USB network gadget itself (not with `gadget off`), activates `linux_root` read-write
and mounts `/dev/mapper/cappu-linux_root` as ext4 or else f2fs. Init is the program named
on the configuration's `linux` line if it exists in the new root, otherwise the first of
`/sbin/init`, `/usr/lib/systemd/systemd`, `/lib/systemd/systemd` and `/init` that exists. The helper
stops its restart timers (the 120 s deadman and the restart after host silence), forks
its serial shell, which from then on runs its commands in the new root, moves `/dev`,
`/proc` and `/sys` over, makes the volume the root with `MS_MOVE` and `chroot`, and
starts init as PID 1.

This is not a full `switch_root`. The initramfs stays in memory, and the helper's
children keep running under systemd, among them the feeder of the hardware watchdog
(30 s timeout) and `cappu-charge`.

The kernel command line is built in and forced (`CONFIG_CMDLINE_FORCE` in
`cappu-spike.config`), so Ubuntu runs with the same one as Android.

### Its own kernel (since 2026-12-24)

The boot menu now starts Ubuntu with kexec from a boot entry on the volume `cappu/boot`
(1 GiB, ext4, mounted on `/boot`); the design is in [multiboot.md](multiboot.md), "Boot
entries and kexec". On Ubuntu's side it is ordinary Debian packaging:

- The kernel is built with `make bindeb-pkg` from the kernel tree with the default
  fragments plus `cappu-target.config` (the command line comes from the boot entry; no
  debug information). Installing `linux-image-*.deb` runs initramfs-tools, which needs
  `initramfs-tools` and `lvm2`.
- The package `cappu-tablet` (`ubuntu/cappu-tablet/`, built by
  `ubuntu/build-cappu-tablet.sh`, version 0.4 on the tablet) sets systemd's
  `kernel-install` to the BLS layout on `/boot` with the entry token `ubuntu` and the
  command line in `/etc/kernel/cmdline`, and its hooks in `/etc/kernel/postinst.d`,
  `postrm.d` and `/usr/share/initramfs/post-update.d` add or remove the entry after each
  kernel package or `update-initramfs`. An initramfs-tools hook puts the GPU, Wi-Fi and
  Bluetooth firmware into the initrd, since those drivers are built in and ask for it
  before the root is mounted.
- `cappu-tablet.service` runs `cappu-helper daemon`: the charger guard, the USB gadget
  (`usb0`, 10.77.0.2) and the serial shell, which the helper's own children provided
  under the old handover. It does not start when those children are already there (the
  fallback "Linux" entry). systemd feeds the hardware watchdog (`RuntimeWatchdogSec=30s`).
- `cappu-boot list | default GLOB | timeout N | next ENTRY | reboot [ENTRY]` edits
  `/boot/loader/loader.conf` and `/boot/loader/oneshot`. `reboot` also writes `menu` to
  `cappu_spike.exit` and removes systemd's restart word, so the restart lands in the menu
  whichever slot it is in.
- `cappu-restart-to-menu.service` writes `menu` to `cappu_spike.exit` once
  `multi-user.target` is reached (see "Moving to the other systems").

Tried on 2026-12-24: from the menu and by a kexec straight from a running Ubuntu, 11 s
from kernel to "running", no failed units, GDM up, Wi-Fi, Bluetooth, the GPU and the USB
link working.

## Building the root image

`ubuntu/build-rootfs.sh` makes the image on an x86 host: an ext4 file from Ubuntu's
ubuntu-base tarball, with the packages installed in a chroot under qemu-user (binfmt).
It runs as root and needs:

- a qemu-aarch64 binfmt handler on the host;
- `dl/ubuntu-base-26.04.1-base-arm64.tar.gz` from
  `https://cdimage.ubuntu.com/ubuntu-base/releases/26.04/release/`, checked by hand
  against the `SHA256SUMS` published beside it (the script does not check it;
  `build-gst-good.sh` does);
- the newest `mesa-cappu_*_arm64.deb` in `W` and its `.sha256` (see "The GPU" below);
- `files/61-sensor-local.hwdb`;
- the firmware files (see "Firmware" below);
- network access for apt.

The script's header gives the stages, `base` (the default) and `shell`:

    USERNAME=NAME PUBKEY=FILE.pub PASSWORD=DIGITS [TIMEZONE=ZONE] build-rootfs.sh
    build-rootfs.sh shell [CMD]

`USERNAME`, `PUBKEY` and `PASSWORD` must be set: the user made on the image (uid 1000),
a public ssh key file that goes into `authorized_keys` for that user and for root, and
the user's first password. Phosh's lock screen asks for that password on a number pad,
so digits are the practical choice; change it later. `TIMEZONE` is a name under
`/usr/share/zoneinfo` (default `Etc/UTC`). `IMG` (default `$W/root.img`), `MNT`
(`$W/mnt`), `SIZE` in MiB (10240), `PKGLIST` (`$W/packages.txt`) and `RAMLIST` can be
set as well. `shell` mounts an existing image and opens a chroot in it, or runs `CMD`
there.

If `IMG` does not exist, the script makes it (`truncate`, then
`mkfs.ext4 -q -L linux_root -m 1`) and unpacks ubuntu-base into it. During the run
`proc`, `sys`, `dev` and `dev/pts` are bind-mounted into the image, the host's
`resolv.conf` is copied in, and a `policy-rc.d` that exits 101 keeps services from
starting in the chroot. On exit the mounts and `policy-rc.d` go again, and the image's
own `resolv.conf` link is put back. The run ends with the image's `df` line and
`ROOTFS-DONE`.

The first image was then checked, compressed and summed for the trip to the tablet:

    e2fsck -fn root.img
    zstd -3 -T8 -q -f -o root.img.zst root.img
    sha256sum root.img | cut -c1-64 > root.img.sha256

The image holds ssh host keys made at build time (`ssh-keygen -A`), the user's password
hash and the authorized key. Do not publish it.

### What the image gets

| what | how |
|---|---|
| base packages | systemd-sysv, udev, dbus, sudo, openssh-server, locales, tzdata, network-manager, wpasupplicant, iw, rfkill, bluez, iproute2, lvm2, e2fsprogs, systemd-zram-generator, systemd-timesyncd, polkitd; Ubuntu's Mesa (libgl1-mesa-dri, mesa-vulkan-drivers, libegl1, libgles2, libgbm1); vulkan-tools, mesa-utils, kmscube, libinput-tools, evtest, alsa-utils, Noto fonts, and small tools |
| Phosh | phosh, phoc, squeekboard, phosh-mobile-settings, gnome-console, gnome-control-center, gnome-settings-daemon, nautilus, gnome-text-editor, epiphany-browser, gnome-system-monitor, adwaita-icon-theme, xdg-user-dirs, gvfs, upower |
| GNOME | `ubuntu-desktop-minimal` without its recommended packages (those bring snapd, Firefox as a snap, cloud-init, CUPS and apport) |
| Lomiri | lomiri, lomiri-desktop-session, mir-platform-graphics-gbm-kms, lomiri-keyboard, lomiri-keyboard-english, lomiri-keyboard-emoji, lomiri-polkit-agent, without recommended packages |
| tools for the tablet | strace, gdb, systemd-coredump, wlr-randr |
| names | hostname `mipad3` (also in `/etc/hosts`); locale en_US.UTF-8; the timezone `TIMEZONE`, default `Etc/UTC` |
| fstab | `LABEL=linux_root / ext4 noatime,errors=remount-ro 0 0` |
| user | uid 1000, groups sudo, video, render, input, audio, netdev, plugdev, bluetooth, dialout |
| USB network | NetworkManager keyfile `usb0.nmconnection`: 10.77.0.2/24, never the default route, link-local IPv6. `conf.d/cappu.conf`: the keyfile plugin, ifupdown devices managed, no random MAC address when scanning for Wi-Fi |
| GPU | the environment variables under "Environment" below, and the mesa-cappu package |
| sound | the PipeWire and WirePlumber units masked for every user; `/etc/asound.conf` makes ALSA's default PCM a null device |
| restarts | nothing in the image; the package `cappu-tablet` makes restarts go to the boot menu (see "Moving to the other systems"). Until 2026-12-24 `/etc/tmpfiles.d/cappu-reboot.conf` sent every restart to 19.1 |
| journal, swap | journald at most 100M; zram of half the RAM (the kernel's zram has lz4 only) |
| scale | `/etc/phosh/phoc.ini`: scale 2 on `DSI-1`. `/etc/deviceinfo/devices/xiaomi-cappu.yaml` for Lomiri: tablet, grid unit 16 (scale 2), WebKit DPR 2, portrait |
| rotation | `61-sensor-local.hwdb` in `/etc/udev/hwdb.d/`, then `systemd-hwdb update` |
| services | ssh, NetworkManager, systemd-timesyncd and gdm3 enabled; `phosh.service` disabled; `graphical.target` the default |
| login | GDM's `custom.conf` gets `AutomaticLoginEnable=true` and `AutomaticLogin=USERNAME`; AccountsService saves the session `phosh` for the user |

At the end the script empties apt's cache and lists and writes the image's package list
(`dpkg-query -W`) to `PKGLIST`.

The rotation file exists because iio-sensor-proxy reads x and y with the opposite sign
from the kernel's mount-matrix binding, which the device tree and Android follow: with
the device tree's matrix (0, 1, 0; 1, 0, 0; 0, 0, -1) the picture was upside down. The
file gives the same matrix turned half a turn about z, `0, -1, 0; -1, 0, 0; 0, 0, -1`.

### Firmware

The Wi-Fi, Bluetooth and GPU drivers need firmware under names Ubuntu's packages do not
have. The script copies the files named on the `file /lib/firmware` lines of the ramdisk
list that `tools/mkandroid-bootimg.sh` writes (`spike/android-ramdisk.list`; `spike/` is
not in the repository) to the same names under `/usr/lib/firmware`:

| file in the image | from |
|---|---|
| `powervr/rogue_4.40.2.51_v1.fw` | `gitlab.freedesktop.org/imagination/linux-firmware`, branch `powervr` |
| `brcm/brcmfmac4356-sdio.bin` | the stock system's `fw_bcmdhd.bin` |
| `brcm/brcmfmac4356-sdio.txt`, `brcm/brcmfmac4356-sdio.xiaomi,cappu.txt` | the stock system's `bcm94356wlsagbl_gpio_hwoob.txt` (the NVRAM file) |
| `brcm/BCM4356A2.xiaomi,cappu.hcd`, `brcm/BCM.xiaomi,cappu.hcd` | the stock system's `bt/BCM4354A2_001.003.015.0084.0268_ORC.hcd` (Bluetooth patch RAM) |

The Wi-Fi and Bluetooth files are proprietary and not in this repository: extract them
from your own tablet's stock system (in a LineageOS 19.1 vendor tree they are under
`proprietary/etc/firmware`). The NVRAM file has a `macaddr=` line. A list of your own
works as well: `RAMLIST=FILE`, with one `file DEST SOURCE MODE UID GID` line per file and
`DEST` under `/lib/firmware`.

The VPU firmware is not on that list. It comes from Ubuntu's `linux-firmware-mediatek`
(see "Video").

## Writing it into linux_root

The image went in from a running LineageOS 24, with root adb over the USB network link,
on 2026-12-20. The volume group `cappu` and how it came about are in
[multiboot.md](multiboot.md). The `lvm` used is the static arm64 build of
`tools/multiboot/build-tools.sh` (`/mnt/aosp/tmp/work/multiboot/out/arm64/lvm` on the
machine it was built on), and its configuration for use inside LineageOS 24 is
`tools/multiboot/ondevice/lvm-android.conf`: Android keeps its block
devices under `/dev/block` and has no udev, so it scans `/dev/block`, accepts only
`mmcblk0p27`, keeps no backup or archive, and locks in `/data/local/tmp/lvm/lock`.

Start LineageOS 24 from the menu. On the host bring the link up with `tools/link-up.sh`,
then `adb connect 10.77.0.2:5555` and `adb root`. Put the static `lvm` into
`/data/local/tmp/lvm/` and `lvm-android.conf` there as `etc/lvm.conf`. Then, on the
tablet in `/data/local/tmp/lvm`, make the volume as large as the image:

    export LVM_SYSTEM_DIR=/data/local/tmp/lvm/etc
    ./lvm lvcreate -y -L 10240M -n linux_root cappu

Its device node is the `dm-N` whose `/sys/block/dm-N/dm/name` reads `cappu-linux_root`:
`dm-5` here, after Android's five volumes. About 9 GiB of the group stayed free.

Push the compressed image and compare its sha256 on the tablet with the host's:

    adb push root.img.zst /data/local/tmp/

Write it and read the whole volume back with the page cache dropped:

    zstd -dc -q /data/local/tmp/root.img.zst | dd of=/dev/block/dm-5 bs=4194304
    sync; echo 3 > /proc/sys/vm/drop_caches; sha256sum /dev/block/dm-5

The volume is exactly the image's size, so the sum must equal the one in
`root.img.sha256`. The 10 GiB took 141 s (about 72 MiB/s). Delete the `.zst`, and
deactivate the volume again:

    ./lvm lvchange -an cappu/linux_root

There is a second way, not used for Ubuntu: `tools/multiboot/multiboot-fill.sh MAPFILE
VOLUME IMAGE` writes a raw image into a volume from LineageOS 19.1 without lvm, at the
volume's place in the partition. It needs the volume in the map, and
`tools/multiboot/volumes.map` has no `linux_root` line.

## Starting it and reaching it

A power-on without a key, or a plain restart from LineageOS 19.1 or LineageOS 24, brings
up the boot menu, which since 2026-12-24 is in the boot slot (until then "restart to
recovery" from 19.1 brought it up). The tablet's image
(`tools/android-boot-lvm-loader.conf`) lists Ubuntu's own entry from the volume
`cappu/boot`; `cappu-boot default` or `cappu-boot next` makes it the one that starts by
itself.

For the built-in "Linux" entry the boot slot must hold a multi-boot image whose
configuration has the lines `lvm lvm cappu` and `linux linux_root`; the menu offers
"Linux" only then. The three configurations in `tools/` (`android-boot-lvm.conf`,
`android-boot-lvm-linux.conf`, `android-boot-rescue.conf`) all have them and differ in
the menu's default. In the menu the volume keys move and the power key starts. An image
made from `android-boot-lvm-linux.conf` (`menu 5 linux`) starts Linux by itself after
5 s; the boots of the built-in entry recorded so far all came from such an image, and
those of Ubuntu's own entry from a one-shot choice or a kexec from a running Ubuntu, so
picking an entry with the volume keys has not been tried by a person. Making and
flashing the images:
[building.md](building.md).

On the host, `tools/link-up.sh` brings up its end of the USB link: it finds the
interface by the host-side MAC address 02:77:00:00:00:01, takes it away from
NetworkManager, gives it 10.77.0.1/24 and pings 10.77.0.2. After every restart or resume
the gadget enumerates again and NetworkManager takes the interface back, so run it again.
On the tablet the helper has given `usb0` its address before systemd starts; at the
first boot NetworkManager listed `usb0` as unmanaged, with that address on it, and the
link worked.

ssh works as the user or as root, with the key given as `PUBKEY`. The host keys were
made with the image, so a `known_hosts` file can be made beforehand from the image's
`/etc/ssh/ssh_host_ed25519_key.pub` and named under an alias:

    ssh -o UserKnownHostsFile=FILE -o HostKeyAlias=mipad3-ubuntu root@10.77.0.2

## Sessions

GDM starts the sessions. It logs the user in without asking, into the session that
AccountsService has saved for them: `ubuntu` (GNOME Shell in Ubuntu's mode, with its touch
keyboard and automatic rotation) since 2026-12-23, `phosh` before. The other two sessions,
`phosh` and `lomiri`, are picked at GDM's login screen after logging out, or from a root
shell:

    busctl call org.freedesktop.Accounts /org/freedesktop/Accounts/User1000 \
      org.freedesktop.Accounts.User SetSession s ubuntu      (or lomiri, phosh)
    systemctl restart gdm3

For a clean environment, stop gdm3, then `user@1000.service`, and start gdm3 again.
`phosh.service` stays installed but disabled, for tests without a login manager:
`systemctl stop gdm3; systemctl start phosh`. Its drop-in sets the same GPU variables as
`/etc/environment`.

All three ran on 2026-12-21 with mesa-cappu `26.3.1+cappu14.g05fa547-2`, with no GPU
reset. es2gears full screen, frames per second, then and on 2026-12-22 with cappu21 and
the tuning:

| session | cappu14-2 | cappu21 | notes |
|---|---|---|---|
| Phosh | 15; 28.3 with cappu16 | 60 | `-fullscreen` is only maximised in Phosh (768x940 logical) |
| Ubuntu (GNOME) | 42 to 51, 41 to 50 windowed | 59.6 to 60.0 | mutter picks scale 2.67 by itself; GNOME's Screenshot D-Bus call is refused |
| Lomiri | 29.5, 19 windowed | 30.0, 28 to 30 windowed | needs GLES 1 in Mesa, the keyboard's language packages and grid unit 16 |

With cappu21, Phosh and GNOME draw a frame at every refresh of the panel, 181 in a 3 s
trace of 181 refreshes: phoc in 7.8 ms of GPU time (10.8 ms with Ubuntu's phoc, 18.3 ms
with cappu16), GNOME Shell in 8.2 ms with the CPU floor of "Tuning" (169 to 172 frames
without it). Lomiri draws at every second refresh: its frame and the client's take about
16 ms of GPU time each, which has not been looked into.

Phosh's compositor is phoc 0.54.0 as Ubuntu builds it, plus one patch
(`ubuntu/phoc/`, [its README](../ubuntu/phoc/README.md)): a surface whose opaque region
covers what is drawn of it is drawn without blending, as wlroots' scene graph does.
Phosh's wallpaper is such a surface, and blended, it made the GPU shade the output's
clear under it at every frame: 3.0 ms of phoc's 10.8.

What Lomiri needed:

- Mir calls `eglChooseConfig()` without attributes, and without GLES 1 in Mesa that
  finds no config at all ("Failed to enumerate any matching EGL configs"). mesa-cappu has
  GLES 1 on since `cappu14-2`.
- maliit-server (lomiri-keyboard) segfaults without a language plugin, and
  `lomiri.service` requires `lomiri-keyboard.service`, so the shell restarted about every
  10 s until `lomiri-keyboard-english` and `lomiri-keyboard-emoji` were in.
- The scale that the grid unit gives (16 is scale 2) has to divide 1536x2048 without a
  remainder. At grid unit 18 (scale 2.25) Mir rounds the logical size to 683x910 and
  qtmir to 682x910, and the shell crashes in `PlatformScreen::makeCurrent()` (qtmir
  0.8.0~git20260226, Mir 2.25.2).
- The deviceinfo file matches the model name `MT8176`. LK overwrites the device tree's
  root `model` from the chip ID, so `/sys/firmware/devicetree/base/model` reads `MT8176`,
  while the DTS says "Xiaomi Mi Pad 3".

In Phosh, the on-screen keyboard running at the first boot was phosh-osk-stevia;
squeekboard is installed as well. Phosh locks on suspend, and a locked session gives its
clients no frames; without touch, `loginctl unlock-sessions` unlocks it.

### GNOME's on-screen keyboard

At the panel's scale (576x768 logical pixels) GNOME Shell 50 gave its keyboard a quarter of
the screen height, 192 pixels, while the suggestion row and four rows of keys need about
226, so the bottom row (space, emoji, language, hide) was below the screen.
`Keyboard._relayout()` raises the height to the keyboard's minimum, but it reads that
minimum while the height it set the time before is still fixed, so it reads back its own
height and never raises it (GNOME Shell's main branch has the same code). The rebuilt
package unsets the size before measuring; a second patch stops `maybeHandleEvent()` from
throwing on the lock screen for touch events without a target. Source package, patches and
build script: [../ubuntu/gnome-shell/](../ubuntu/gnome-shell/). Installed on 2026-12-23;
with it all four rows fit, seen on the tablet.

## Tuning

`ubuntu/files/tuning.list` names the files and masks that make up the tuning.
`build-rootfs.sh` installs them into a new image, and `ubuntu/apply-tuning.sh` brings a
running system to the same state, so the tablet and a rebuilt image agree. Each file's
header says why it is there. The script runs on the tablet as root, from a bundle the
host makes (the script, `files/` and the patched GStreamer and phoc packages):

    ./apply-tuning.sh bundle | ssh -o UserKnownHostsFile=bench/known_hosts.mipad3 \
      -o HostKeyAlias=mipad3-ubuntu root@10.77.0.2 \
      'd=$(mktemp -d /var/tmp/cappu-tuning.XXXXXX) && chmod 755 "$d" && tar -xf - -C "$d" && "$d"/apply-tuning.sh'

It keeps every file it replaces under `/var/backups/cappu-tuning/DATE/`, restarts
nothing, does not reboot, and says which changes wait for the next login or boot. A
second run changes nothing. `ROOT=DIR apply-tuning.sh` runs the file and mask steps
against a directory tree instead, as a test on the host.

| what | where | why |
|---|---|---|
| crash policy | `/etc/sysctl.d/60-cappu.conf` | the forced command line panics on an oops, a soft lockup or a task blocked for 30 s, which guards the boot. LineageOS turns the hung-task check off once it is up; Ubuntu kept the boot policy all the time, so a long but recoverable stall (a sync behind a slow USB stick) would have restarted the tablet. Once systemd runs: no panic for these, hung-task reports after 120 s |
| swap | the same file; `/etc/systemd/zram-generator.conf` | zram of half the RAM with lz4 (the kernel's only algorithm), swappiness 100 and page-cluster 0 |
| boot console | `/etc/systemd/system.conf.d/cappu.conf` | `ShowStatus=error`: the command line has no `quiet`, so every unit's status line was drawn on the panel's console |
| packages kept out | `/etc/apt/preferences.d/cappu-not-wanted.pref` | ModemManager, cellbroadcastd, fwupd, switcheroo-control, whoopsie and apport, pinned to -1: no modem, no firmware updates through LVFS, one GPU, no crash uploads. Removing them on the tablet took 25 packages |
| apt's daily jobs | drop-ins for `apt-daily`, `apt-daily-upgrade`, `apt-news` and `esm-cache` | the lowest CPU and I/O priority, as Ubuntu runs man-db |
| the Phosh session | a drop-in for IBus's GNOME unit; four GNOME settings helpers masked for every user; two autostart files hidden in `/etc/xdg/xdg-phosh/autostart/` | no IBus (Phosh's keyboards do not use it), no smartcard, WWAN, printing or USB-protection helper, no calendar reminders, no Lomiri network indicator |
| phosh.service | `/etc/systemd/system/phosh.service.d/cappu.conf` | the GPU variables, and `DESKTOP_SESSION=phosh` as GDM sets it |
| LVM | `/etc/lvm/lvmlocal.conf` | only `linux_root` is activated at boot; LineageOS 24's volumes stay inactive |
| video | `/etc/apt/preferences.d/cappu-gst-good.pref` | keeps the patched GStreamer plugins over Ubuntu's updates |
| a CPU floor | `/etc/systemd/system/user@1000.service.d/cappu-uclamp.conf`, `/etc/systemd/user/cappu-uclamp.service` (enabled for every user) | `cpu.uclamp.min` 65 on the user's `session.slice` and `app.slice` (and on the cgroups above them, which pass a floor on only up to their own), as LineageOS 24 gives its foreground app: the shells and the applications run on the A72s, and the clocks stay up between frames. GNOME Shell composited every refresh with it (181 of 181 in 3 s) and 169 to 172 without |

`apply-tuning.sh` and `build-rootfs.sh` also install the two patched packages: the
GStreamer plugins (see "Video") and phoc (see "Sessions"). The floor does not reach phoc:
GDM starts the Phosh session program in the login session's scope, outside the user's
systemd, and phoc composited every refresh without it.
`ubuntu/files/uclamp/README` has the reasoning, how the floor was measured and how to
take it away.

The calendar reminders needed another way than a mask. gnome-session 50 starts the XDG
autostart programs itself, in `app-gnome-*.scope` units; the units that
`systemd-xdg-autostart-generator` makes from the same files are never started, so
masking them changes nothing. The autostart specification's own rule works: of the
files with one name, only the one in the most important directory counts, and
`Hidden=true` there hides the others. `/etc/profile.d/xdg_dirs_desktop_session.sh` puts
`/etc/xdg/xdg-$DESKTOP_SESSION` at the front of `XDG_CONFIG_DIRS`, so
`/etc/xdg/xdg-phosh` counts in the Phosh session only. The two files there have no
`Exec` line: GLib does not load a desktop file whose program is missing, and the
same-named file in `/etc/xdg/autostart` would then count again. The reminder program had
brought up evolution-data-server's source registry, calendar and address book
services, about 130 MB together.

Measured on 2026-12-22 after a boot, with Phosh logged in and idle (kernel
`7.4.0-rc7-00130-g86cba18691a4`):

| | before | tuned | with the hidden autostart files |
|---|---|---|---|
| processes | 268 | 238 | 228 |
| memory used (`free`) | 1674 MB | 1467 MB | 1292 MB |
| enabled system services | 35 | 32 | |
| error lines in the journal | 13 | 12 | |
| boot (`systemd-analyze`) | 13.98 s | 14.69 s | |

The boot time did not change beyond its spread between boots.

## The GPU: mesa-cappu

The PowerVR GX6250 has no Gallium driver: OpenGL ES is zink on Mesa's PowerVR Vulkan
driver. Ubuntu's own Mesa 26.2.4 gives OpenGL ES 2.0 that way. mesa-cappu is Mesa 26.3.3
with the 27 commits of `github.com/t-chamb/mesa`, branch `cappu-26.3.3` (head `53ed71b`),
the same source as the Android build's libraries. With it a GBM probe on `card1` reports
"zink Vulkan 1.2 (PowerVR Rogue GX6250)" and OpenGL ES 3.1. What each commit is for and
what it changed: [../android/mesa-26.3-cappu/NOTES.txt](../android/mesa-26.3-cappu/NOTES.txt).
The programs and scripts behind those numbers are in `userspace/tests/gpu-bench/`
([its README](../userspace/tests/gpu-bench/README.md)).

### Building it

The sysroot, once, as root:

    build-sysroot.sh

It unpacks the same ubuntu-base tarball into `$W/sysroot`, installs there without
recommended packages what Mesa builds against (libc6-dev, libstdc++-15-dev,
libgcc-15-dev, libdrm-dev, libwayland-dev, libwayland-egl-backend-dev,
wayland-protocols, libexpat1-dev, zlib1g-dev, libzstd-dev, libudev-dev, libglvnd-dev,
libdisplay-info-dev, libelf-dev, libxml2-dev), turns the absolute library links in
`usr/lib/aarch64-linux-gnu` into relative ones, and ends with `SYSROOT-DONE`.
`mesa-aarch64-ubuntu.cross` names that sysroot by its path.

Then the package:

    MESA_SRC=TREE [SPIRV_PC=DIR] [JOBS=N] build-mesa.sh
    build-mesa.sh package

`package` repeats only the install and the packaging of a finished build. The inputs,
from the script's header:

| input | what |
|---|---|
| `MESA_SRC` | the Mesa tree: `github.com/t-chamb/mesa`, branch `cappu-26.3.3`. It must be clean and on top of the tag `BASE_TAG` (default `mesa-26.3.3`) |
| `sysroot/` | from `build-sysroot.sh` |
| `dl/wayland/wayland-1.25.0.tar.xz` | the Wayland release, checked against the sha256 in the script |
| `SPIRV_PC` | the pkg-config directory of a host build of SPIRV-Tools (Ubuntu ships no -dev package for it); the default is one built from the Android tree's `external/SPIRV-Tools`, as item 1 of [../android/mesa-26.3-BUILD-NOTES.txt](../android/mesa-26.3-BUILD-NOTES.txt) says |
| `JOBS` | parallel jobs, default 16 |
| host packages | clang-21, llvm-21-dev, libclang-21-dev, libllvmspirvlib-21-dev, libclc-21-dev, binutils-aarch64-linux-gnu, meson, ninja, libexpat1-dev, libxml2-dev |

What it does:

1. It refuses a tree with changes, or one whose HEAD is not on `BASE_TAG`. The
   version is `26.3.3+cappuN.gHASH-1` (the tag's version): N commits on the tag, HASH the
   short HEAD.
2. wayland-scanner 1.25.0 for the host. Mesa 26.3 needs wayland-protocols 1.49 or later
   and Ubuntu 26.04 has 1.47, so meson builds 1.49 as a subproject; two of its files use
   the "frozen" enum attribute of Wayland 1.25, which Ubuntu's wayland-scanner 1.24
   refuses in strict mode. The libraries still link against the sysroot's libwayland
   1.24.
3. Mesa's own host tools (mesa-clc, the shader precompiler, the Imagination tools) from
   the same commit, with LLVM 21.
4. The cross build, clang-21 for aarch64 against the sysroot: the Wayland platform only,
   zink and the Imagination Vulkan driver, EGL, GLES 1 and 2, OpenGL, GBM and glvnd; no
   GLX, no LLVM, no video codecs; prefix `/opt/mesa-cappu`.
5. The install and the package, with `dpkg-deb` (zstd): `$W/mesa-cappu_VERSION_arm64.deb`
   and a `.sha256` beside it. The script ends with `MESA-BUILD-OK`.

The host had clang-21 21.1.8, meson 1.10.1 and ninja 1.13.2.

### The package

| path | what |
|---|---|
| `/etc/ld.so.conf.d/00-cappu-mesa.conf` | one line, `/opt/mesa-cappu/lib/aarch64-linux-gnu`, which makes the dynamic linker find these libraries before Ubuntu's (a conffile) |
| `/opt/mesa-cappu/lib/aarch64-linux-gnu/` | `libEGL_mesa.so.0.0.0`, `libgbm.so.1.0.0`, `libgallium-26.3.3.so`, `libvulkan_powervr_mesa.so`, `gbm/dri_gbm.so` |
| `/opt/mesa-cappu/share/` | `drirc.d/`, `glvnd/egl_vendor.d/50_mesa.json`, and `doc/mesa-cappu/` with a README, the licence and the 21 patches |
| `/usr/share/vulkan/icd.d/powervr_mesa_cappu_icd.aarch64.json` | the Vulkan driver's manifest, naming the library above by its full path |

Ubuntu's OpenGL and EGL packages stay installed and unchanged; Ubuntu's EGL vendor file
names `libEGL_mesa.so.0` without a directory, so it leads here through the linker path.
Ubuntu's Vulkan drivers do not stay: the package `Provides: vulkan-icd` and `Conflicts:
mesa-vulkan-drivers`, and apt removes that package when it installs this one. Of its
eleven drivers only the PowerVR one can run on this tablet, yet the Vulkan loader opened
all of them in every Vulkan program and so in every GL one (zink): lavapipe and the
Radeon driver loaded the 145 MB libLLVM, and lavapipe set up a software device that zink
then threw away. Up to cappu16 the package had no manifest and reached the loader
through the name in Ubuntu's. Besides the libraries it links against, the package
depends on `libvulkan1`, `libegl1`, `libgles2` and `libegl-mesa0`. It has no X11 or GLX.
`apt purge mesa-cappu` takes it all away again; then `apt install mesa-vulkan-drivers`
for Ubuntu's Vulkan drivers, and restart the session.

`build-rootfs.sh` installs the newest `mesa-cappu_*_arm64.deb` in `W` (by modification
time) with apt, after `sha256sum -c` of its `.sha256`. On the tablet each version went
in with apt from `/var/tmp`.

### Versions installed on the tablet

| version | installed | commits | result |
|---|---|---|---|
| `26.3.1+cappu7.gc850421` | 2026-12-20, then purged | 0001 to 0007 | Phosh at about 12 fps, no faster than with Ubuntu's Mesa 26.2.4 |
| `26.3.1+cappu14.g05fa547` | 2026-12-21 | 0008 to 0014: opaque draws are opaque to the hardware again | one, two and four full-screen opaque layers 20.6, 20.7 and 20.6 ms; Phosh with a full-screen es2gears from 11.3 to 14.2 fps |
| `26.3.1+cappu14.g05fa547-2` | 2026-12-21 | the same, built with GLES 1 | Mir, and with it Lomiri, starts |
| `26.3.1+cappu16.g32b5d1f-1` | 2026-12-21 | 0015 and 0016: uniform buffer ranges preloaded into shared registers | Phosh from 15.0 to 28.3 fps; phoc's fragment job from 46.9 to 18.4 ms |
| `26.3.1+cappu21.g7321c1a-1` | 2026-12-22 | 0017 to 0021: submissions chained, load op shaders kept, 2D texture samples no longer done as 3D ones, smaller sample vectors; its own Vulkan manifest, in place of `mesa-vulkan-drivers` | Phosh from 30 to 60 fps with a full-screen client, phoc's GPU job from 18.3 to 10.8 ms; GNOME from 42-51 to 59-60 fps |
| `26.3.1+cappu23.g475e851-1` | 2026-12-23 | 0022 and 0023: alpha-to-one only where the pipeline can turn it on, no dynamic color write enable in zink on this driver | a blended solid full-screen layer from 5.28 to 3.81 ms |
| `26.3.3+cappu24.g5948020-1` | 2026-12-23 | the series on Mesa 26.3.3, 0006 without the plane offset 26.3.3 now sets, and Alex Novak's zink fix (0024) | the same results per test as cappu23 (render test, dEQP GLES2/3/3.1 and VK; [bring-up-log.md](bring-up-log.md), "Mesa 26.3.3 and hardware decoding in GStreamer") |
| `26.3.3+cappu25.g41634a2-1` | 2026-12-23 | Mesa main's 8a95af82c82 (2D views of 3D images created with the 2D array compatible flag), as 0025 | dEQP-GLES31 `copy_image` unchanged (3853 fail, 280 pass, the GPU still locks up); everything else the same per test as cappu24 |
| `26.3.3+cappu27.g53ed71b-1` | 2026-12-23, installed now | 0026 and 0027: each transfer render target's PBE words where the firmware reads them, and every pass of a multi-pass transfer submitted | dEQP-GLES31 `copy_image` 4133 of 4133 pass and no GPU recovery (was 280 pass, 21863 recoveries); GLES3 403 and GLES2 48 more passes, VK 4; nothing passes less ([../android/mesa-26.3-cappu/NOTES.txt](../android/mesa-26.3-cappu/NOTES.txt), "The copies that locked up the GPU") |

For cappu16 the 53 off-screen GLES outputs of the render test stayed identical, and each
of 29632 dEQP-VK cases gave the same result as before (14258 pass, 37 fail, 15337 not
supported). `ubuntu/build-deqp.sh` cross-builds that test suite: vulkan-cts at the
version and with the upstream fixes that Mesa's CI uses for this driver, read from a Mesa
tree's `.gitlab-ci/container/build-deqp.sh` (1.4.6.2 with four fixes). It is needed only
to repeat those numbers. cappu21 went through the same render test, about 13000 GLES
cases through zink, those 29632 Vulkan cases, 11150 more of the render pass changes and
12797 of the synchronization groups; NOTES.txt has the counts.

### Environment

| variable | set in | needed |
|---|---|---|
| `PVR_I_WANT_A_BROKEN_VULKAN_DRIVER=1` | `/etc/environment.d/50-cappu-gpu.conf`, `/etc/environment`, the `phosh.service` drop-in | yes: without it the Vulkan driver hides this GPU (the upstream gate in `pvr_physical_device.c`). Android sets the same as the property `mesa.pvr.i.want.a.broken.vulkan.driver` (`init.cappu.rc`) |
| `ZINK_DEBUG=rp` | the same three | no: zink 26.3 turns render pass tracking on by itself for this driver (`zink_screen.c`). Still set |
| `WLR_RENDER_DRM_DEVICE=/dev/dri/renderD128` | `/etc/environment`, the drop-in | kept, but Phosh through GDM also ran without it (wlroots then renders through kmsro), at the same 15 fps. The script's comment that phoc "has to be pointed at the render device" says more than was found |
| `WLR_RENDERER=gles2` | `/etc/environment`, the drop-in | wlroots' GLES renderer. Its Vulkan renderer, with Nura's patches, was tried and was not faster (28.9 against 28.5 fps) |

`MESA_LOADER_DRIVER_OVERRIDE` is not set, on purpose. The first image set it to `zink`,
and that was what kept GDM (mutter) and Mir from starting. Mesa's loader maps the kernel
driver `powervr` to zink by itself (`pipe_loader_drm.c`), and for the display controller
(`mediatek-drm`, `card1`), which has no GPU, it picks kmsro, which renders on the
PowerVR. With the override, GBM on `card1` was zink as well and found no Vulkan device
for it: the greeter logged "Failed to open gpu /dev/dri/card1 ... Failed to create gbm
device" and "Failed to setup: No GPUs found". Without it mutter took `card1` with atomic
modesetting and a GBM renderer.

## Video

What the video hardware does under Ubuntu, and what it took. The measurements are in
[bring-up-log.md](bring-up-log.md), "Video at the panel's size (2026-12-21)".

The VPU firmware. The image as built has none, and at boot `vpu_p.bin` failed with -2.
Ubuntu's `linux-firmware-mediatek` (20260319.git217ca6e4-0ubuntu1.2 on the tablet) has
it as `mediatek/mt8173/vpu_d.bin.zst` and `vpu_p.bin.zst` under `/usr/lib/firmware`.
The kernel finds the compressed files only with `CONFIG_FW_LOADER_COMPRESS` and
`CONFIG_FW_LOADER_COMPRESS_ZSTD` (`cappu-spike.config`), which `cappu-rc7-next` has
since `b7de9ee683d6`; the kernels before it did not. It was installed on the tablet by
hand:

    apt-get install --no-install-recommends linux-firmware-mediatek

The encoders and the MDP. GStreamer 1.28.2 as Ubuntu builds it crashed in
`v4l2h264enc` and `v4l2vp8enc` on the first frame, and with that fixed `v4l2h264enc`
still lost the first two frames, the IDR picture among them. `ubuntu/gst-plugins-good/`
rebuilds Ubuntu's source package 1.28.2-2ubuntu0.7 with five patches as
`1.28.2-2ubuntu0.7+cappu5`
([../ubuntu/gst-plugins-good/README.md](../ubuntu/gst-plugins-good/README.md)). Only
`gstreamer1.0-plugins-good` of it is installed on the tablet, with apt, over Ubuntu's
build; the next Ubuntu update of the package replaces it. `v4l-utils` went in beside it.
After installing, delete GStreamer's registry cache (`~/.cache/gstreamer-1.0/registry.*.bin`)
and check with `gst-inspect-1.0 v4l2h264enc` and `gst-inspect-1.0 video4linux2`.

The build takes a shortcut. The host's qemu-user-static is 8.2.2 and lacks `openat2()`,
which Ubuntu 26.04's tar uses for every file, so `build-gst-good.sh` unpacks the source
with the host's `dpkg-source` and runs `dh_builddeb` on the host. The host's dpkg and
debhelper must then be the chroot's versions; the script checks that. With a qemu-user
that has `openat2()` both steps could run in the chroot.

With the package, both encoders (H.264 and VP8, up to 1920x1088 in steps of 16, with the
profile and level given in the caps, for example level 4.2) and the MDP (`v4l2convert`)
work through GStreamer. The eight test pipelines of
`userspace/tests/video/gst-panel-test.sh` gave 60 of 60 frames each, at 42.2 to 48.6 dB
PSNR.

The decoders. The hardware decoder writes only MediaTek's tiled MT21C, which neither
GStreamer nor FFmpeg knew. Patches 0004 and 0005 of the package (Alex Novak's, from
Nura's postmarketOS port, ported to 1.28.2) register each decoder as a bin of the decoder
and `v4l2convert`, the MDP, which reads MT21C and imports the decoder's buffers without a
copy; `decodebin` and `playbin` take them (rank primary + 1). H.264 (constrained baseline,
main, high), VP8 and VP9 decode to NV12 identically, frame for frame, to openh264 and
libvpx at 1280x720 and 1920x1080 (`userspace/tests/gpu-bench/gst-decode-check.sh`); 1080p
H.264 needs the kernel of 2026-12-23 ([bring-up-log.md](bring-up-log.md), "Mesa 26.3.3
and hardware decoding in GStreamer"). Without GStreamer, `userspace/tests/video/vdec-test.c`
decodes at the V4L2 level, bit-exact at the panel's 1536x2048 both ways. VP8 frames wider
than 1024 pixels that keep the previous frame's segment map decode wrong. That is a limit
of the VPU firmware, the same under Android.

`build-rootfs.sh` installs none of linux-firmware-mediatek, v4l-utils and the GStreamer
package, so a newly built image has no hardware video until they are added.

## Sleep

`/sys/power/mem_sleep` offers `s2idle [deep]`. Deep sleep through the SPM has been the
default on `cappu-rc7-next` since `a2502d247303`, which dropped `mem_sleep_default=s2idle`
from the built-in command line, so logind's suspend ("mem") is deep sleep. Ubuntu
(systemd 259) has no `sleep.conf` override. `echo s2idle > /sys/power/mem_sleep` goes
back to suspend-to-idle. The driver and the tests under LineageOS 24:
[bring-up-log.md](bring-up-log.md), "Deep sleep (2026-12-21)".

Tested under Ubuntu on 2026-12-21, kernel `7.4.0-rc7-00123-ga2502d247303`: three
suspends, each ended by the RTC alarm 30 s later, run from a transient unit so that they
outlast the USB link:

    systemd-run --unit=cappu-deeptest --collect sh -c 'for n in 1 2 3; do rtcwake -m no -s 30; systemctl suspend; sleep 60; cat /sys/power/suspend_stats/success /sys/power/suspend_stats/fail /sys/power/pm_wakeup_irq >> LOG; done'

All three worked: `suspend_stats` success went 1, 2, 3 with no failure, and the wake-up
interrupt was the RTC's, through the EINT controller (20). Phosh locked, the panel came
back, and es2gears ran at 28.5 to 30.2 fps after unlocking.

The USB link drops during sleep: run `tools/link-up.sh` on the host after each resume,
and `loginctl unlock-session 1` before measuring frame rates. Phosh's idle suspend drops
the link as well.

Not done under Ubuntu: no current or battery measurement (under LineageOS 24, 20 minutes
of its own suspends drew about 27 mA in deep sleep against 156 mA in suspend-to-idle),
and no wake by the power key or the cover.

## Moving to the other systems

Since 2026-12-24 `cappu-restart-to-menu.service` writes `menu` to the kernel's exit
setting (`cappu_spike.exit`) once `multi-user.target` is reached, so a plain
`systemctl reboot`, a panic and a watchdog reset all end in the boot menu, whichever slot
it is in, and the menu starts its default (LineageOS 24 on the tablet).
`cappu-boot reboot` writes `menu` too and removes `/run/systemd/reboot-param`;
`cappu-boot reboot ubuntu-*` comes back to Ubuntu, and `cappu-boot next ENTRY` picks the
entry for the next start only. Two restart words override the setting for one restart:
`recovery` (`systemctl reboot recovery`) goes to LineageOS 19.1, in the recovery slot
since 2026-12-24, and `bootloader` to LK's fastboot. Before a system writes `menu` the
kernel's default exit is fastboot.

The name `menu` came with kernel 134 (`cappu-rc7-perf2`, f3f84e86b395). Version 0.3 of
`cappu-tablet` wrote `recovery`, then the name of the menu's slot; kernel 134 still takes
that name as `menu`. Tried on 2026-12-24, before the slot swap, on kernel 133 with
version 0.3: a plain restart reached LineageOS 24 through the menu. Not tried yet: Ubuntu
on kernel 134 with version 0.4 writing `menu` at start. Before all this the
image wrote `recovery` to `/run/systemd/reboot-param` at every boot, which sent each
restart to LineageOS 19.1 (the restart word `recovery` means 19.1 on this tablet); the
file is gone from `build-rootfs.sh` and from the tablet. All the ways between the
systems: [multiboot.md](multiboot.md).

## Not done and known issues

- Sound is off on purpose. The speaker amplifiers (TFA9891) have no protection DSP, and
  the safe routes and levels of Android's script have not been ported. The sound
  servers are masked, and ALSA's default PCM is a null device so that programs that fall
  back to ALSA stay away from the card too.
- The image has no Wi-Fi profile. Wi-Fi did work under Ubuntu on 2026-12-21 (an address
  from DHCP, the default route, apt over it), but how it was set up was not recorded.
- Not tried by a person under Ubuntu: Phosh's on-screen keyboards, the keys below the
  panel, the volume keys, auto-rotation and Bluetooth pairing. libinput sees the touch
  panel and the keys. The rotation file is right by analysis and matches Neur-alx's
  port, but nobody has looked at the picture since (the tablet lay flat). On a running
  system the file takes `systemd-hwdb update` and `udevadm trigger`, then a restart of
  iio-sensor-proxy and of the Phosh session.
- X11 clients under Xwayland get Ubuntu's Mesa, since mesa-cappu has no GLX. Untested.
- `build-rootfs.sh` in its present form has never run from start to end. A run of an
  earlier version into a test place passed on 2026-12-21, with mesa-cappu cappu14. GDM,
  Lomiri, the GNOME desktop, `asound.conf`, the deviceinfo file, the removal of the
  loader override and the debugging tools came later: they were made on the tablet
  first and then written into the script. The `USERNAME`, `PUBKEY`, `PASSWORD` and
  `TIMEZONE` variables came after that run as well. The system on the tablet is the first
  image of 2026-12-20 with those changes made in place.
- The script is not safe to run twice on the same image: it appends to
  `/etc/environment` and to `/etc/gdm3/custom.conf`, so a second run doubles those
  lines.
- The script does not check the ubuntu-base tarball.
- The `.sha256` files of the Mesa packages hold the package's absolute path, so the
  check in `build-rootfs.sh` only passes with the package where it was built.
- Seen at the first boot and not looked at since: upowerd logged a battery percentage of
  "nan" every 5 s, and Phosh has no screenshot tool.
