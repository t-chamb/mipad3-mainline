# Multi-boot: LineageOS 19.1, LineageOS 24 and Ubuntu on one eMMC

Since 2026-12-20 the tablet carries three systems on its own storage. LineageOS 19.1 keeps
its own data partition, now 12 GiB. LineageOS 24 and Ubuntu 26.04 live in logical volumes
of one LVM volume group, `cappu`, on a partition that used to be an empty spare. A mainline
kernel whose init, `cappu-helper`, shows a boot menu on the panel starts the system chosen
there. Since 2026-12-24 the menu lists boot entries in the Boot Loader Specification's
format from a volume of their own, `cappu/boot`, and starts each with kexec: Ubuntu with
its own packaged kernel and initramfs, LineageOS 24 with its own kernel (see "Boot entries
and kexec").

Since the slot swap of 2026-12-24 the boot slot holds the boot menu and the recovery slot
holds LineageOS 19.1's boot image, so a power-on without a key reaches the menu. From
2026-12-20 to 2026-12-24 it was the other way round: 19.1 in the boot slot, where it had
always been, and the menu in the recovery slot. "The two slots" has the reasons.

Related subjects are in other documents:

| subject | document |
|---|---|
| building the kernel and the boot images, writing them to the slots | [building.md](building.md) |
| the boot chain (secure boot, LK) and what a boot menu can hook into | [boot-chain.md](boot-chain.md) |
| building LineageOS 24, its properties and switches | [lineageos-24.md](lineageos-24.md) |
| the Ubuntu root file system | [ubuntu.md](ubuntu.md) |
| LineageOS 19.1 and its kernel patches | [../lineageos-19.1/README.md](../lineageos-19.1/README.md) |
| every script | [../tools/README.md](../tools/README.md) |
| the dated notebook | [bring-up-log.md](bring-up-log.md) |

The scripts named here are in `tools/` and `tools/multiboot/`. They carry the paths of the
machine they were written on: `/mnt/aosp/tmp/work` as the work directory (with
`multiboot/`, `cappu-init/` and the toybox build in it), `/mnt/aosp/mainline` for the
kernel tree and this repository, and `/mnt/aosp/lineage-19.1` and `/mnt/aosp/lineage-24.0`
for the Android trees. Set or edit those before running them anywhere else.

## What is on the eMMC

The eMMC has 122142720 sectors of 512 bytes. Its GPT has 128 entries, 31 of them in use.
The conversion changed two entries, 27 and 31, and kept their type and unique GUIDs.

| entry | name | sectors | size | holds |
|---|---|---|---|---|
| 7 | boot | 60416 to 191487 | 64 MiB | the boot slot: the boot menu image (mainline kernel, `cappu-helper` as init); until 2026-12-24 LineageOS 19.1's boot image |
| 8 | recovery | 191488 to 322559 | 64 MiB | the recovery slot: LineageOS 19.1's boot image, its 3.18 kernel with the f_fs fixes and patch 0004; until 2026-12-24 the boot menu image |
| 27 | lvm (was bk2) | 33996800 to 122140671 | 43039 MiB | the LVM physical volume of group `cappu` |
| 31 | userdata | 8830976 to 33996799 | 12288 MiB (was 55328 MiB) | LineageOS 19.1's /data, ext4 |

- Entry 27 was "bk2": 32 MiB of zeros at sectors 999424 to 1064959. That range is now a
  hole that no entry covers.
- Entry 31 kept its start. Entry 27 begins at the sector after entry 31's new end and runs
  to the last whole MiB below the backup table.
- The entry numbers did not change, so the device names stay: the physical volume is
  `/dev/mmcblk0p27` (partition name `lvm`), 19.1's data is still `/dev/mmcblk0p31`, the
  boot slot `/dev/mmcblk0p7` and the recovery slot `/dev/mmcblk0p8`. The order of the
  entries no longer follows the disk: entry 27 lies behind entry 31.
- Every other entry is as it was. LineageOS 24 does not use the real misc partition (see
  below).

The kernel has to show all 31 partitions. The arm64 defconfig sets
`CONFIG_MMC_BLOCK_MINORS=32`; the Kconfig default of 8 would stop at p7. Device-mapper is
built in: the defconfig has it as a module, and `cappu-android.config` sets
`CONFIG_BLK_DEV_DM=y`.

### The volume group

Group `cappu` on `/dev/mmcblk0p27`. Its data starts 1 MiB into the partition (`pe_start`
2048 sectors), extents are 4 MiB, and lvm gives the group's size as <42.03 GiB.

| volume | size | extents | activated | holds | device under LineageOS 24 |
|---|---|---|---|---|---|
| los24_system | 6144 MiB | 0 to 1535 | read-only | LineageOS 24's system image, mounted as / | dm-0 |
| los24_vendor | 1024 MiB | 1536 to 1791 | read-only | /vendor | dm-1 |
| los24_data | 16384 MiB | 1792 to 5887 | read-write | /data | dm-2 |
| los24_metadata | 64 MiB | 5888 to 5903 | read-write | /metadata | dm-3 |
| los24_misc | 4 MiB | 5904 | read-write | /misc, in place of the misc partition | dm-4 |
| linux_root | 10240 MiB | 5905 to 8464 | read-write | Ubuntu 26.04's root, ext4 labelled `linux_root` | dm-5 when activated by hand |

Free: 8.96 GiB (18.96 GiB before linux_root was added).

- "Read-only" is how the helper activates the volume for one boot
  (`read_only_volume_list`). The volumes' own flags are not set: from 19.1, or with lvm
  under LineageOS 24, every volume can be written.
- LineageOS 24's fstab knows its volumes only by number: `/dev/block/dm-0` for /system,
  dm-1 /vendor, dm-2 /data, dm-3 /metadata, dm-4 /misc. That is why the helper activates
  them in a fixed order and stops the boot when one comes up under another number.
- los24_misc takes the message for the bootloader that Android's init writes before
  `reboot recovery`. The real misc must never get one: LK would start the recovery slot
  at every start, ahead of the keys (see "The two slots"). It plays the part `misc.img`
  played in the image-file mode ([bring-up-log.md](bring-up-log.md), "From one system
  to the other, and three things found on the way (2026-11-26)").
- Under the Linux entry, linux_root is the only volume the helper activates, and it mounts
  it by name, `/dev/mapper/cappu-linux_root`.

### Why LVM

Before the conversion LineageOS 24 ran from image files in `/data/los24` on 19.1's data
partition ([bring-up-log.md](bring-up-log.md), "Standalone: LineageOS 24 from the tablet's
own storage (2026-11-23 night)"). That arrangement was given up for two reasons: image
files inside another system's file system are awkward to grow or shrink, and a broken 19.1
file system would take the other systems down with it.

With a volume group the systems share only the partition table and the LVM metadata. Each
system's files are in volumes of their own. Volumes can be made, grown and removed without
touching the partition table again. Growing or shrinking a volume has not been tried yet.

19.1 kept 12 GiB for its data, and the remaining 42 GiB went to the group.

### Why an existing entry was reused

The stock LK stops with an assertion when the GPT has more than 31 entries in use. `lk.bin`
holds the strings `partition_count < NUM_PARTITIONS`, `platform/mt8173/partition_parser.c`
and `ASSERT FAILED at (%s:%d): %s`. Its entry loop, which reads four entries per 512-byte
sector, compares the count with 31 (`cmp r3, #31` at 0x41e058d2, load base 0x41e00000) and
takes the assertion path when the count is above 31. The tablet already had 31 entries in
use, so a new partition was not possible. An entry had to change its role.

Four entries held only zeros, on the tablet and on a factory backup: oops (p23), splash
(p24), bk1 (p26) and bk2 (p27). LK and the preloader do not name them, and neither does
19.1's fstab. bk2 (32 MiB) was taken. `gpt-plan.py` and the helper's `gptwrite` both refuse
a table with more than 31 entries in use.

The preloader is thought to take the whole 128-entry table. That was not checked; only
LK's limit was disassembled.

## The two slots

LK picks the slot, and LK cannot be changed: it is signed, and secure boot is fused on
([boot-chain.md](boot-chain.md)). A cold power-on always loads the boot slot. LK loads the
recovery slot only for one of three things: the RTC's recovery flag (RTC_PDN1 bits 5:4 =
01), a bootloader message `boot-recovery` in the misc partition, or Volume Up held at
power-on. Volume Down held at power-on is fastboot.

From 2026-12-20 the menu was in the recovery slot and 19.1 stayed in the boot slot. A
power-on therefore went to 19.1 unless Volume Up was held, and restarts reached the menu
only because the systems set the RTC flag before them. A permanent `boot-recovery` message
in misc would have sent every start to the recovery slot, but LK checks it before the keys:
Volume Down would no longer reach fastboot, and 19.1 would have been unreachable without
more workarounds. That was rejected. On 2026-12-24 the two images changed places instead:

| slot | partition | holds | LK loads it |
|---|---|---|---|
| boot | `mmcblk0p7` | the boot menu image, `boot-loader2.img` (see "The image") | at a power-on without a key, a restart with no flag set, and a start to charge |
| recovery | `mmcblk0p8` | LineageOS 19.1's boot image, its kernel with patch 0004 | with Volume Up held at power-on, or after a restart with the RTC recovery flag |

19.1's recovery-slot image was made with `lineageos-19.1/mkboot19.sh` from its new kernel
(`Image.gz-dtb`) and the boot image it replaced as the donor, then run through
`tools/los-boot-ramoops.py`. It has the same ramdisk, device tree and command line as
before; only the kernel changed. `mkboot19.sh` leaves out `--os_version` and
`--os_patch_level` when the donor's OS version is 0.0.0, since mkbootimg cannot parse the
patch level `2000-00` it would otherwise be handed.

Patch 0004 ([../lineageos-19.1/README.md](../lineageos-19.1/README.md), commit "cappu: the
recovery partition holds Android: boot it as a normal boot" on `cappu-19.1-ffs-aio`) is
what lets 19.1 run from the recovery slot. LK passes `RECOVERY_BOOT` in `atag,boot` when
it loads that slot, and without the patch the 3.18 kernel behaves as a recovery:
`mtkfb_blank()` returns without blanking, so the screen never turns off and the tablet
never suspends, mtkfb treats the panel as in factory mode, and the fuel gauge takes its
start value from the RTC. The patch takes `RECOVERY_BOOT` as `NORMAL_BOOT` where
`drivers/misc/mediatek/boot/mt_boot_common.c` reads the mode. On the tablet
`/sys/class/BOOT/BOOT/boot/boot_mode` reads 0 and screen-off runs early_suspend and
lcm_suspend (2026-12-24).

The mainline kernel works with either layout. It reads the boot mode LK used for the menu
from `/chosen/atag,boot`: mode 2 (`RECOVERY_BOOT`) means the menu came from the recovery
slot, any other the boot slot. kexec passes LK's `/chosen` on, so a system the menu started
sees the mode LK used for the menu. The log says which, for example `cappu-spike: LK started
the menu in boot mode 0: the menu is in the boot slot`, and the RTC flags for each exit
follow from it (see "Moving between systems").

### Writing the two slots

From LK's fastboot (Volume Down at power-on):

    fastboot flash boot spike/boot-loader2.img
    fastboot flash recovery LINEAGE19-RECOVERY-SLOT.img

From a running Ubuntu, as root, which is how it was done on 2026-12-24: check that
`/sys/class/block/mmcblk0p7/uevent` says `PARTNAME=boot` and `mmcblk0p8` says
`PARTNAME=recovery`, write each image with `dd if=IMG of=/dev/mmcblk0pN conv=fsync`, then
compare the partition with the image using `cmp`. The way back is in "Back to the slot
layout before 2026-12-24". The helper's `@recv` (and so `tools/spike-shell.py --upload
FILE recovery`) writes only the recovery slot, which now holds 19.1, not the menu.

## The boot menu

### Boot entries and kexec

Since 2026-12-24 the menu image, now in the boot slot, is a loader: its configuration
(`tools/android-boot-lvm-loader.conf`) has the line `loader boot`, and the menu lists the
entries on the volume `cappu/boot` instead of starting a system on its own kernel. The
volume is laid out as the Boot Loader Specification's boot partition, the same files
systemd-boot reads:

| file on cappu/boot | what it is | written by |
|---|---|---|
| `loader/entries/NAME.conf` | one type #1 entry: `title`, `version`, `sort-key`, `linux`, `initrd` (any number), `options` (any number, joined) | Ubuntu's `kernel-install` (layout `bls`) for its kernels; `tools/multiboot/install-boot-entry.sh` for LineageOS 24 |
| `loader/loader.conf` | `default GLOB` (matched against the entry names), `timeout SECONDS` | `cappu-boot default`, `cappu-boot timeout` under Ubuntu |
| `loader/oneshot` | the entry for the next start only; the loader removes it when it reads it | `cappu-boot next`, `cappu-boot reboot ENTRY` |
| `ubuntu/VERSION/linux`, `.../initrd.img-VERSION` | Ubuntu's kernel (gzip) and initrd | `kernel-install` |
| `los24/linux`, `los24/initrd` | LineageOS 24's kernel and the helper's ramdisk without a menu (`tools/android-boot-lvm-direct.conf`) | `install-boot-entry.sh` |

The entries are sorted as the specification says (by sort key, then newest version
first). Paths must start with `/` and have no `..`. `timeout 0` waits for a key (in
systemd-boot it means no menu). A `devicetree` line is ignored: `kexec_file_load()` hands
the next kernel the device tree LK gave the loader, `/chosen` included. `efi` and `uki`
entries are skipped. `cappu-helper entries [DIR]` prints what the menu would show from a
directory, changing nothing; under Ubuntu, `cappu-boot list` runs it on `/boot`.

Starting an entry: the kernel is unpacked to `/tmp` if it is gzip (toybox `zcat`), several
initrds are joined into one, and `kexec_file_load()` loads and checks them with the
entry's `options` as the command line. Then the dead-man timer is stopped, the volume
unmounted, and `reboot(LINUX_REBOOT_CMD_KEXEC)` runs every driver's shutdown hook and
takes the other cores down with PSCI CPU_OFF. The hardware watchdog keeps running; the
next kernel's mtk-wdt driver takes it over about 0.4 s into its boot. A start that fails
puts a line on the panel and the menu back, waiting for a key; nobody pressing one for
two minutes then powers the tablet off. When the volume is missing or has no usable
entry, the built-in LineageOS 24 and Linux entries below stand in.

The kernels started this way are built with `cappu-target.config`: the command line is
the entry's, not the built-in one (the loader's kernel keeps `CONFIG_CMDLINE_FORCE`,
because what LK passes is not a usable command line). The kernel's `bindeb-pkg` makes
Ubuntu's package of it, `linux-image-7.4.0-rc7-cappu-...`; since 2026-12-24 Ubuntu and the
LineageOS 24 entry both have 7.4.0-rc7-cappu-00134-gf3f84e86b395 (LineageOS 24's put in
place by `install-boot-entry.sh` with `VERSION` set to it). Under Ubuntu the package
`cappu-tablet` (`ubuntu/cappu-tablet/`, built by `ubuntu/build-cappu-tablet.sh`) holds the
rest: `/etc/kernel/install.conf` (layout `bls`, `/boot`), the entry token `ubuntu`, the
command line in `/etc/kernel/cmdline`, the hooks that run `kernel-install` after a kernel
package or `update-initramfs`, an initramfs-tools hook that adds the GPU, Wi-Fi and
Bluetooth firmware the built-in drivers ask for before the root file system is there,
`boot.mount`, `cappu-tablet.service` (the charger guard, USB gadget and serial shell that
the helper's children ran before, as `cappu-helper daemon`), systemd holding the
hardware watchdog (30 s), `cappu-restart-to-menu.service` and `cappu-boot`.

Tried on 2026-12-24, before the slot swap: the menu image with the loader in the recovery
slot, a one-shot Ubuntu entry, Ubuntu up
46 s after "restart to recovery" in 19.1 on its packaged kernel and initramfs-tools'
initrd (GPU, Wi-Fi, Bluetooth, panel, the USB link from `cappu-tablet.service`; 11 s from
kernel to a running system); then a plain restart from Ubuntu, the menu's default,
LineageOS 24 on its own entry, `sys.boot_completed` 1. The first kexec on 2026-12-23
found the panel's TPS65132 bias regulator shut down by the old kernel and not answering;
the kernel fix is the commit "regulator: tps65132: do not read a shut-down chip at
registration".

### What happens at power-on

| at power-on | lands in |
|---|---|
| no key | the boot menu, which starts its default (LineageOS 24) after 5 s |
| Volume Up held | LineageOS 19.1, from the recovery slot |
| Volume Down held | LK fastboot |
| a charger plugged into a tablet that is off | the menu's charging screen (see "Charging while off") |

LK starts the boot slot, where the menu is, at a power-on without a key and at every
restart that leaves no flag for it (see "Moving between systems"). The kernel runs
`cappu-helper` as init. Before the menu the helper:

- mounts the pseudo file systems and sends the kernel's console output to the second
  virtual terminal, so that the first one, on the panel, is free for the menu;
- starts a child that holds the SoC's hardware watchdog (30 s) and restarts the tablet
  after 600 s without a command from a host on the serial shell;
- starts a dead-man child that restarts the tablet 120 s later unless
  `/tmp/host-attached` exists by then (`tools/spike-shell.py` creates it);
- sets up charging;
- reads `/android-boot.conf` from the ramdisk.

With a `menu` line it shows the menu, after the charging screen when LK started the tablet
to charge. Without one it hands over to Android at once when `/init.real` is there, as the
older images did. A restart from the dead-man or from the host-silence check lands in LK
fastboot, the kernel's default exit.

### Charging while off

A charger plugged into a tablet that is off, or a power-off with the cable in, makes LK
start in its KPOC mode (boot mode 8), which loads the boot slot: the menu image handles it.
The helper reads LK's mode from `/proc/device-tree/chosen/atag,boot` (the third
little-endian word) and in KPOC shows on the panel

    Mi Pad 3
    Charging: N %
    Power key: boot menu

- The screen goes dark after 30 s. Any key lights it again.
- Power or Enter while the screen is lit goes on to the boot menu.
- When the charger reports `pg_stat` 0 twice (it is read every second), the helper syncs
  and powers off.
- Charging is set up as on every menu start (`charger_setup`, `charge_guard`). The 120 s
  dead-man and the host-silence restart are stopped while it waits.

The code is `charging_wait()`, `lk_boot_mode()` and `screen_blank()` in
`tools/cappu-helper.c`. Before the slot swap a power-off with the cable in started 19.1's
own charging mode from the boot slot; that is no longer reached. Tried on 2026-12-24: a
power-off from LineageOS 24 with the cable in, the charging screen, a key lit it, Power
opened the menu.

### Entries

| entry | shown when | word | what it does |
|---|---|---|---|
| LineageOS 24 | `/init.real` is executable and an `lvm`, `local` or `nbd` source is configured | android | activates the volumes in order and starts Android's first-stage init |
| Linux | both an `lvm` and a `linux` line are present; whether the volume exists is not checked | linux | mounts the Linux volume and starts its init |
| Rescue shell (USB) | always | rescue | stops the restart timers and serves the shell on the USB serial port |
| LineageOS 19.1 (restart) | always | stock | restarts with the word `recovery`, which the kernel turns into the RTC recovery flag: the recovery slot, where 19.1 is |
| Power off | always | off | syncs and powers off |

The table lists the built-in entries; with the loader, the boot entries of `cappu/boot`
take the place of the first two (see "Boot entries and kexec"). The default is the entry
whose word follows the seconds in the `menu` line. With no word, or a word that matches no
shown entry, it is the first entry. In the images built from the three configurations in
`tools/`, all five entries are shown. With the loader, the default comes from
`loader.conf`, whose `default` can only name a boot entry on the volume (`los24` or
`ubuntu`); the built-in LineageOS 19.1 entry cannot be made the default there.

### Keys and timers

The menu is drawn on `/dev/tty1`, the panel's text console: the title "Mi Pad 3", one line
per entry with the selected one in reverse video and marked `>`, "starts in N s" while the
clock runs, and the line "Volume keys: move     Power key: start".

| key | action |
|---|---|
| Volume down, or Down on a keyboard | next entry, wrapping round |
| Volume up, or Up on a keyboard | previous entry, wrapping round |
| Power, or Enter | starts the selected entry |

- The helper opens each of `/dev/input/event0` to `event15` that reports one of these
  keys. It looks again every second while it has fewer than two such devices: the keypad
  and the PMIC's power key come up while the menu is already on the panel.
- The default starts after the configured seconds. Any of the keys stops that clock and
  the dead-man timer (since 2026-12-24).
- With no clock running (`menu 0`, or after a key), the selected entry starts after 120 s
  without a key.
- The kernel log gets `menu: N entries, default "...", S s` and then `menu: "..."` with
  the choice. On the first Ubuntu boot these came at 4.13 s and 9.35 s.

A person chose "Linux" with the volume and power keys on 2026-12-23 (the kernel log has
`menu: 5 entries, default "LineageOS 24", 5 s` and then `menu: "Linux"`).

### What each entry does

LineageOS 24, with an `lvm` line in the configuration:

1. The USB network gadget comes up as 10.77.0.2 for a host that may be plugged in (not
   with `gadget off`). Nothing waits for a host.
2. The helper waits up to 10 s for the partition, then activates each `volume` in file
   order with `lvm lvchange -ay --sysinit VG/LV`, adding
   `--config activation{read_only_volume_list=["VG/LV"]}` for `ro`. It finds the new
   device through `/sys/block/dm-N/dm/name`. The Nth volume must be dm-N; otherwise it
   logs `lvm: NAME is dm-M, the fstab expects dm-N` and gives up.
3. The host-silence restart is switched off.
4. The handover: the `cappu-bringup` wakelock is taken unless the configuration says
   `sleep on` (Android's `init.cappu.rc` releases it when `persist.vendor.cappu.sleep` is
   1), the dead-man is stopped, the serial shell carries on in a child that runs its
   commands in Android's root, the console log level goes to 4, the helper's own mounts
   are let go, and `/init.real`, Android's first-stage init, replaces the helper.

Linux:

1. The USB network gadget as above. The `linux` volume is activated read-write.
2. `/dev/mapper/cappu-linux_root` is mounted on `/newroot`, as ext4 or else as f2fs.
3. Init is the one named in the `linux` line if it exists in the new root; otherwise the
   first of `/sbin/init`, `/usr/lib/systemd/systemd`, `/lib/systemd/systemd` and `/init`
   that exists.
4. The host-silence restart and the dead-man are stopped. The serial shell carries on in
   a child that runs its commands in the new root.
5. `/dev`, `/proc` and `/sys` are moved into the new root, the new root is moved onto
   `/`, and the helper chroots into it and runs init in its own place.

Rescue shell: the dead-man is stopped, the host-silence restart is switched off, and the
kernel's messages come back to the panel. The helper logs `rescue: shell on the USB serial
port, no restart timers` and serves the shell on `/dev/ttyGS0`. The hardware watchdog
stays armed, so a hung kernel is still reset. On the host the port is a `/dev/ttyACM*`
with USB vendor 0525; `tools/spike-shell.py` talks to it and needs root for the tty.

The ramdisk of an image with an `lvm` line has every toybox applet, `lvm`, `e2fsck`,
`resize2fs`, `mke2fs`, `tune2fs` and `dumpe2fs`, and `tools/multiboot/ondevice/lvm.conf` as
`/etc/lvm/lvm.conf`: only `/dev/mmcblk0p*` is scanned, no udev, no metadata backup or
archive, lock directory `/run/lock/lvm`. It is the place to repair volumes from.
`tools/spike-shell.py --upload FILE recovery` writes a boot image into the recovery slot
from there; since the slot swap that is 19.1's slot, and the menu's boot slot cannot be
written this way.

If the LineageOS 24 or the Linux entry fails, the helper logs `init: Android handover
failed, serving the shell instead` or `init: Linux did not start, serving the shell
instead` and goes into rescue mode as well.

### Configuration lines

The helper reads `/android-boot.conf`, which `mkandroid-bootimg.sh` puts into the ramdisk
from `$CONF`. One setting per line. Each line is tried against the forms below; a line that
fits none of them is ignored, which is what makes the `#` lines comments.

| line | meaning |
|---|---|
| `ip TABLET_ADDR NETMASK HOST_ADDR` | addresses on the USB network link; all three are needed. Default 10.77.0.2, 255.255.255.0, 10.77.0.1 |
| `mac TABLET_MAC HOST_MAC` | the gadget's two MAC addresses. Default 02:77:00:00:00:02 and 02:77:00:00:00:01, made-up local addresses |
| `lvm PARTITION VG` | the physical volume and its group. PARTITION is a device path or a GPT partition name, found through `PARTNAME=` in `/sys/class/block/mmcblk0p*/uevent` |
| `volume NAME [ro]` | Android's volumes in the order of its fstab (dm-0, dm-1, ...); `ro` activates read-only; at most 8 |
| `linux LV [INIT]` | the volume of the group that holds a Linux root, and optionally its init |
| `menu SECONDS [WORD]` | shows the menu. WORD (`android`, `linux`, `rescue`, `stock` or `off`) picks the default; SECONDS of 0 or less mean no countdown |
| `shell TTY` | where the serial shell listens; default `/dev/ttyGS0`, the USB serial gadget |
| `gadget off` | standalone boots leave the USB gadget alone, for a system that sets up its own |
| `sleep on` | standalone boots take no `cappu-bringup` wakelock: Android may suspend |
| `local PARTITION DIR`, `image NAME ro\|MiB` | the older image-file mode (`tools/android-boot-local.conf`); at most 8 images |
| `nbd /dev/nbdN PORT`, `crypt CIPHER HEXKEY` | the tethered mode with block devices from the host (`tools/android-boot.conf`); at most 8 `nbd` lines |

The names of groups and volumes must not contain `-`. Device-mapper doubles it in the
device's name, and the helper refuses such names.

The three multi-boot configurations differ only in the `menu` line and, for the rescue
one, in the wording of its comment:

| file | `menu` line | used for |
|---|---|---|
| `tools/android-boot-lvm.conf` (copy in `tools/multiboot/ondevice/`) | `menu 5 android` | the everyday image |
| `tools/android-boot-lvm-linux.conf` | `menu 5 linux` | Ubuntu by default |
| `tools/android-boot-rescue.conf` | `menu 5 rescue` | the conversion and repairs |

Their settings, without the comments:

    ip 10.77.0.2 255.255.255.0 10.77.0.1
    mac 02:77:00:00:00:02 02:77:00:00:00:01
    lvm lvm cappu
    volume los24_system ro
    volume los24_vendor ro
    volume los24_data
    volume los24_metadata
    volume los24_misc
    linux linux_root
    menu 5 android

`lvm lvm cappu` reads as "the partition named lvm holds the group cappu". As the comment
at the top of the files says, the Linux entry is offered whenever the `linux` line is
there; the helper does not check that the volume exists.

### The image

`tools/mkandroid-bootimg.sh` packs the image:

    [CONF=FILE] [IMG=NAME] [TOOLS=DIR] mkandroid-bootimg.sh [RAMDISK]

The ramdisk defaults to the LineageOS 24 build's `ramdisk.img`. Android's init becomes
`/init.real`, the helper becomes `/init`, and `$CONF` becomes `/android-boot.conf`. Set
`CONF`: its default is `android-boot.conf` of the work directory, the tethered mode. When
the configuration has an `lvm` line, the script also needs the static tools of
`tools/multiboot/build-tools.sh` (`TOOLS`, default `multiboot/out/arm64` in the work
directory) and adds `lvm`, `e2fsck`, `resize2fs`, `mke2fs`, `tune2fs` and `dumpe2fs`, every
toybox applet (listed by running toybox under `qemu-aarch64-static`), `/etc/lvm/lvm.conf`,
`/run` and `/newroot`. The image goes to `spike/`. A new kernel under an existing ramdisk
is a job for `tools/swap-kernel-bootimg.sh`. The images carry proprietary firmware and are
not published. Details are in [building.md](building.md).

The static tools and the helper:

    bash tools/multiboot/build-tools.sh arm64      # x86_64 for a native test
    aarch64-linux-gnu-gcc -static -O2 -Wall -D_GNU_SOURCE -o cappu-helper cappu-helper.c

`build-tools.sh` builds LVM2 2.03.44 and e2fsprogs 1.47.4 statically, with libaio 0.3.113
taken from Debian's copy of the original tarball (the project's own release directory is
gone). It downloads from sourceware.org, mirrors.edge.kernel.org and deb.debian.org and
prints the tarballs' SHA-256 sums; it does not compare them with fixed values. The results
are `lvm`, `dmsetup`, `e2fsck`, `resize2fs`, `mke2fs`, `tune2fs`, `dumpe2fs` and `debugfs`.

The images that went onto the tablet are local files in `spike/`, not published. The
conversion used one built from `android-boot-rescue.conf` (`boot-rescue-rc7-base.img`),
and the first everyday image was built from `android-boot-lvm.conf`
(`boot-lvm-rc7-base.img`); both have the `cappu-rc7` kernel,
7.4.0-rc7-00108-gc1526e8aa3fa.

Since the slot swap of 2026-12-24 the boot slot holds `boot-loader2.img`, the loader built
from `android-boot-lvm-loader.conf` with the kernel 7.4.0-rc7-00134-gf3f84e86b395
(`cappu-rc7-perf2`):

    S=KERNEL-TREE O=BUILD-DIR CONF=WORK/android-boot-lvm-loader.conf IMG=boot-loader2.img \
        tools/mkandroid-bootimg.sh

Before the loader, the recovery slot held `boot-lvm-rc7-perf5.img`: the `cappu-rc7-next`
kernel, 7.4.0-rc7-00132-gcbb0ece566e0 (from 2026-12-23; before that
`boot-lvm-rc7-perf4.img` with 7.4.0-rc7-00131-g9918dd7deffd, earlier that day
`boot-lvm-rc7-perf3.img` with 7.4.0-rc7-00130-g86cba18691a4 from 2026-12-22, and
`boot-lvm-rc7-next3.img` with 7.4.0-rc7-00125-gb7de9ee683d6), put under the ramdisk of
`boot-lvm-rc7-base.img` with `swap-kernel-bootimg.sh`, so LineageOS 24 is the default after
5 s. The same kernel under the ramdisk of `boot-lvm-rc7-base-linux.img` makes
`boot-lvm-rc7-perf5-linux.img`, with Linux as the default. Kernels before 00134 take the
menu to be in the recovery slot, so these older images belong only in the old layout.

## Moving between systems

Two mechanisms decide where a restart lands. Both are in the kernel's `cappu-spike` driver.

- `/sys/module/cappu_spike/parameters/exit` names the place the next restart, panic or
  watchdog reset lands in: `menu`, `lineage19` or `fastboot`. The kernel sets the flags in
  RTC_PDN1 that LK acts on at the next start: bit 13 for fastboot, bits 5:4 = 01 for the
  recovery slot, neither for the boot slot. Which slot `menu` and `lineage19` need comes
  from the slot LK started the menu from (see "The two slots"); with the menu in the boot
  slot, `menu` sets no flag and `lineage19` the recovery flag. The kernel starts with
  `fastboot`, and a system writes `menu` once it is up, so a failure before that ends in
  fastboot and cannot loop. The names from when the menu was always in the recovery slot
  still work and mean the same places as before: `normal` is `lineage19`, `recovery` is
  `menu`. `cappu_spike.fastboot` is the same switch as a boolean (off is `lineage19`).
  Reading `exit` gives the new name.
- Two reboot words override the flag for one restart: `bootloader` is fastboot, and
  `recovery` is LineageOS 19.1. 19.1's own 3.18 kernel sets the RTC recovery flag for
  `reboot recovery`, which now leads to 19.1 itself; a plain restart from 19.1 sets no flag
  and lands in the menu. So "restart to recovery" leads to 19.1 from every system, and a
  plain restart from every system leads to the menu.

The background is in [bring-up-log.md](bring-up-log.md), "Out of LineageOS 24 without a
host (2026-11-25)" and "From one system to the other, and three things found on the way
(2026-11-26)".

| from | how | lands in | tried on the tablet |
|---|---|---|---|
| power-on | no key | the menu, then after 5 s its default, LineageOS 24 | yes, 2026-12-24 |
| power-on | Volume Up held | LineageOS 19.1 | yes, 2026-12-24 |
| power-on | Volume Down held | LK fastboot | LK's own; the swap did not change it |
| LineageOS 19.1 | Restart | the menu, then its default | yes, 2026-12-24: the menu, LineageOS 24, the `cappu-spike` line quoted in "The two slots", `exit` reading `menu` |
| LineageOS 19.1 | `reboot recovery`, or Restart, Recovery in the power menu | LineageOS 19.1 | from the code; before the swap this led to the menu (2026-12-20) |
| LineageOS 24 | `reboot recovery`, or Restart, Recovery in the power menu | LineageOS 19.1 | before the swap (2026-12-20); since then from the code |
| LineageOS 24 | Restart; a panic or watchdog reset after `sys.boot_completed` | the menu, then its default | in the image-file mode (2026-11-25 and 2026-11-26), where the recovery slot started LineageOS 24 directly; since the swap `exit` reads `menu` under LineageOS 24 |
| LineageOS 24 | Power off with the cable in | the menu's charging screen | yes, 2026-12-24 |
| LineageOS 24 | `reboot bootloader` | LK fastboot | in the image-file mode (2026-11-25 and 2026-11-26) |
| LineageOS 24 | any reset before `sys.boot_completed` | LK fastboot | from the code; before 2026-11-25 every exit from this kernel landed there |
| boot menu | "LineageOS 19.1 (restart)" | LineageOS 19.1 | not recorded on the tablet; in the x86 QEMU rehearsal |
| boot menu | "Linux", "Rescue shell (USB)" | Ubuntu, the serial shell | yes, as the default of their image; "Linux" also by key (2026-12-23) |
| helper's serial shell | `/bin/cappu-helper restartto recovery` | LineageOS 19.1 | yes, at the end of the conversion (2026-12-20), before the swap |
| helper's serial shell | `/bin/cappu-helper restartto bootloader` | LK fastboot | no |
| Ubuntu | `systemctl reboot`, or `cappu-boot reboot [ENTRY]` | the menu, then ENTRY or its default | yes, 2026-12-24, before the swap |
| Ubuntu | `systemctl reboot recovery` | LineageOS 19.1 | from the code |
| Ubuntu | a panic or watchdog reset after `multi-user.target` | the menu, then its default | from the code |
| LK fastboot | `fastboot reboot` | the boot slot: the menu | before the swap it led to 19.1 (2026-11-25); since then not recorded |
| LK fastboot | `fastboot oem reboot-recovery` | the recovery slot: LineageOS 19.1 | not recorded since the swap |

Also tried on 2026-12-24: 19.1 started from the recovery slot reports boot mode 0 and
blanks its panel (patch 0004, see "The two slots").

Recovery in the power menus needs Advanced restart (Settings, System, Buttons, Power menu;
or `settings put --lineage secure advanced_reboot 1`).

Under Ubuntu, `cappu-restart-to-menu.service` (package `cappu-tablet`) writes `menu` to
the exit parameter once `multi-user.target` is reached, and `cappu-boot reboot` writes it
too (both wrote `recovery`, the old name of the same place, before `cappu-tablet` 0.4).
Ubuntu's kernel package is `7.4.0-rc7-cappu-00134-gf3f84e86b395`; that it writes `menu` at
boot on this kernel has not been tried yet. LineageOS 24's `init.cappu.rc` still writes
`recovery` at `sys.boot_completed`, which with kernel 00134 means `menu`; changing it to
`menu` waits for the next vendor image. Until 2026-12-24 `build-rootfs.sh` wrote
`/etc/tmpfiles.d/cappu-reboot.conf` instead, which made every `systemctl reboot` carry the
word `recovery` and so land in 19.1; it was removed from the script and the tablet (a copy
is in `/var/backups/cappu-tuning/2026-12-24/`). `cappu-boot reboot` also removes a
leftover `/run/systemd/reboot-param`.

## How the conversion was done

On 2026-12-20, after a rehearsal in QEMU, in the slot layout of the time (19.1 in the boot
slot, the menu images in the recovery slot, see "The two slots"), in this order:

1. A raw backup of 19.1's userdata, from 19.1 over adb (`backup-19.1.sh`).
2. The new partition table, made on the host from the tablet's own table (`gpt-plan.py`).
3. The rescue image written to the recovery slot from 19.1, and a restart into it.
4. `multiboot-convert.py`, stage by stage over the rescue shell: status, check, shrink,
   gpt, lvm, map. Then back to 19.1.
5. The LineageOS 24 volumes filled from 19.1 (`multiboot-fill.sh`).
6. The everyday image written to the recovery slot, and LineageOS 24 started from the
   volumes.

linux_root was added later the same evening, from LineageOS 24 (see "Adding the Linux
volume").

The tablet's table images, the backup and the logs carry the disk's and partitions' GUIDs,
and adb's lines can carry the tablet's serial number. None of them is published; the
repository's `.gitignore` keeps `*.img`, `*.bin` and `*.log` out.

### Rehearsal in QEMU

The conversion stages, the volumes and the menu ran in a virtual machine first. The backup
and the fill over adb were not rehearsed; in the arm64 guest, dd writes at the map's offsets
stood in for the fill. The guest has an emulated eMMC (`sdhci-pci` with an `emmc` device)
of the tablet's size: 122142720 sectors, the tablet's saved GPT, and an ext4
file system with 19.1's features in entry 31 (has_journal, ext_attr, dir_index, filetype,
extent, sparse_super, large_file, huge_file, uninit_bg, dir_nlink, extra_isize; no 64bit,
flex_bg or resize_inode). The guest kernels come from the tablet's kernel tree with
device-mapper, `MMC_SDHCI_PCI` and `MMC_BLOCK_MINORS` at 64.

| guest | kernel | user space | script |
|---|---|---|---|
| x86-64 under KVM | `build-vmkernel-x86.sh` | the host distribution's lvm and e2fsprogs, the helper built for the host | `vm/run-x86.sh`, `vm/rehearse-driver-x86.sh` |
| arm64 `virt` under TCG | `build-vmkernel.sh` | the tablet's own binaries: the helper, toybox, the static lvm and e2fsprogs | `vm/run-arm64.sh`, `vm/rehearse-driver-arm64.sh`, `vm/rehearse-arm64.py` |

    bash tools/multiboot/build-vmkernel-x86.sh
    GPT_DUMPS=DIR bash tools/multiboot/vm/rehearse-driver-x86.sh
    bash tools/multiboot/build-vmkernel.sh
    GPT_DUMPS=DIR bash tools/multiboot/vm/rehearse-driver-arm64.sh

- `GPT_DUMPS` is the directory with the tablet's own `pgpt-first34.bin` and
  `sgpt-last33.bin` (its first 34 and last 33 sectors). They are not published: they carry
  the disk's GUIDs. The `disk` step of `run-x86.sh` and `run-arm64.sh` (and `initrd` of
  `run-x86.sh`) stops without them.
- The drivers also take the new table from `gpt-plan.py` in `multiboot/gpt-new-12g` of the
  work directory (`run-x86.sh initrd` reads `NEWGPT` instead when it is set).
- The x86 guest needs `vm/cappu-helper.x86` (the helper built the same way with the host's
  gcc), `vm/vm-init.x86` and `vm/fake-init.x86`, built for the host from `vm-init.c` and
  `fake-init.c`. `vm-init` runs `rehearse.sh` as PID 1. `fake-init` stands in for Android's
  init and for Linux's `/sbin/init`: it reports the dm devices it was handed and powers off.
- The drivers boot the guest into the rescue shell and run
  `multiboot-convert.py --socket` against its serial port. The arm64 driver adds
  `--no-discard`, because the emulated eMMC writes zeros for a discard.
- `run-x86.sh boot NAME [KEYS...]` boots the helper with its menu and sends KEYS (for
  example `down ret`) through QEMU's monitor.
- `run-x86.sh convert` runs `rehearse.sh` in its full mode, which calls a `/convert.sh`
  that no longer exists. The drivers use only its `fill` and `verify` modes.

Results. x86: all 300 files on the data file system identical after the conversion; the
`gpt` stage before the shrink stopped ("shrink first") and `gptwrite` refused the new table
until then; the LineageOS 24 entry started as the default, and the Linux and 19.1 entries
were chosen through `sendkey`. arm64: 120 files, none differing; `e2fsck` exit 0; raw
writes at the map's offsets found at the start of each volume; the Android boot with dm-0
to dm-4 in order and system and vendor read-only; the Linux boot from linux_root.

### 1. Backup of 19.1's userdata

    [MINBATT=30] [CHUNK=2048] [PIECE=32] [RESUME=1] backup-19.1.sh OUTDIR

It runs on the host against 19.1 with root adb, and checks for root, Android release 12 and
the battery level. It stops the framework, then reads `/dev/block/mmcblk0p31` in pieces of
PIECE MiB. The tablet computes the SHA-256 of each piece from the same read that feeds the
compressor; the host decompresses what arrived, compares, and fetches the piece again when
it differs (up to 8 tries). The pieces are stored as zstd frames, CHUNK MiB of input to a
file. `RESUME=1` carries on after an interruption, but only while the framework is still
stopped from that run. At the end it assembles the image, reads every file of `/los24` out
of it with debugfs, and compares each with the checksum the tablet took of the file before
the copy started.

On the tablet it took about 75 minutes: 1729 pieces of 32 MiB in 28 files, 6.54 GB, 271
repeated fetches, one resume. All six `/los24` files read back identical; their copies
from the backup later filled the volumes. The backup set also holds the tablet's GPT dumps,
the volume map and the logs.

### 2. The new partition table

The tablet's table was dumped from 19.1: the first 34 and the last 33 sectors of
`/dev/block/mmcblk0`, as `pgpt-first34.bin` and `sgpt-last33.bin`. Then, on the host:

    gpt-plan.py --in DIR --out DIR --keep-mib N [--reuse bk2] [--name lvm]
    gpt-plan.py --in DIR --show

It checks the input (headers, checksums, both copies equal, at most 31 entries in use, no
overlap) and prints the table. It shrinks userdata to `--keep-mib` (userdata has to be the
last partition and start on a MiB boundary), gives the space behind it, up to the last
whole MiB below the backup table, to the entry named by `--reuse`, and renames that entry.
It refuses to leave less than 1 GiB for the volumes. It writes two images of the same shape
as its input for `gptwrite`, parses them again, and prints the largest ext4 that fits:
3145728 blocks of 4 KiB for 12288 MiB.

### 3. The rescue image

From 19.1 as root: push the image, compare its SHA-256 on the tablet, check that
`/sys/class/block/mmcblk0p8/uevent` says `PARTNAME=recovery`, write it with
`dd if=IMG of=/dev/block/mmcblk0p8 bs=1048576`, sync, drop the page cache, and compare
`head -c SIZE /dev/block/mmcblk0p8 | sha256sum` with the image's. Then `reboot recovery`:
the menu, and after 5 s the rescue shell. [building.md](building.md) has this procedure
and the scripts that write the recovery slot.

### 4. The conversion stages

    multiboot-convert.py [--socket PATH] --gpt DIR --keep-mib N STAGE

One stage per call. It talks to the helper's serial shell through `tools/spike-shell.py`
(or the file named by `SPIKE_SHELL`). On the tablet's USB serial port it needs root (run it
under sudo); `--socket` takes a rehearsal guest's serial port instead. Further options:
`--wait` (60 s for the port), `--log FILE`, `--no-discard`, `--map-out FILE`. It first
checks that the shell answers (`echo cappu-hello-...`). Each command then travels as
`/tmp/cmd.sh` through `@recv`, which reports a CRC of what arrived and of what reads back,
and runs as `/bin/cappu-helper run /tmp/cmd.sh; echo "rc=$?"`. The first exit status or
output that is not as expected stops the stage. `check`, `shrink`, `gpt` and `lvm` start by
checking that nothing of the eMMC is mounted and no device-mapper device is active. The
devices are fixed in the script: disk `/dev/mmcblk0`, userdata `p31`, physical volume
`p27`, group `cappu`.

