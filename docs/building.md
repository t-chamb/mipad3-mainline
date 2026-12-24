# Building the kernel and the boot images

How the kernel for the tablet is built, what goes into a boot image, how an image gets into
the boot or the recovery slot, what the stock LK allows, and what to do when a kernel does
not come up.
The storage layout, the boot menu and moving between systems are in
[multiboot.md](multiboot.md); building LineageOS 24, whose ramdisk the Android image needs,
is in [lineageos-24.md](lineageos-24.md); the Ubuntu root file system is in
[ubuntu.md](ubuntu.md). Every script in `tools/` is listed in
[tools/README.md](../tools/README.md).

The scripts carry the paths of the machine they were written on (`/mnt/aosp/...`): the
kernel tree, the build directory, the work directory `/mnt/aosp/tmp/work` (which
`tools/sync-from-work.sh` copies most of them from), and the Android trees. Several call
each other through the work directory, not through `tools/`. Set the variables they
offer (`S`, `O`, `DTS`, `OUT`, `CONF`, `IMG`, `TOOLS`) or change the paths before running
them. The scripts that talk to the tablet take its serial number from `ANDROID_SERIAL`;
some read it from `tools/local.env`, which is not published. Built images land in `spike/`,
which is not published either.

## The kernel

### Branches

The kernel changes are in `github.com/t-chamb/linux`:

| Branch | Head | What it is |
|---|---|---|
| `cappu-rc7-next` | `cbb0ece566e0` | `cappu-rc7` plus deep sleep through the SPM (the default), Ryan Brue's fixes to the GPU driver, the USB gadget and pinctrl, and compressed firmware; since 2026-12-22 also the minimum framebuffer size, overlay blending and plane alpha of the MT8173, cgroup v1 moves under CAP_SYS_NICE, writeback throttling and the blkio priority class; since 2026-12-23 the video decoder's visible rectangle as its default compose rectangle and a fix for a use-after-free of the GPU driver's CCCB fence. The tablet runs it, as 7.4.0-rc7-00132-gcbb0ece566e0. Check this one out to build what the tablet runs |
| `cappu-rc7` | `c1526e8aa3fa` | `cappu-mainline` rebased onto v7.4-rc7 |
| `cappu-mainline` | `7d0810717371` | v7.4-rc3 plus the board's commits. It has no deep-sleep driver, and its board file lacks the deep-sleep nodes at the end (the `mcucfg` syscon and `spm-suspend`) |
| `cappu-ashmem` | `7b9f3e6b953a` | `cappu-mainline` plus Android's ashmem driver. It has only run in a virtual machine |

### The board file and the config fragments

The board file `mt8176-xiaomi-cappu.dts` and the fragments `cappu-*.config` at the top of
this repository are the copies the scripts use. The kernel branches carry them as well, as
`arch/arm64/boot/dts/mediatek/mt8176-xiaomi-cappu.dts` and `arch/arm64/configs/cappu_*.config`;
on `cappu-rc7-next` they differ from the copies here in comments only.

`tools/build-cappu.sh` merges the fragments on top of the arm64 defconfig in this order. A
later fragment overrides an earlier one.

| Order | Fragment | What it holds |
|---|---|---|
| 1 | `cappu-spike.config` | the board and the bring-up aids, and the built-in kernel command line |
| 2 | `cappu-trim.config` | takes out what a Mi Pad 3 cannot use (other SoC families, PCI, SCSI, ...), to stay under LK's 28 MB |
| 3 | `cappu-android.config` | what Android needs: Rust binder, dma-heaps, f2fs, zram, AOSP's base fragment (android-6.12) less what mainline lacks, userfaultfd, tracepoints for BPF; ashmem, which only `cappu-ashmem` has |
| 4 | `cappu-sleep.config` | the debug options used for the work on suspend, and the SPM deep-sleep driver (`CONFIG_MTK_SPM_SUSPEND`, `cappu-rc7-next` only) |
| 5 | `cappu-camera.config` | the cameras |
| 6 | `cappu-sensors.config` | the IIO sensors |
| 7 | `cappu-vcodec.config` | the video codecs |

Two more fragments are added at the end for the kernels of the boot menu's kexec
entries ([multiboot.md](multiboot.md), "Boot entries and kexec"):

| Fragment | For | What it holds |
|---|---|---|
| `cappu-kexec.config` | the kernel of the menu image (in the boot slot since 2026-12-24) | `CONFIG_KEXEC_FILE` |
| `cappu-target.config` | the kernels the menu starts (Ubuntu's package, LineageOS 24's entry) | the command line from the boot entry instead of the built-in one, `-cappu` as the local version, no debug information |

The menu image: `S=KERNEL O=BUILD FRAGS="...the seven... cappu-kexec.config"
tools/build-cappu.sh`, then `S=KERNEL O=BUILD CONF=tools/android-boot-lvm-loader.conf
IMG=NAME tools/mkandroid-bootimg.sh`. The image in the boot slot, `spike/boot-loader2.img`,
was made this way (`IMG=boot-loader2.img`). Ubuntu's kernel packages: configure the same
way with `cappu-target.config` last, then `make ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu-
KDEB_PKGVERSION=... bindeb-pkg`; it writes `linux-image-*`, `linux-headers-*` and
`linux-libc-dev` packages in the parent of the build directory. Put `TMPDIR` on a disk with room: the
packaging copies the modules. `ubuntu/build-cappu-tablet.sh` builds the `cappu-tablet`
package that installs and boots them.

