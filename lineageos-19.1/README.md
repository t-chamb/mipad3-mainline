# LineageOS 19.1 in the recovery slot

LineageOS 19.1 (Android 12) on MediaTek's 3.18 kernel is the system the tablet ran before
the mainline work, and it stays. This directory has the patches that its boot image's
kernel carries on top of the published branch, and the two scripts that build that kernel
and put it into a boot image.

## What it is here

- Its boot image is in the recovery slot (GPT entry 8, `recovery`) since 2026-12-24. The
  boot slot (GPT entry 7, `boot`) holds the boot menu, which LK starts at every power-on
  without a key. LK loads the recovery slot, and so 19.1, when Volume Up is held at
  power-on, when the RTC's recovery flag is set (what `reboot recovery` asks for), or
  when the misc partition holds a `boot-recovery` message
  ([../docs/boot-chain.md](../docs/boot-chain.md), "Which slot LK starts"). From
  2026-12-20 to 2026-12-24 it was the other way round, 19.1 in the boot slot and the menu
  in the recovery slot; a power-on then went to 19.1 unless Volume Up was held.
- Its data partition is GPT entry 31 (`userdata`), plain ext4 without encryption. On
  2026-12-20 it was shrunk from 55328 MiB to 12288 MiB (3145728 blocks of 4 KiB) to make
  room for the LVM partition that holds LineageOS 24 and Ubuntu. Its `/los24` directory,
  where LineageOS 24 used to live as image files, was deleted in that conversion. A raw
  backup of the partition was taken first (`tools/multiboot/backup-19.1.sh`); restoring it
  has never been tried. [../docs/multiboot.md](../docs/multiboot.md) has the layout and the
  conversion.
- The kernel reports 3.18.123.

The mainline side relies on it for a few things:

- The host tools write LineageOS 24's volumes from it over adb
  (`tools/multiboot/multiboot-fill.sh`), and the recovery slot was written from it during
  the conversion (a `dd` onto `mmcblk0p8` after checking that its `PARTNAME` is `recovery`,
  then a read-back).
- LK's fastboot does not charge the battery, so a tablet that is low is charged from
  LineageOS 19.1 or another running system. Switched off with the cable in, the tablet
  is started by LK in its charging mode (KPOC), which loads the boot slot: that is the
  boot menu's charging screen now, not 19.1's own charging mode, which is no longer
  reached.
- LineageOS 24 takes the tablet's own Bluetooth address from a copy of the `BT_Addr` item
  of 19.1's nvdata partition, made once by hand.