| stage | what it does | on the tablet, 2026-12-20 |
|---|---|---|
| status | shows the mounts, the size of userdata's ext4, the new table's checks (`gptwrite` without `write`), whether p27 has 10240 MiB, `lvm lvs`; writes nothing | ext4 of 58015592448 bytes, battery 30 %, kernel 7.4.0-rc7-00108-gc1526e8aa3fa |
| check | `e2fsck -f -n` of userdata; the new table must be refused while the file system is larger than `--keep-mib` | e2fsck exit 0; the table refused as expected |
| (by hand) | the LineageOS 24 image files in `/data/los24` deleted from the rescue shell (mount p31, rm, umount) | used space 14596192 KiB before, 4936100 KiB after; with them 19.1's data would not have fitted in 12 GiB |
| shrink | `e2fsck -f -p` (exit 0 or 1 accepted), `resize2fs` to `--keep-mib`, `e2fsck -f -n`, size check | e2fsck fixed timestamps (exit 1); 3145728 blocks of 4 KiB; clean recheck; 68 s |
| gpt | refuses before the shrink; `gptwrite` without, then with `write`; `minsize` tells whether the kernel has the new table (otherwise restart into the rescue shell before `lvm`) | "written and read back"; the kernel took the new table; p27 43039 MiB |
| lvm | p27 at least 10240 MiB and not yet a physical volume of `cappu`; `blkdiscard` (skipped with `--no-discard`, carries on if it fails), `pvcreate`, `vgcreate cappu`, `lvcreate` of the five volumes, `lvs`, `vgchange -an` | blkdiscard 13 s, the whole stage 14 s |
| map | `pvs`, `vgs` and `lvs --segments` give each volume's place in p27; writes `NAME OFFSET_MIB SIZE_MIB` lines to `--map-out`; refuses a volume in more than one piece or off MiB boundaries | `volumes.map` |