The fragments build their drivers in, not as modules (the five `=m` lines of
`cappu-spike.config` are overridden by `cappu-sensors.config`). The modules the build also
makes come from the arm64 defconfig; no script installs them.

### What the build host needs

- A GCC cross compiler for arm64 (`aarch64-linux-gnu-`). The kernel is built with GCC.
- Rust, for binder. In 7.4 binder is the Rust driver only (`CONFIG_ANDROID_BINDER_IPC_RUST`,
  which depends on `CONFIG_RUST`). It needs rustc 1.85 or later (1.100 here), `rust-src`,
  libclang, and bindgen 0.71.1 or later (`cargo install bindgen-cli` gave 0.73.2).
  `make ARCH=arm64 rustavailable` in the kernel tree says what is missing.
- For the pack scripts: `cpp` and `dtc` for the device tree, a host C compiler for the
  kernel's `gen_init_cpio`, python3, gzip, and `qemu-aarch64` from qemu-user (it lists the
  applets of the arm64 toybox). An Android image also needs `lz4` and `cpio` to unpack
  Android's ramdisk, and a multi-boot image `qemu-aarch64-static`.
- `mkbootimg.py` and `unpack_bootimg.py` from an Android tree (`system/tools/mkbootimg`).

### Building it

    S=TREE O=BUILDDIR tools/build-cappu.sh

`S` is the kernel source tree (default `/mnt/aosp/mainline/src/linux`) and `O` the build
directory (default `/mnt/aosp/mainline/build-cappu`). `FRAGS` replaces the list of
fragments. The script runs `make defconfig`, merges the fragments with
`scripts/kconfig/merge_config.sh`, runs `olddefconfig`, and builds `Image.gz` and the
modules. It packs nothing and never flashes. The device tree blob is made later, by the pack
script, from the board file of this repository.

An option a fragment asks for that did not survive dependency resolution is reported as
`NOT APPLIED: ...`; only the last request for an option counts. Two options are expected
there: `CONFIG_ASHMEM` on every branch but `cappu-ashmem`, and `CONFIG_MTK_SPM_SUSPEND`
on every branch but `cappu-rc7-next`. A build of `cappu-rc7-next` therefore reports
`CONFIG_ASHMEM` alone. The script ends with a listing of `Image` and `Image.gz` and the
line `BUILD-DONE`.

### LK's 28 MB

LK unpacks the kernel with an output limit of 0x1c00000 bytes (28 MB). A bigger Image ends in
"decompress kernel image fail" and a hang. The defconfig kernel with the bring-up options came
to 27.77 MB. `cappu-trim.config` switches off other MediaTek SoCs' pin controllers and
clocks, PCI, SCSI/ATA/MTD, Ethernet, the USB controllers of other SoCs, KVM, SVE/SME, kexec,
KALLSYMS_ALL and more; with the Android options added the Image was 22.48 MB (2026-11-22).
The drivers and fragments added since have used up most of that room: the `cappu-rc7-next`
build of 2026-12-21 has an Image of 28,695,040 bytes, 665,088 bytes under the limit. The pack
scripts check every build against the limit before they pack an image (see "LK's limits"
below).

### Named kernel builds

The kernel builds were numbered as they were made. The log and the Android device tree
name these by number:

| Build | Commit | In the kernel repository |
|---|---|---|
| #107 | `ee58a1b573a9` | in `cappu-mainline` |
| #108 | `cf6b4c7e8bac` | in `cappu-mainline` |
| #111 | `72146b556ba4` | in `cappu-mainline` |
| #117 | `e623b44c7025` | in `cappu-mainline`, six commits below its head; the last build of that branch the notes record on the tablet |

The six commits after #117 bring the board file and the config fragments of this repository
into the branch, name the sources of the camera sensor drivers, credit Ryan Brue for the
H.264 access unit handling, tidy comments, and let a kernel for another platform link. They
change nothing the tablet runs. Whether the head of `cappu-mainline` itself was ever booted
is not recorded.

Since 2026-12-20 the rc7 branches run on the tablet: first `cappu-rc7` (`cappu-mainline`
rebased onto v7.4-rc7) as 7.4.0-rc7-00108-gc1526e8aa3fa, then, from 2026-12-21,
`cappu-rc7-next`, first as 7.4.0-rc7-00125-gb7de9ee683d6, from 2026-12-22 as
7.4.0-rc7-00130-g86cba18691a4 since 2026-12-23 as 7.4.0-rc7-00131-g9918dd7deffd and then as
7.4.0-rc7-00132-gcbb0ece566e0. On 2026-12-24 the menu image and Ubuntu's kernel package
became 7.4.0-rc7-00133-g41dc832ed4ea: one commit on top, the TPS65132 fix the kexec needed
(branch `cappu-rc7-perf2` of t-chamb/linux). Later that day, with the slot swap, they moved
to 7.4.0-rc7-00134-gf3f84e86b395, which adds "soc: mediatek: cappu-spike: exits name the
menu and LineageOS 19.1" (see "Where an exit lands"): the menu image in the boot slot,
Ubuntu's package as 7.4.0-rc7-cappu-00134-gf3f84e86b395, and LineageOS 24's boot entry with
the same kernel.