- The mainline RTC driver keeps the year as the vendor software does (years since 1968), so
  19.1 shows the right date after a session of the mainline systems
  ([../docs/bring-up-log.md](../docs/bring-up-log.md), "From one system to the other, and
  three things found on the way").

## Its kernel

The source is `github.com/t-chamb/android_kernel_xiaomi_cappu`. Its base is the tablet's
kernel from `github.com/380583067/android_kernel_xiaomi_cappu`, branch `lineage-17.1`, at
a3149ff2c: the commit the 19.1 tree's local manifest pins.

| Branch | Head | On top of its base |
|---|---|---|
| `cappu-lineage-19.1-port` | a76f1579f | a3149ff2c plus one commit, "cappu: make the 3.18 MTK kernel build with the LineageOS 19.1 clang toolchain" |
| `cappu-lineage-19.1-gcc` | a46ed74f6 | a3149ff2c (without the commit above) plus five commits, listed below |
| `cappu-lineage-19.1-ddk19` | 7f811369b | `cappu-lineage-19.1-gcc` plus two commits, listed below |

The five commits of `cappu-lineage-19.1-gcc`, in order:

- "cappu_defconfig: RT_GROUP_SCHED, CPUSETS and SDCARD_FS off"
- "random: do not block /dev/random once the pool is seeded"
- "mtk-uart: fix four ways the Bluetooth port lost data"
- "audit: do not start disabled"
- "selinux: remove the forced permissive hack"

The two of `cappu-lineage-19.1-ddk19`:

- "gpu: PowerVR DDK 1.9 kernel driver and matching GED"
- "pvr: kill an app whose GPU context caused a lockup"

The kernel in the recovery slot is `cappu-lineage-19.1-ddk19` plus the four patches in
[kernel/](kernel/). They are `git format-patch` output (`git am` takes them), written by
`tools/sync-from-work.sh` from the local branch `cappu-19.1-ffs-aio` (927de2933), which is
not on GitHub.

[build19.sh](build19.sh) builds it: `cappu_defconfig`, then the target `Image.gz-dtb`
(ARCH arm64), with the GCC 4.9 of the LineageOS 19.1 tree
(`prebuilts/gcc/linux-x86/aarch64/aarch64-linux-android-4.9`) and that tree's prebuilt host
tools (make, flex, bison, and clang r416183b1 as the host compiler). It builds the worktree
`git-wt19`, which has `cappu-19.1-ffs-aio` checked out, into `out-wt19`; `J` sets the number
of jobs (default 24). The paths in it are those of the machine it was written on
(`/mnt/aosp/lineage-19.1` for the tree, `/mnt/aosp/kbuild-gcc` for the worktree and the
output).

[mkboot19.sh](mkboot19.sh) puts the result into a 19.1 boot image:

    usage: mkboot19.sh KERNEL DONOR.img NEW.img

The ramdisk, the command line and every header field come from the donor. Before it writes
anything it proves the recipe on the donor: packing the donor's own kernel and ramdisk again
has to give the donor byte for byte (zero bytes after the image, as in a partition dump, are
accepted). It then packs the new kernel, unpacks the result, and compares its ramdisk,
kernel and header fields with the donor's. It uses the mkbootimg of the 19.1 tree and never
flashes. A donor whose OS version word is 0 unpacks as version 0.0.0 and patch level
"2000-00", which mkbootimg does not take back; for such a donor the script leaves both
options out, which writes the same 0.

Each image is then run through `tools/los-boot-ramoops.py`:

    usage: los-boot-ramoops.py IN.img OUT.img

The tool adds a reserved-memory node at 0x90000000 to the device tree appended to the
kernel, and the matching ramoops settings to the command line, so that 19.1's pstore holds
the console of a mainline kernel that failed before it.

The first image, the one in the boot slot from 2026-12-20, was made this way from
LineageOS 19.1's own `boot.img`; the tool, applied to the old kernel's image, gives what
was in the boot slot byte for byte. The image in the recovery slot since 2026-12-24 was
made from that one as the donor, with the kernel that has patch 0004:

    mkboot19.sh Image.gz-dtb OLD-BOOT-SLOT.img new.img
    los-boot-ramoops.py new.img recovery19.img

Its ramdisk, device tree and command line are the same as before; only the kernel
changed. From LK's fastboot it goes on with `fastboot flash recovery recovery19.img`. From
a running Ubuntu it was written with `dd` onto `/dev/mmcblk0p8` (`conv=fsync`) after
checking that `/sys/class/block/mmcblk0p8/uevent` says `PARTNAME=recovery`, then compared
with the image by `cmp`.

## The FunctionFS patches (0001 to 0003)

Upstream fixes to FunctionFS (`drivers/usb/gadget/function/f_fs.c`), cherry-picked onto
3.18:

| Patch | Upstream commit | Subject | Change for 3.18 |
|---|---|---|---|
| `0001-usb-gadget-f_fs-Fix-use-after-free.patch` | 38740a5b87d53ceb89eb2c970150f6e94e00373a | usb: gadget: f_fs: Fix use-after-free | `aio_complete()` in place of `ki_complete()`; there is no eventfd notification, so only the write to `kiocb->private` goes |
| `0002-usb-gadget-ffs-handle-I-O-completion-in-order.patch` | addfc5823dbf3e6ed400e98e49c7e64b10e191d6 | usb: gadget: ffs: handle I/O completion in-order | `struct ffs_io_data` had no pointer to its `ffs_data` yet; the patch adds it and sets it where an asynchronous request is queued (also touches `u_fs.h`) |
| `0003-usb-gadget-ffs-Fix-BUG-when-userland-exits-with-subm.patch` | d52e4d0c0c428bf2ba35074a7495cdb28e2efbae | usb: gadget: ffs: Fix BUG when userland exits with submitted AIO transfers | none noted |

What each one fixes, as [../docs/bring-up-log.md](../docs/bring-up-log.md), "adb under
LineageOS 19.1", puts it:

- 0001: `io_data->kiocb->private = NULL` after `aio_complete()` wrote into a freed kiocb at
  every completion (CVE-2016-7912);
- 0002: completions went through `schedule_work()` and could reach adbd out of order on six
  cores; now there is one ordered workqueue per FunctionFS instance;
- 0003: the BUG when userland exits with AIO transfers still submitted.

## Why, and what is left

adb over USB from LineageOS 19.1 garbled about one stretch of data per 50 to 150 MB and hung
now and then. Android 12's adbd uses FunctionFS with AIO only, a path the stock Android 7
never took, and the 3.18 `f_fs.c` had these three upstream bugs on it.

With the patches, `tools/hw-tests/adb-usb-integrity.sh` moved 12 GiB in three runs (whole
files of 256 MiB each way, no pieces, no retries, SHA-256 on both ends): one push arrived
damaged, everything else intact, no hang, 900 of 900 shell round trips. Push ran at 26 to
28 MiB/s, pull at 34 to 40 MiB/s (second and third run; the first timed the push together
with the hash).

    usage: adb-usb-integrity.sh [ROUNDS] [MiB]     (default 6 rounds of 256 MiB each way)

So the rate fell to about one damaged push in 12 GiB, but it is not zero, and what causes the
rest is not known. With `KEEP=DIR` the script fetches a damaged file back a MiB at a time,
each piece checked against the tablet's own hash, and `tools/hw-tests/adb-corrupt-where.py`
shows where it differs and whether the wrong bytes are zeros or a copy of other data from
the stream:

    usage: adb-corrupt-where.py SENT RECEIVED

The damaged push of the test was not kept, so that has not been looked at yet. Until it is,
the host tools that move data over 19.1's adb (`tools/multiboot/backup-19.1.sh`,
`tools/multiboot/multiboot-fill.sh`) work in pieces with a checksum each and move a piece
again when it differs. `multiboot-fill.sh` also takes the USB device away from the host and
gives it back (through sudo) when the link stops answering.