On the tablet:

    sudo python3 tools/multiboot/multiboot-convert.py --gpt DIR --keep-mib 12288 --log LOG STAGE
    sudo python3 tools/multiboot/multiboot-convert.py --gpt DIR --keep-mib 12288 --map-out volumes.map map

Then `/bin/cappu-helper restartto recovery` from the shell: 19.1 came up as before (Android
12, kernel 3.18.123).

The helper's commands for this work:

| command | what it does |
|---|---|
| `cappu-helper ext4size DEV` | prints `BLOCKS BLOCKSIZE BYTES` of the ext4 on DEV, from its superblock |
| `cappu-helper minsize DEV MiB` | exit 0 when DEV is at least that large |
| `cappu-helper run FILE` | runs the one command line in FILE with `sh -c`; toybox sh crashes on `sh FILE` |
| `cappu-helper gptwrite DISK PRIMARY BACKUP [write]` | checks a new partition table and, with `write`, writes it |
| `cappu-helper restartto WORD` | restarts with a word: `recovery` for LineageOS 19.1 (in whichever slot it is), `bootloader` for fastboot |
| `@recv SIZE recovery\|/tmp/FILE` | a line on the serial channel: takes SIZE raw bytes (at most 768 MiB) and writes them to the recovery partition or a file under `/tmp`, then replies with the CRC-32 of what arrived and of what reads back; since the slot swap the recovery partition holds 19.1, and the boot slot is not a target |
| `@watchdog SECONDS` | a line on the serial channel: sets the host-silence limit; 0 switches it off |