## What goes into a boot image

| Piece | Made from | Where the scripts expect it |
|---|---|---|
| kernel | `tools/build-cappu.sh` | `$O/arch/arm64/boot/Image.gz` |
| device tree blob | the board file, preprocessed with the kernel tree's includes and compiled by `tools/mkspike-bootimg.sh` | `spike/mt8176-xiaomi-cappu.dtb`, appended to the kernel as `spike/Image.gz-dtb` |
| `cappu-helper` | `tools/cappu-helper.c` | `/mnt/aosp/tmp/work/cappu-init/cappu-helper` |
| toybox | AOSP's `external/toybox`, static for arm64, with `tools/toybox.config` as its `.config` | `/mnt/aosp/tmp/work/toybox-build/toybox` |
| `mkbootimg.py`, `unpack_bootimg.py` | `system/tools/mkbootimg` of an Android tree | `/mnt/aosp/lineage-19.1/system/tools/mkbootimg/` |
| GPU firmware `rogue_4.40.2.51_v1.fw` | `gitlab.freedesktop.org/imagination/linux-firmware`, branch `powervr` | `/mnt/aosp/mainline/firmware/` |
| Wi-Fi firmware, its NVRAM file, Bluetooth patch RAM | the stock system's firmware (here from the proprietary files of the LineageOS 19.1 tree); this repository does not carry them | `/mnt/aosp/lineage-19.1/vendor/xiaomi/cappu/proprietary/etc/firmware/` |
| Android's first-stage ramdisk (Android and multi-boot images) | a LineageOS 24 build ([lineageos-24.md](lineageos-24.md)) | `/mnt/aosp/lineage-24.0/out/target/product/cappu_ml/ramdisk.img` |
| static `lvm` and e2fsprogs (multi-boot images) | `tools/multiboot/build-tools.sh` | `/mnt/aosp/tmp/work/multiboot/out/arm64/` (`TOOLS`) |
| `lvm.conf` of the ramdisk (multi-boot images) | `tools/multiboot/ondevice/lvm.conf` | `/mnt/aosp/tmp/work/multiboot/ondevice/lvm.conf` |
| Vulkan userspace (spike only, if fetched) | the scripts in `userspace/`, from Alpine packages | `/mnt/aosp/mainline/userspace/` |

`cappu-helper` is `/init` in every image here. In the spike it serves a shell on the USB
serial gadget. In an Android image it reads `/android-boot.conf` and starts Android's init
(`/init.real`), or first shows the boot menu when the configuration has a `menu` line
([multiboot.md](multiboot.md)). Build it with:

    aarch64-linux-gnu-gcc -static -O2 -Wall -D_GNU_SOURCE -o cappu-helper cappu-helper.c

The firmware goes into the ramdisk because its drivers probe before `/vendor` is there. The
names in the image:

| In the image | From |
|---|---|
| `/lib/firmware/powervr/rogue_4.40.2.51_v1.fw` | linux-firmware, branch `powervr` |
| `/lib/firmware/brcm/brcmfmac4356-sdio.bin` | stock `fw_bcmdhd.bin` |
| `/lib/firmware/brcm/brcmfmac4356-sdio.txt`, `brcmfmac4356-sdio.xiaomi,cappu.txt` | stock `bcm94356wlsagbl_gpio_hwoob.txt` |
| `/lib/firmware/brcm/BCM4356A2.xiaomi,cappu.hcd`, `BCM.xiaomi,cappu.hcd` | stock `bt/BCM4354A2_001.003.015.0084.0268_ORC.hcd` |

btbcm asks for the first `.hcd` name (ROM 001.003.015 is "BCM4356A2" in its table); the
second is what it falls back to should the ROM report another version. The VPU firmware is
not in the boot image: Android finds it in `/vendor/firmware`, and Ubuntu in its
linux-firmware-mediatek package, zstd-compressed, which is why `cappu-spike.config` turns on
`CONFIG_FW_LOADER_COMPRESS`.

The static storage tools for a multi-boot image:

    build-tools.sh [ARCH]   ARCH: arm64 (default) or x86_64 (for a native test)

It fetches LVM2.2.03.44, e2fsprogs-1.47.4 and libaio-0.3.113 once into `src/` (libaio from
Debian's copy of the original tarball, because the project's own release directory is gone),
prints their SHA-256 (it does not compare them with fixed values), and builds static
`lvm`, `dmsetup`, `e2fsck`, `resize2fs`, `mke2fs`, `tune2fs`, `dumpe2fs` and `debugfs`
into `out/ARCH/`. The same builds are meant for LineageOS 19.1 as well (as root, over
adb). Its working directory is fixed in the script
(`/mnt/aosp/tmp/work/multiboot`). The ramdisk takes `lvm`, `e2fsck`, `resize2fs`, `mke2fs`,
`tune2fs` and `dumpe2fs`, and `ondevice/lvm.conf`: no udev, only the eMMC's partitions, no
metadata backups or archives (the ramdisk keeps nothing), locking in `/run/lock/lvm`.