## Patch 0004: started from the recovery slot

`0004-cappu-the-recovery-partition-holds-Android-boot-it-a.patch` ("cappu: the recovery
partition holds Android: boot it as a normal boot") is the tablet's own, not an upstream
commit. LK passes the boot mode it used in `/chosen/atag,boot`, and when it loads the
recovery slot that is `RECOVERY_BOOT` (2). The 3.18 kernel then acts as if it ran a
recovery: `mtkfb_blank()` returns without blanking, so the screen never turns off and the
tablet does not suspend, mtkfb treats the panel as in factory mode, and the fuel gauge
takes its start value from the RTC. The patch takes `RECOVERY_BOOT` as `NORMAL_BOOT` where
`drivers/misc/mediatek/boot/mt_boot_common.c` reads the mode, so every user of
`get_boot_mode()` sees a normal boot.

Checked on the tablet on 2026-12-24 with 19.1 started from the recovery slot:
`/sys/class/BOOT/BOOT/boot/boot_mode` reads 0, and turning the screen off runs
`early_suspend` and `lcm_suspend`. Deep sleep on battery has not been tried there yet (with
the cable in, USB keeps the tablet awake).

## To and from the other systems

| From | Do | Lands in |
|---|---|---|
| power-on | no key | the boot menu (boot slot), LineageOS 24 after 5 s |
| power-on | Volume Up held | LineageOS 19.1 |
| power-on | Volume Down held | LK's fastboot |
| LineageOS 19.1 | a plain restart | the boot menu, LineageOS 24 after 5 s |
| LineageOS 19.1 | `reboot recovery`, or Restart, Recovery in the power menu | LineageOS 19.1 again |
| LineageOS 19.1 | `reboot bootloader` | LK's fastboot |
| LineageOS 19.1 | power off with the cable in | the boot menu's charging screen |
| LineageOS 24 | `reboot recovery`, or Restart, Recovery in the power menu | LineageOS 19.1 |
| the boot menu | "LineageOS 19.1 (restart)" | LineageOS 19.1; not yet chosen by key on the tablet |
| the rescue shell | `/bin/cappu-helper restartto recovery` | LineageOS 19.1 |
| Ubuntu | `systemctl reboot recovery` | LineageOS 19.1 |
| Ubuntu | `systemctl reboot` | the boot menu |
| LK's fastboot | `fastboot reboot` | the boot slot: the boot menu |
| LK's fastboot | `fastboot oem reboot-recovery` | the recovery slot: LineageOS 19.1 |

The Recovery entry of the power menu needs advanced restart in both Android systems:
`settings put --lineage secure advanced_reboot 1`. Seen from 19.1's stock kernel,
`reboot recovery` sets the RTC's recovery flag, and LK then loads the recovery slot, which
is 19.1 itself; `reboot bootloader` sets the fastboot flag; a plain restart sets neither,
and LK loads the boot slot, the menu. The mainline kernels (LineageOS 24, Ubuntu, the
menu) turn the word `recovery` into LineageOS 19.1 in whichever slot it is, so "restart to
recovery" leads to 19.1 from every system. To go from 19.1 to LineageOS 24 or Ubuntu,
restart and let the menu start its default, or pick the entry there.

Checked on the tablet on 2026-12-24: Volume Up and no key at power-on, a plain restart from
19.1 to the menu and LineageOS 24, and a restart into 19.1 in the recovery slot. The
other rows follow from LK's rules and the kernels' code and were not tried with this
layout.
[../docs/multiboot.md](../docs/multiboot.md) has the boot menu,
[../docs/boot-chain.md](../docs/boot-chain.md) LK's rules, and
[../docs/lineageos-24.md](../docs/lineageos-24.md) the exits of LineageOS 24.