`gptwrite` takes PRIMARY as the image of sectors 0 to 33 (protective MBR, header, 128
entries) and BACKUP as that of the last 33 sectors. Nothing is written before every check
has passed, and nothing at all without `write`:

- both images are complete tables for a disk of exactly this size, with correct checksums
  and 128 entries of 128 bytes, and they hold the same table; the primary has a protective
  MBR;
- no entry reaches outside the usable area, and no two overlap;
- at most 31 entries are in use;
- the disk GUID is that of the table on the disk;
- an entry that keeps its start and shrinks must hold an ext4 that already fits
  (`STOP: the file system does not fit; shrink it first`); one with no ext4 to check is
  refused.

It prints every changed entry. With `write` it writes the backup table first, then
sectors 1 to 33 of the primary (the MBR stays), with an fsync after each. It reads both back
past the page cache, compares them, and asks the kernel to read the new table, which the
kernel refuses while a partition of the disk is in use (restart then).

### 5. Filling the volumes

From 19.1, with `multiboot-fill.sh` (see "Filling or updating a volume from LineageOS
19.1"), in the order misc, metadata, vendor, system, data, from the backup's copies of the
LineageOS 24 images. It took about 68 minutes. The data volume needed five runs because of
adb hangs and re-enumerations; this was before the f_fs fixes in 19.1's kernel. Every run
ended with `FILL-OK` and a SHA-256 equal to the original's.

### 6. The everyday image

`boot-lvm-rc7-base.img` went into the recovery slot from 19.1 the same way as the rescue
image, then `reboot recovery`, the menu, LineageOS 24. On the tablet: dm-0
`cappu-los24_system` read-only on /, dm-1 vendor read-only on /vendor, dm-2 on /data, dm-3
on /metadata, dm-4 misc. Wi-Fi, both cameras, six sensors and the GPU worked.

## Day to day

### Filling or updating a volume from LineageOS 19.1

    [PIECE=64] multiboot-fill.sh MAPFILE VOLUME IMAGE      IMAGE: a raw image

For example:

    TMPDIR=DIR bash tools/multiboot/multiboot-fill.sh tools/multiboot/volumes.map los24_vendor vendor.img

19.1's kernel needs no lvm for this. The volume is a known stretch of the `lvm` partition,
taken from the map, and the image is written there with dd. Nothing outside that stretch is
written. The map has to match the volumes; the script trusts it, and checks only that the
volume ends inside the partition and that the image fits the volume.

`tools/multiboot/volumes.map` is the map of this tablet as the `map` stage wrote it:

    los24_data 7169 16384
    los24_metadata 23553 64
    los24_misc 23617 4
    los24_system 1 6144
    los24_vendor 6145 1024

Each line is the volume's name, its offset in p27 in MiB, and its size in MiB. linux_root
is not in it. Running the `map` stage again from the rescue shell would list it; that has
not been done.

What the script does:

- It picks the adb device whose `adb devices -l` line has `device:cappu` (adb server on
  port 5037), and checks for root, Android release 12, and `PARTNAME=lvm` on
  `mmcblk0p27`.
- For each piece of PIECE MiB it asks the tablet for the SHA-256 of what is already in
  that place, and skips the piece when it matches; a second run is therefore cheap.
  Otherwise it compresses the piece with zstd, pushes it to `/data/local/tmp/fill.zst`,
  compares its checksum on the tablet before unpacking, writes it with dd and reads it
  back. Up to 12 tries; the zstd level (1 to 5) changes from one try to the next.
- Before each use of the link it checks that the tablet answers. If it does not, it takes
  the USB device 0e8d:201c away from the host and gives it back (`authorized` 0, then 1)
  through `sudo -n tee`, so the host user needs sudo without a password prompt for that.
- At the end it reads the whole volume back with the page cache dropped and prints
  `FILL-OK VOLUME SHA256`.
- `TMPDIR` is where the compressed pieces go on the host; its default is a directory of
  the machine the script was written on.

LineageOS 24 runs from los24_system and los24_vendor, so those two are rewritten from 19.1.
That was done on 2026-12-21 for both, after comparing the old and new images with
`vendor-manifest.py`.

### Managing volumes from LineageOS 24

With root adb under LineageOS 24 (over the USB network link, 10.77.0.2:5555), the static
`lvm` from `build-tools.sh` was put into `/data/local/tmp/lvm` by hand, with
`tools/multiboot/ondevice/lvm-android.conf` as `lvm.conf` in the directory that
`LVM_SYSTEM_DIR` names. That configuration looks under `/dev/block`, accepts only
`/dev/block/mmcblk0p27`, uses no udev, keeps no metadata backup or archive, and has its
lock directory in `/data/local/tmp/lvm/lock`. Nothing installs any of this.

    cd /data/local/tmp/lvm
    export LVM_SYSTEM_DIR=/data/local/tmp/lvm/etc
    ./lvm vgs

### Adding the Linux volume

This is how linux_root was made on 2026-12-20. On the host, `ubuntu/build-rootfs.sh` builds
the image: a 10240 MiB ext4 labelled `linux_root` ([ubuntu.md](ubuntu.md)). It was pushed
to the tablet compressed with zstd, and its SHA-256 compared on both ends. Then, on
LineageOS 24 as root, with lvm set up as above:

    ./lvm lvcreate -y -L 10240M -n linux_root cappu
    grep . /sys/block/dm-*/dm/name
    zstd -dc -q /data/local/tmp/root.img.zst | dd of=/dev/block/dm-5 bs=4194304
    sync; echo 3 > /proc/sys/vm/drop_caches; sha256sum /dev/block/dm-5
    ./lvm lvchange -an cappu/linux_root

The `grep` finds the new volume's device (`cappu-linux_root`; it was dm-5, after
LineageOS 24's five). Writing the 10 GiB took 141 s, and the read-back matched the image.
All three configurations have the `linux linux_root` line. An image built from
`android-boot-lvm-linux.conf` makes Linux the default.

The first Ubuntu boot from the volume followed the same evening: Ubuntu 26.04.1 with
systemd running, root on `/dev/mapper/cappu-linux_root`.

### Comparing images

    python3 tools/multiboot/vendor-manifest.py IMAGE

It opens an ext4 image read-only with debugfs and prints one line per entry: type, path,
mode, uid, gid, size and SHA-256 (or the target of a link), extended attributes, flags and
mtime. Two manifests compared line by line show what a new system or vendor image changes
before it goes into a volume. It needs debugfs on the host.

## Backups and going back

### What exists

- The raw backup of 19.1's userdata as it was before the conversion (see "Backup of 19.1's
  userdata"), with the tablet's original GPT dumps and the LineageOS 24 images of that
  time.
- Nothing for the volume group: no copy of its metadata and no copy of the volumes since
  the conversion.

### Back to the slot layout before 2026-12-24

Volume Down at power-on always reaches fastboot, whatever the slots hold. From there:

    fastboot flash boot LINEAGE19-BOOT-SLOT.img
    fastboot flash recovery OLD-MENU.img

puts 19.1's boot image back into the boot slot and the old menu image into the recovery
slot. The new layout goes back on with the commands in "Writing the two slots". A system
running kernel 00134 or later finds the menu in either slot by itself. An older kernel,
such as the one in `boot-lvm-rc7-perf5.img`, which starts its systems on that kernel,
knows only the names `fastboot`, `recovery` and `normal` (from the code): `recovery`,
which LineageOS 24's `init.cappu.rc` writes, still means the menu there, but the `menu`
that `cappu-tablet` 0.4 writes is refused, and the exit stays at fastboot.

### Back to the old partition layout

This has never been tried. The only instruction in the scripts is the comment in
`backup-19.1.sh`:

    restore: cat userdata-19.1.part-*.zst | zstd -dc > image   (then dd onto the partition)

The way back would be:

1. Copy out of the volumes whatever is to be kept. Going back gives up the whole group:
   LineageOS 24's data and Ubuntu.
2. In the rescue shell, upload the original table images to `/tmp`
   (`tools/spike-shell.py --upload FILE /tmp/...`), then run
   `/bin/cappu-helper gptwrite /dev/mmcblk0 /tmp/pgpt-first34.bin /tmp/sgpt-last33.bin`
   without `write`, read what it reports, and run it again with `write`. Restart if the
   kernel keeps the old table.
3. Write the decompressed image, as large as the old userdata partition, onto
   `/dev/mmcblk0p31`.

No tool for step 3 exists yet. `multiboot-fill.sh` writes only into p27. 19.1 cannot
overwrite its own data partition while it runs from it, and its adb damages data now and
then. The rescue shell has the serial line (and `@gadget-net`, see "Known limits and open
issues"), and `@recv` takes at most 768 MiB and only into `/tmp` or the recovery slot.

The boot images of the image-file mode no longer start LineageOS 24 on the converted
tablet: `/data/los24` was deleted during the conversion.

### LVM metadata

No copy of the group's metadata exists outside the partition. Both `lvm.conf` files set
`backup = 0` and `archive = 0`; the ramdisk's own comment gives its reason: nothing is kept
under `/etc` in a ramdisk. During the conversion every `lvcreate` printed `WARNING: This
metadata update is NOT backed up.`

Keep a copy on a host. LVM's `vgcfgbackup -f FILE` writes the metadata of a group to a
file, and `vgcfgrestore` puts it back. With `-f` it writes the file even with `backup = 0`
(read in the source of LVM 2.03.44, the version `build-tools.sh` builds; not run). Run it
for `cappu` from LineageOS 24 with the setup above, or from the rescue shell, fetch the
file, and do it again after every change to the volumes. This has not been done yet.

## Known limits and open issues

- The dead-man timer starts with init and restarts the tablet into LK fastboot 120 s
  later unless a host session has created `/tmp/host-attached`. A key in the menu, a
  kexec, the charging screen and the LineageOS 24, Linux and rescue paths stop it.
- Since the slot swap, not yet tried: Ubuntu on kernel 00134 writing `menu` at boot
  (`cappu-restart-to-menu.service`), and deep sleep of 19.1 on battery from the recovery
  slot (USB keeps it awake while plugged in).
- 19.1 in the recovery slot needs a kernel with patch 0004; one without it never blanks
  the screen or suspends there (see "The two slots").
- LineageOS 24's `init.cappu.rc` still writes the old name `recovery` to
  `cappu_spike.exit` (`android/device-xiaomi-cappu_ml/init.cappu.rc`); it means `menu`,
  and changing it waits for the next vendor image.
- `loader.conf`'s `default` can name only a boot entry on `cappu/boot`, so LineageOS 19.1
  cannot be the menu's default.
- 19.1's own charging mode is no longer reached: a start to charge loads the boot slot,
  and the menu's charging screen takes it over.
- `@recv` cannot write the boot slot, so a new menu image goes on from fastboot or from
  Ubuntu (see "Writing the two slots").
- The Linux entry is shown whenever the configuration has `lvm` and `linux` lines, whether
  or not the volume exists. Chosen without it, the activation fails and the helper falls
  back to the rescue shell (from the code; not tried).
- The 19.1 entry is not recorded on the tablet, only in QEMU, and Power off has not been
  chosen on the tablet; what a
  power-off does on this board is in [bring-up-log.md](bring-up-log.md), "From one system
  to the other, and three things found on the way (2026-11-26)".
- The built-in Linux entry (the fallback when `cappu/boot` cannot be read) is not a full
  switch_root. The initramfs's contents are not freed, and the helper's child processes
  keep running under Ubuntu; `cappu-tablet.service` sees their charge guard and stays off.
  The kexec entries do not have this.
- Rescue mode does not set up the USB network; it starts with the serial shell only. The
  line `@gadget-net` on the serial channel closes the port and switches to the serial and
  network gadget, and goes back to the serial gadget when the host does not take the link
  up within 30 s ([bring-up-log.md](bring-up-log.md), "The control channel must survive
  its own changes"). It dates from the spike; its use from the multi-boot rescue shell is
  not recorded. The subcommand `cappu-helper gadget-net` does the same but, by its own
  comment, only works while nothing holds `ttyGS0` open, and the rescue shell does.
- 19.1's USB adb still damages data now and then: about one bad push in 12 GiB after the
  three f_fs fixes, against one damaged stretch per 50 to 150 MB before them
  ([bring-up-log.md](bring-up-log.md), "adb under LineageOS 19.1 (2026-12-21)").
  `backup-19.1.sh` and `multiboot-fill.sh` work in checksummed pieces with retries for
  this reason.
- The kexec'd kernels get the loader's device tree: a change to the device tree needs a
  new loader image in the boot slot, not only a new kernel package.
- The loader's kernel is the full kernel (GPU, codecs and all), because the built-in
  entries still need it; a smaller one would start the menu sooner.
- `volumes.map` lacks linux_root. The map and fill approach assumes volumes in one piece on
  whole MiB; growing a volume can give it a second piece, which the `map` stage refuses.
  Resizing volumes has not been tried.
- The lvm setup under LineageOS 24 is put in place by hand (see "Managing volumes from
  LineageOS 24").
- No LVM metadata backup exists (see "LVM metadata"), and the way back to the old
  partition layout has never been tried.
- Whether the preloader takes more than 31 GPT entries is not known; only LK's limit was
  read from its code.
- The image-file mode's boot images (`android-boot-local.conf`) no longer work, because
  `/data/los24` is gone.
- `run-x86.sh convert` calls a `/convert.sh` that no longer exists. `run-x86.sh` and
  `run-arm64.sh` need `GPT_DUMPS` pointing at the tablet's own saved GPT, which is not
  published.