## The images

All images here are Android boot images of header version 0 with the fields of the stock
`boot.img` (see "LK's limits"). The command line in the image is `bootopt=64S3,32N2,64N2`
only; the kernel uses its built-in one.

### The spike

    tools/mkspike-bootimg.sh

`S`, `O`, `DTS`, `OUT` and `CMDLINE` can be set from the environment (for bisecting, or a
variant of the device tree). The result is `spike/boot-spike.img`: the kernel with the DTB
appended, and an initramfs with a static toybox (every applet), `cappu-helper` as `/init`,
the firmware, and the Vulkan userspace when it has been fetched. The script checks kernel and
DTB against LK's rules and prints an `ok` or `FAIL` line for each before it packs the image.
Its last line says what to do next: write the image to the recovery partition, then
`fastboot oem reboot-recovery`. Since 2026-12-24 that partition holds LineageOS 19.1's boot
image, which the spike then replaces (see "Putting an image into a slot").

The spike's helper serves a shell on the USB serial gadget; the host sees a `/dev/ttyACM*`
with USB vendor 0525, which `tools/spike-shell.py` drives (as root):

    spike-shell.py [--wait SEC] [--save DIR] [--timeout SEC] [--upload FILE TARGET] [CMD...]

If no host session attaches within 120 s, the helper restarts the tablet, and the kernel's
exit flag sends that restart to fastboot (see "When a kernel fails"). A session that then
sends no command for 600 s ends the same way (`@watchdog SECONDS` changes the limit, 0
turns it off).

`tools/spike-loop.sh` runs a spike without anyone at the tablet: it writes the spike to the
recovery slot from whatever is running (a spike over its serial shell, LineageOS 19.1 over
adb; from fastboot it tries to start 19.1 first), goes to fastboot, boots the slot once with
`fastboot oem reboot-recovery`, runs a session over the serial shell and saves it in
`spike/runs/<time>/`. `SPIKE=<boot image>` names another image, `NOFLASH=1`
boots what the slot already holds. It replaces whatever the recovery slot holds, since
2026-12-24 LineageOS 19.1's boot image; put that back afterwards. It was written for the
layout before that day: from fastboot it runs `fastboot reboot` and waits for 19.1, but
`fastboot reboot` now starts the boot slot, the menu. The story is in
[bring-up-log.md](bring-up-log.md), "Test loop" and "Test loop without fastboot downloads".

### The Android and multi-boot image

    [CONF=FILE] [IMG=NAME] [TOOLS=DIR] mkandroid-bootimg.sh [RAMDISK]

For the image the tablet uses (the boot menu, in the boot slot since 2026-12-24), from the
top of this repository:

    S=TREE O=BUILDDIR CONF=tools/android-boot-lvm-loader.conf IMG=boot-loader2.img tools/mkandroid-bootimg.sh

- `RAMDISK`: Android's first-stage ramdisk, by default the `ramdisk.img` of the `cappu_ml`
  build (lz4, gzip or a plain cpio archive).
- `IMG`: the name of the result under `spike/` (default `boot-android.img`).
- `CONF`: what the helper is to do. Always set it: without it the script takes
  `android-boot.conf` of the work directory, the mode served from a host.
- `TOOLS`: the directory of the static tools (default `/mnt/aosp/tmp/work/multiboot/out/arm64`).

The script runs the work directory's copy of `mkspike-bootimg.sh` for the kernel, the DTB
and the checks against LK's rules (log in `spike/mkspike.log`; it also rewrites
`spike/boot-spike.img` on the way). It unpacks Android's ramdisk, renames its `init` to
`/init.real`, and adds `cappu-helper` as `/init`, `CONF` as `/android-boot.conf`, toybox
with a few applets, and the firmware. When
`CONF` has an `lvm` line it also adds the six storage tools, every toybox applet for the
rescue shell, and `/etc/lvm/lvm.conf`; it stops with "run multiboot/build-tools.sh first" if
a tool is missing. The ramdisk is needed for an image whose default is Linux as well: the
menu shows its LineageOS 24 entry only when `/init.real` is there.

`S`, `O` and `DTS` reach `mkspike-bootimg.sh` from the environment. The menu image with
the loader, `boot-loader2.img`, was packed in one step like this. The images before it
(2026-12-20 to 2026-12-24) were made in two steps: a ramdisk packed once by
`mkandroid-bootimg.sh` for each configuration (in `boot-lvm-rc7-base.img`, and in
`boot-lvm-rc7-base-linux.img` for the Linux default), then each later kernel put under it
with `swap-kernel-bootimg.sh` (next section).

The configurations:

| `CONF` | Boot menu default | What it is |
|---|---|---|
| `tools/android-boot-lvm-loader.conf` | `menu 5 android`: LineageOS 24 after 5 s, or `default` in `loader/loader.conf` | the image the tablet uses since 2026-12-24: as `android-boot-lvm.conf` plus `loader boot`, so the menu lists the boot entries on the volume `cappu/boot` and starts them with kexec; the kernel needs `cappu-kexec.config` |
| `tools/android-boot-lvm.conf` | `menu 5 android`: LineageOS 24 after 5 s | the image the tablet used from 2026-12-20 to 2026-12-24: LineageOS 24 from the volumes of group `cappu` on the partition named `lvm`, Linux from the volume `linux_root` |
| `tools/android-boot-lvm-linux.conf` | `menu 5 linux`: Ubuntu | otherwise the same |
| `tools/android-boot-rescue.conf` | `menu 5 rescue`: the rescue shell on the USB serial port | otherwise the same; for the storage conversion and for repairs |
| `tools/android-boot-local.conf` | no menu | from 2026-11-23 until the conversion on 2026-12-20: LineageOS 24 from image files in LineageOS 19.1's `/data/los24` |
| `tools/android-boot.conf` | no menu | the first mode (2026-11-22 and 2026-11-23): LineageOS 24 from block devices that a host serves over USB (network block devices, dm-crypt on each), with `tools/android-host.sh` |

`tools/multiboot/ondevice/android-boot-lvm.conf` is the same file as
`tools/android-boot-lvm.conf`. The helper still has the two older modes, but the conversion
deleted `/data/los24` on this tablet, so an image of the local mode finds nothing to start
there. What each line of a configuration means is in [multiboot.md](multiboot.md).

### A new kernel in an existing image

    [S=TREE] [O=BUILDDIR] [DTS=FILE] swap-kernel-bootimg.sh DONOR.img NEW.img

The kernel and the DTB come from a build directory, packed and checked by
`mkspike-bootimg.sh`; the ramdisk, the command line and the header fields are those of the
donor. The donor must be a header version 0 image without an extra command line.
`NEW.img` is written only once every check has passed, and is read back first: the same
ramdisk and header as the donor, the new kernel. The script prints the SHA-256 of the result
and never flashes. The last multi-boot image before the loader, `boot-lvm-rc7-perf5.img`
(in the recovery slot until 2026-12-24), was made like this:

    S=TREE O=BUILDDIR tools/swap-kernel-bootimg.sh spike/boot-lvm-rc7-base.img spike/boot-lvm-rc7-perf5.img

### LineageOS 19.1's image for the recovery slot

The one image here with the 3.18 kernel and a command line of its own. Its kernel is
built by `lineageos-19.1/build19.sh` from the branch with the four patches in
`lineageos-19.1/kernel/` ([lineageos-19.1/README.md](../lineageos-19.1/README.md)); then:

    lineageos-19.1/mkboot19.sh Image.gz-dtb DONOR.img NEW.img
    tools/los-boot-ramoops.py NEW.img RECOVERY.img

`mkboot19.sh` takes the ramdisk, the command line and the header fields from the donor (the
19.1 image that was in the boot slot) and checks its recipe on the donor first; the
appended DTB comes with the new `Image.gz-dtb`, and `los-boot-ramoops.py` gives it back the
ramoops node and the ramoops command line ("Reading the console of a failed boot" below).
So only the kernel differs from what was in the boot slot. The donor's os version word is
0, which unpacks as 0.0.0 and patch level 2000-00, and mkbootimg cannot parse that patch
level; `mkboot19.sh` then leaves out `--os_version` and `--os_patch_level`, which writes the
same 0.

Patch 0004, "cappu: the recovery partition holds Android: boot it as a normal boot", is
what lets 19.1 run from the recovery slot: started from there, LK passes the RECOVERY boot
mode in `atag,boot`, and the 3.18 kernel's `mt_boot_common.c` now takes it as NORMAL_BOOT.
Without it `mtkfb_blank()` returns without blanking (the screen never goes off and the
tablet never suspends), mtkfb treats the panel as in factory mode, and the fuel gauge takes
its start value from the RTC. With it, `/sys/class/BOOT/BOOT/boot/boot_mode` reads 0 and
screen-off runs early_suspend and `lcm_suspend` (checked on 2026-12-24).

## Putting an image into a slot

LK has no `fastboot boot`: every image goes into one of the two boot partitions and LK
starts it from there. Both hold 64 MiB:

| Slot | Partition | Holds since 2026-12-24 | Until 2026-12-24 | LK starts it |
|---|---|---|---|---|
| boot | `mmcblk0p7`, `boot` | the boot menu image, `spike/boot-loader2.img` | LineageOS 19.1's boot image | at a power-on without keys, a restart without a flag, `fastboot reboot`, and the charging start (KPOC) |
| recovery | `mmcblk0p8`, `recovery` | LineageOS 19.1's boot image, with kernel patch 0004 ("LineageOS 19.1's image for the recovery slot" above) | the boot menu image (from 2026-12-20) | with the RTC recovery flag (`reboot recovery`), a `boot-recovery` command in misc, Volume Up held at power-on, or `fastboot oem reboot-recovery` |

LK is signed and secure boot is fused on, so which slot it picks cannot be changed. With
the menu in the recovery slot a power-on went to 19.1 unless Volume Up was held, and
restarts reached the menu only because the systems set the recovery flag; that is why the
slots were swapped. A permanent `boot-recovery` command in misc was not used: LK checks it
before the keys, so Volume Down would no longer reach fastboot. Volume Down held at
power-on still starts fastboot. Where each system's restart lands is in "Where an exit
lands" below and in [multiboot.md](multiboot.md), "Moving between systems". LK's charging
start loads the boot slot, so the menu image handles it ([tools/README.md](../tools/README.md),
`cappu-helper.c`); 19.1's own charging mode, which a power-off with the cable in started
before the swap, is no longer reached.

Before the first write, keep a copy of what the slot holds: the whole 64 MiB partition, read
out on the tablet as root, with its SHA-256 taken there and compared once the copy is on the
host. Keep both images of the present layout as well (the menu image and 19.1's), so that
either slot can be put back.

### From Ubuntu, as root

How the slots were swapped on 2026-12-24. For each slot, check the partition name first,
then write with `conv=fsync` and compare the partition with the image:

    grep PARTNAME /sys/class/block/mmcblk0p7/uevent     # must say PARTNAME=boot
    dd if=boot-loader2.img of=/dev/mmcblk0p7 bs=1M conv=fsync
    cmp -n $(stat -c %s boot-loader2.img) boot-loader2.img /dev/mmcblk0p7

and the same with `mmcblk0p8`, `PARTNAME=recovery` and 19.1's image. `cmp` prints nothing
when the partition matches the image. `ubuntu/ubuntu-write-recovery.sh` does the same over
ssh, for the recovery slot only.

### From LineageOS 19.1, as root

The way used from the conversion until the swap. adb under LineageOS 19.1 still damaged one
push in about 12 GiB moved in the last test ([bring-up-log.md](bring-up-log.md), "adb under
LineageOS 19.1 (2026-12-21)"), so the pushed file is checked on the tablet before it is
written. The steps below write the boot slot, the menu's; a write to the recovery slot
(`mmcblk0p8`, `PARTNAME=recovery`) would overwrite the system that is running.

1. Wait until 19.1 has been up for 90 s: a push in the first seconds after boot wedged the
   tablet's USB once. Then `adb root`; adbd restarts and is gone for a few seconds.
2. On the host, take the image's size in bytes and its SHA-256, and push it:

        adb push IMAGE /data/local/tmp/boot.img
        adb shell sha256sum /data/local/tmp/boot.img

   The sum must be the host's.
3. Check that partition 7 is the boot partition. Its `uevent` must say `PARTNAME=boot`:

        adb shell grep PARTNAME /sys/class/block/mmcblk0p7/uevent

4. Write it, sync, drop the page cache, and read back exactly the image's length (`SIZE`
   in bytes), in `adb shell`:

        dd if=/data/local/tmp/boot.img of=/dev/block/mmcblk0p7 bs=1048576
        sync; echo 3 > /proc/sys/vm/drop_caches
        head -c SIZE /dev/block/mmcblk0p7 | sha256sum

   The sum must be the host's again. Then delete `/data/local/tmp/boot.img`.
5. A plain `reboot` starts the boot slot. `reboot recovery` (or Restart, Recovery in the
   power menu, with advanced restart on: `settings put --lineage secure advanced_reboot 1`)
   starts the recovery slot, which is 19.1 again.

### From LK's fastboot

The present layout:

    fastboot flash boot spike/boot-loader2.img
    fastboot flash recovery LINEAGE19-RECOVERY.img

and back to the layout before 2026-12-24:

    fastboot flash boot LINEAGE19-BOOT.img
    fastboot flash recovery OLD-MENU.img

Then `fastboot reboot` starts the boot slot and `fastboot oem reboot-recovery` asks LK for
one start of the recovery slot. LK's fastboot download hung for good in the middle of a
transfer about once in 27 (2026-11-22). Nothing on the host can restart it then, only a
15 s hold of the Power key. So the scripts write the slot from a running system and use
fastboot for commands only. Volume Down held at power-on reaches fastboot whatever the
slots hold.

### From a running spike

The helper's serial shell takes an image, writes the recovery partition itself (no other
partition), and reports a CRC-32 of what it received and of what reads back; both must
match the file (exit status 3 if not):

    spike-shell.py --upload IMAGE recovery

### The scripts that do this

These were written while the recovery slot held the test images and the boot slot 19.1.
They still write the recovery partition, which now holds 19.1's image, and from fastboot
they still use `fastboot reboot` to reach 19.1, which now starts the menu.

- `tools/boot-recovery-image.sh IMAGE` writes the image from whatever is running (the spike
  over its serial shell, LineageOS 19.1 over adb; from fastboot it runs `fastboot reboot`
  first) and boots it once through `fastboot oem reboot-recovery`. Over adb it waits for
  90 s of uptime, writes the recovery partition by its `by-name` link with `dd`, and
  compares the read-back's SHA-256, writing a second time if it differs. It does not check
  the pushed file before writing it and does not drop the page cache before the read-back,
  so the steps by hand above check more.
- `tools/spike-loop.sh` (above) does the same for the spike and then runs a session.

Both need `ANDROID_SERIAL`, and root on the host for the serial shell (`sudo -n`).

## LK's limits

The stock LK as reverse engineered is described in [board.md](board.md), "What the stock LK
does with the kernel". What it means for an image:

| Limit | What follows | Checked by |
|---|---|---|
| LK keeps only the first 99 characters of the boot image's command line | the real command line is built in (`CONFIG_CMDLINE` with `CONFIG_CMDLINE_FORCE` in `cappu-spike.config`); the image carries `bootopt=64S3,32N2,64N2`, which LK reads to start the kernel in 64-bit mode | |
| no `fastboot boot` | images go through the boot or the recovery slot | |
| it gunzips the kernel to 0x40080000 with an output limit of 0x1c00000 bytes (28 MB) | `cappu-trim.config`; a bigger Image hangs | `mkspike-bootimg.sh` |
| LK itself runs from 0x41e00000 | the kernel's footprint must end below that | `mkspike-bootimg.sh` |
| it takes the DTB at the last FDT magic in the kernel it copied, with no board-revision selection | the DTB is appended to `Image.gz`, and the magic appears once inside it | `mkspike-bootimg.sh` |
| it copies the kernel to 0x45000000; the ramdisk goes to 0x49000000 | kernel and DTB must fit between the two | `mkspike-bootimg.sh` |
| it aborts the boot if `/chosen`, `/memory` or `/reserved-memory` is missing, or if `/reserved-memory` already has `secos-reserved-memory` or `fb-reserved-memory` (it adds those) | the board file has the three nodes and not the two | `mkspike-bootimg.sh` |
| header fields as in the stock `boot.img` | header version 0, page size 2048, board "1479347649", base 0x40000000, kernel at +0x80000, ramdisk at +0x9000000, tags at +0xe000000 | the pack scripts set them |
| it hands over with its own watchdog running (two stages of 15 s) | `cappu-spike.c` arms it the stock way at early_initcall, one stage with the external reset bit set; without that bit the reset wedges the board | |
| its partition parser asserts on a GPT with more than 31 used entries | the multi-boot layout reused an entry ([multiboot.md](multiboot.md)) | the helper's `gptwrite` refuses more |
| its fastboot download can hang mid-transfer | write the slot from a running system | |

The first section of the log, "Stage 1 boot spike", was written before the first boot and
still says `fastboot boot` and a long command line; "First boot results (2026-11-21)" has
what LK did instead.

## When a kernel fails

### Where an exit lands

LK decides where the next start goes from two flags of the vendor kernel in RTC_PDN1, and
the kernel sets them (`drivers/soc/mediatek/cappu-spike.c` in the kernel branches) through
`/sys/module/cappu_spike/parameters/exit`. The names are those of kernel 134
(7.4.0-rc7-00134-gf3f84e86b395, 2026-12-24); the flags each one sets depend on which slot
holds the menu:

| `exit` | RTC_PDN1, menu in the boot slot (now) | RTC_PDN1, menu in the recovery slot (2026-12-20 to 2026-12-24) | The next restart, panic, watchdog reset or long-press reset lands in |
|---|---|---|---|
| `fastboot` | bit 13 | bit 13 | LK's fastboot screen |
| `menu` | neither | bits 5:4 = 01 | the boot menu, then its default |
| `lineage19` | bits 5:4 = 01 | neither | LineageOS 19.1 |

- The kernel finds the menu's slot from the boot mode LK passed in `/chosen/atag,boot`:
  mode 2 (RECOVERY) means LK loaded the menu from the recovery slot, any other mode the boot
  slot. kexec passes LK's `/chosen` on, so a system the menu started sees the mode LK used
  for the menu. The kernel logs it, for example "cappu-spike: LK started the menu in boot
  mode 0: the menu is in the boot slot". So one kernel works with either layout.
- The older names still work and mean the same places as before: `normal` is `lineage19`
  and `recovery` is `menu` (from when the menu was always in the recovery slot). Reading
  `exit` gives the new name.
- The kernel sets `fastboot` as soon as the PMIC is there. A system that fails before
  anything changes it stops at the fastboot screen and cannot loop.
- LineageOS 24 writes `recovery` at `sys.boot_completed` (its `init.cappu.rc`), which on
  kernel 134 means `menu`: after that a crash comes back to the menu (checked on
  2026-12-24: `exit` reads `menu` there). The name changes to `menu` with the next vendor
  image.
- Ubuntu's `cappu-restart-to-menu.service` (package `cappu-tablet` 0.4) writes `menu` once
  `multi-user.target` is reached, and `cappu-boot reboot` does the same; on kernel 134 the
  service has not been tried yet.
- The spike and the rescue shell leave it at `fastboot`.
- Two restart words override it for one restart: `reboot bootloader` is fastboot, and
  `reboot recovery` is LineageOS 19.1 from every system (the mainline kernel maps the word
  to `lineage19`; 19.1's own 3.18 kernel sets the recovery bits, which now start 19.1
  itself). Ubuntu's `systemctl reboot` carries no word ([ubuntu.md](ubuntu.md), "Moving to
  the other systems").
- `cappu_spike.fastboot` is the same switch as a boolean (1 is `fastboot`, 0 is
  `lineage19`).

A boot that stalls restarts by itself: the built-in command line has `panic=5 oops=panic
softlockup_panic=1`, and `cappu-spike.config` turns on the hung-task detector with a panic
after 30 s. The helper adds the hardware watchdog (30 s) and, until a host session or a
handover takes over, its restart after 120 s.

From fastboot, `fastboot reboot` starts the boot slot, the menu (LineageOS 24 after 5 s), and
`fastboot oem reboot-recovery` the recovery slot, LineageOS 19.1; until 2026-12-24 it was the
other way round. Where a kernel lands that dies before the PMIC driver has set the flag is
not recorded for the current kernels.

The story is in [bring-up-log.md](bring-up-log.md), "Out of LineageOS 24 without a host
(2026-11-25)" and "From one system to the other, and three things found on the way
(2026-11-26)".

### Reading the console of a failed boot

The board file reserves ramoops at 0x90000000, laid out so that the 3.18 ramoops of
LineageOS 19.1 finds the console zone (0x9007f000, 64 KiB) after a warm reset. A restart
keeps the log; a power-off loses it.

- On the next start of a mainline kernel the previous boot's console is
  `/sys/fs/pstore/console-ramoops-0`. The log records that name in the spike and in
  LineageOS 24; the rescue shell is the same helper as the spike and mounts pstore at the
  same place.
- On LineageOS 19.1 it is `/sys/fs/pstore/console-ramoops`, if 19.1's boot image reserves
  the same memory. `tools/los-boot-ramoops.py IN.img OUT.img` makes such an image from
  19.1's boot image (as pulled from the boot partition before 2026-12-24): it adds a no-map
  `ramoops-spike@90000000` node of 0xc0000 bytes to the DTB appended to the kernel and sets
  the command line to `bootopt=64S3,32N2,64N2 ramoops.mem_address=0x90000000
  ramoops.mem_size=0xc0000`, within LK's 99 characters. Kernel, ramdisk and the other header
  fields stay. The recovery slot of this tablet holds such an image (the boot slot until
  2026-12-24).

So after a kernel that ended at the fastboot screen: `fastboot oem reboot-recovery`, then
read the file in 19.1 as root. `tools/pull-crashlog.sh [RUN_DIR]` does both and saves the
log in `RUN_DIR` (by default the latest directory under `spike/runs/`), but it still starts
19.1 with `fastboot reboot`, which since 2026-12-24 starts the menu instead. The helper
logs each of its own failures with its errno to `/dev/kmsg`, so they are in the same log.

### Getting out of a restart loop

At every start the preloader is on USB for about two seconds as 0e8d:2000. A loop shows as
passes of it, with nothing after.

| Seen on the host | What it is | Way out |
|---|---|---|
| the preloader every 16 s | a reset without the watchdog's "auto restart" bit and with neither flag set, which preloader and LK take as the request for the charging mode (every such reset out of this kernel until 2026-11-26; the kernel now sets the bit) | `tools/preloader-mode.py FASTBOOT` as root: in the preloader's window it asks for fastboot, the preloader answers "TOOBTSAF", and LK stops at fastboot |
| the preloader every 38.6 s, nothing new in ramoops | LK stuck in its crash dump after a watchdog reset, reset by its own watchdog; it reads no fastboot request in that state | `tools/preloader-peek.py 0x40000000` as root: a read outside the peripheral range makes the preloader reset by software, the boot ROM's download mode shows for about 30 s (0e8d:0003), and the start after it is a normal one |
| fastboot stopped in the middle of a download | LK's fastboot hang | hold the Power key for 15 s |

The usage lines:

    preloader-mode.py [MODE] [SECONDS]     (default FASTBOOT, 120 s)
    preloader-peek.py [--write ADDR=VALUE ...] ADDR[:COUNT] ...

After a watchdog reset LK runs its crash dump unless the stock kernel's mini-dump record at
0x444f0000 is marked as dumped (first byte 0x81). The kernel writes that mark at every
start, and the log checked both ways that this ends the second kind of loop;
`/sys/module/cappu_spike/parameters/lk_dump` puts the stock byte back for a test.

`tools/exit-test.sh` leaves a running LineageOS 24 through one exit and reports where the
tablet came out, getting it out of a loop by itself: after the third preloader pass it uses
`preloader-peek.py` when the passes are 30 s or more apart, and `preloader-mode.py FASTBOOT`
otherwise. It reaches the tablet with adb over the USB network (10.77.0.2:5555 unless
`ADB_ADDR` says otherwise), needs `ANDROID_SERIAL` for fastboot, and ends with a line
`RESULT: ...`.

    exit-test.sh 'COMMANDS RUN ON THE TABLET BEFORE THE EXIT' [EXIT COMMAND, default reboot] [SECONDS, default 200]

By hand: a long press of the Power key resets a stuck kernel (the board file sets
`mediatek,long-press-mode = <1>` on the PMIC keys; without it the driver turns that reset
off). Holding Volume-Down at a start is the manual way into fastboot that
`preloader-mode.py` stands in for; the scripts and the log name it, but no test of it is
recorded. Holding Volume-Up at power-on starts the recovery slot, since 2026-12-24
LineageOS 19.1 (tried that day).

The story is in [bring-up-log.md](bring-up-log.md), "Standalone: LineageOS 24 from the
tablet's own storage (2026-11-23 night)" (the preloader's mode request), "From one system
to the other, and three things found on the way (2026-11-26)" (the 16 s loop) and "A
watchdog reset that did not come back (2026-11-26)" (the crash dump).
