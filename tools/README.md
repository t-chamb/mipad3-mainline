# Tools

Every file in this directory, one row each. The header comment of each file says more,
and most have a usage line there.

The scripts carry the paths of the machine they were written on (`/mnt/aosp/...`,
`/ssd/projects/...`). Many of them call each other through that machine's scratch
directory (`W=/mnt/aosp/tmp/work`), from which `sync-from-work.sh` copies most of them
here, and not through this directory. Read them as a record of the method and set the paths
before running one.

What most of them assume:

- The USB network link to the tablet: the tablet is 10.77.0.2, the host 10.77.0.1
  (`link-up.sh` sets up the host's side). These addresses and the gadget's MAC
  addresses (02:77:00:00:00:01 and 02:77:00:00:00:02) are made up, not read from a
  tablet.
- adb at 10.77.0.2:5555 as root, unless `ADB_ADDR` names another address.
- The tablet's adb and fastboot serial number in `ANDROID_SERIAL`. The eight spike
  scripts that `sync-from-work.sh` edits (`spike-loop.sh`, `spike-park.sh`,
  `spike-soak.sh`, `pull-crashlog.sh`, `wait-then-loop.sh`, `boot-recovery-image.sh`,
  `boot-variant.sh`, `resume-after-reset.sh`) also read `local.env` in this directory if
  it is there (one line, `ANDROID_SERIAL=...`; not tracked). `android-flash-boot.sh`,
  `android-reboot.sh` and `exit-test.sh` take it from the environment only.
- "Tablet" in the tables below: the script is copied to the tablet and runs there as
  root. Everything else runs on the host.

Where the method is written down: building in [docs/building.md](../docs/building.md),
the multi-boot layout in [docs/multiboot.md](../docs/multiboot.md), LineageOS 24 in
[docs/lineageos-24.md](../docs/lineageos-24.md), and what each tool found in
[docs/bring-up-log.md](../docs/bring-up-log.md).

## Building and packing

See [docs/building.md](../docs/building.md).

| File | What it does |
|---|---|
| `build-cappu.sh` | Builds the 7.4 kernel (`Image.gz` and the modules) from the arm64 defconfig and the seven `cappu-*.config` fragments at the top of this repository, and reports as `NOT APPLIED` every requested option that did not survive. `S` names the source tree, `O` the build directory, `FRAGS` the fragments. The device tree is compiled by `mkspike-bootimg.sh`. Packs nothing and never flashes. |
| `mkspike-bootimg.sh` | Compiles the DTB from `mt8176-xiaomi-cappu.dts`, appends it to `Image.gz`, checks both against LK's rules, and packs them with a toybox initramfs (`cappu-helper` as `/init`, the firmware) into a boot image for the recovery partition: the spike, `spike/boot-spike.img`. That partition holds LineageOS 19.1's image since 2026-12-24, which the spike replaces. `S`, `O`, `DTS`, `OUT` and `CMDLINE` come from the environment. Its last line says to write the image to the recovery partition and start it with `fastboot oem reboot-recovery`. Writes nothing to the tablet. |
| `mkandroid-bootimg.sh` | Packs a boot image that starts Android: the kernel and DTB through the work directory's copy of `mkspike-bootimg.sh`, and Android's first-stage ramdisk with `cappu-helper` as `/init`, Android's init kept as `/init.real`, the configuration named by `CONF` as `/android-boot.conf`, and firmware. A configuration with an `lvm` line also gets the static lvm and e2fsprogs tools of `multiboot/build-tools.sh` (from `TOOLS`), every toybox applet for the rescue shell, and `multiboot/ondevice/lvm.conf`. `S` and `O` reach `mkspike-bootimg.sh` from the environment. `[CONF=FILE] [IMG=NAME] [TOOLS=DIR] mkandroid-bootimg.sh [RAMDISK]`. The boot menu image in the boot slot, `spike/boot-loader2.img`, was made with `CONF=android-boot-lvm-loader.conf IMG=boot-loader2.img` (kernel 7.4.0-rc7-00134-gf3f84e86b395). Never flashes. |
| `swap-kernel-bootimg.sh` | Puts another kernel build into an existing boot image: kernel and DTB packed and checked by `mkspike-bootimg.sh`; ramdisk, command line and header fields from the donor image. The multi-boot images on the tablet got their later kernels this way ([docs/building.md](../docs/building.md)). `[S=TREE] [O=BUILDDIR] [DTS=FILE] swap-kernel-bootimg.sh DONOR.img NEW.img`. Never flashes. |
| `cappu-helper.c` | The init of every boot image here, built static for the initramfs (GPL-2.0-only). In the spike it serves a command shell on the USB serial gadget. In an Android image it reads `/android-boot.conf`, sets up network block devices, image files or logical volumes, shows the boot menu, and hands over to Android's init or to a Linux root on a volume. Its subcommands, run from the shell, include `restart`, `restartto`, `dump`, `serve`, `gptwrite` and `run`; `restartto recovery`, like the menu's LineageOS 19.1 entry, restarts into 19.1 in whichever slot it is. The configuration keywords are listed in the comment above `struct boot_conf`. Since the menu moved to the boot slot (2026-12-24) it also handles LK's charging start (KPOC, boot mode 8, read from `/proc/device-tree/chosen/atag,boot` by `lk_boot_mode()`): `charging_wait()` shows "Mi Pad 3 / Charging: N % / Power key: boot menu" on the console and blanks the screen after 30 s (`screen_blank()`); any key lights it again, Power or Enter while it is lit goes on to the boot menu, and a charger gone for two readings a second apart syncs and powers off. Charging is set up as at every menu start; the 120 s dead-man restart and the host-silence watchdog are stopped while it waits. |
| `toybox.config` | The `.config` the boot image's toybox was built with. |
| `los24-build.sh` | Builds targets in the LineageOS 24 tree inside a memory-capped, low-priority systemd scope. `los24-build.sh [-j N] TARGET...`; `LUNCH` names another product. See [docs/lineageos-24.md](../docs/lineageos-24.md). |
| `los-boot-ramoops.py` | Makes a LineageOS 19.1 boot image (3.18 kernel) reserve the memory where the mainline kernel keeps its ramoops console, so that 19.1 can show the console of a mainline boot that failed: a reserved-memory node in the DTB appended to the kernel, and the ramoops settings on the command line. Kernel, ramdisk and the other header fields stay as they were. `los-boot-ramoops.py IN.img OUT.img`. 19.1's image in the recovery slot (since 2026-12-24) is `lineageos-19.1/mkboot19.sh`'s output (the new kernel with patch 0004 in the old image) run through it. See [lineageos-19.1/README.md](../lineageos-19.1/README.md) and "LineageOS 19.1's image for the recovery slot" in [docs/building.md](../docs/building.md). |

## Boot configurations

What `cappu-helper` reads as `/android-boot.conf`. `mkandroid-bootimg.sh` puts the file
named by `CONF` there.

| File | What it does |
|---|---|
| `android-boot-lvm.conf` | Multi-boot, as on the tablet from 2026-12-20 to 2026-12-24 (the menu image since then is the next row): LineageOS 24's five logical volumes in volume group `cappu` on the partition named `lvm`, a Linux root on the volume `linux_root`, and the boot menu for 5 s with LineageOS 24 as its default. The menu offers Linux whenever the `linux` line is there; the helper does not check that the volume exists. The same file is `multiboot/ondevice/android-boot-lvm.conf`. See [docs/multiboot.md](../docs/multiboot.md). |
| `android-boot-lvm-loader.conf` | The menu image's since 2026-12-24, in the boot slot since the slot swap that day: as `android-boot-lvm.conf` plus `loader boot`, so the menu lists the boot entries on the volume `cappu/boot` and starts them with kexec (the image needs a kernel with `cappu-kexec.config`). The built-in entries stand in when the volume has none. See "Boot entries and kexec" in [docs/multiboot.md](../docs/multiboot.md). |
| `android-boot-lvm-direct.conf` | The volumes of `android-boot-lvm.conf` without a menu: the initrd of LineageOS 24's boot entry, which starts Android's init straight away. |
| `android-boot-lvm-linux.conf` | As `android-boot-lvm.conf`, with Linux as the menu's default. |
| `android-boot-rescue.conf` | As `android-boot-lvm.conf`, with the rescue shell as the default: the image for the storage conversion and for repairs. |
| `android-boot.conf` | Tethered: Android's block devices are network block devices served by the host (`android-host.sh`), with dm-crypt on each. The key is there to change the bit patterns on the wire; it is not a secret. The default of `mkandroid-bootimg.sh`. |
| `android-boot-local.conf` | Superseded, see the last section. |

## Flashing, booting and test loops

The spike is the mainline kernel with a toybox initramfs and `cappu-helper` as init, as
`mkspike-bootimg.sh` packs it. Every script here that writes the recovery partition
replaces what is there, which on the tablet since 2026-12-24 is LineageOS 19.1's boot
image (the boot menu is in the boot slot): keep a copy. These scripts were written while
the boot slot held 19.1: where they run `fastboot reboot` to reach 19.1, that now starts
the boot menu, and `fastboot oem reboot-recovery` now starts 19.1 when the recovery slot
holds it. The slots: [docs/building.md](../docs/building.md), "Putting an image into a
slot". See docs/bring-up-log.md, "State on 2026-11-22" and its "Test loop", and "Test loop
without fastboot downloads".

| File | What it does |
|---|---|
| `spike-shell.py` | Runs commands on the spike's shell over the USB serial gadget (the tty whose USB vendor is 0525; needs root). `--upload FILE TARGET` writes a file to the recovery partition or under /tmp and reports a CRC-32 of what was written and of what reads back. The other scripts and `multiboot-convert.py` reach the tablet's shell through it. |
| `spike-loop.sh` | Hands-off spike run: writes the spike to the recovery slot from the running system (the spike over its serial shell, 19.1 over adb; from fastboot it starts 19.1 first), then takes the tablet to fastboot, boots the slot once with `fastboot oem reboot-recovery`, runs a session on its shell and saves the output. `SPIKE=IMAGE`; `NOFLASH=1` boots what is already there. |
| `boot-variant.sh` | Boots another spike image from fastboot or from a running spike: writes it to recovery over the serial channel, restarts, boots it. |
| `boot-recovery-image.sh` | Writes a boot image to recovery from whatever runs (the spike over its shell, LineageOS over adb) and boots it once. This is how an Android boot image first gets there. |
| `android-flash-boot.sh` | Writes a boot image to recovery (`mmcblk0p8`; since 2026-12-24 19.1's slot, not the menu's) from the running mainline Android (root adb over the USB link), checks it by SHA-256 and restarts into it through `android-reboot.sh`. See [docs/lineageos-24.md](../docs/lineageos-24.md). |
| `android-reboot.sh` | Restarts the Android on the mainline kernel over adb, sends it from fastboot to the recovery image if it stops there (since 2026-12-24 that is 19.1; `fastboot reboot` reaches the menu), waits for `sys.boot_completed` and leaves adbd running as root. |
| `exit-test.sh` | Leaves the running LineageOS 24 by one of its exits and reports where the tablet lands, counting the preloader's passes on USB. At a third pass (a restart loop) less than 30 s after the last, it takes the tablet to fastboot through the preloader; at 30 s or more it resets the tablet with `preloader-peek.py 0x40000000` and expects LineageOS 24 back. Prints a last line `RESULT: ...`. See docs/bring-up-log.md, "A watchdog reset that did not come back". |
| `spike-soak.sh` | Boots the spike in recovery N times and records for each boot whether the display came up or the kernel hung. Leaves the tablet in fastboot. |
| `spike-park.sh` | From a running spike or from fastboot: puts the Wi-Fi and Bluetooth chip in reset, restarts and starts LineageOS 19.1 with `fastboot reboot`, for charging and normal use. Since 2026-12-24 `fastboot reboot` starts the menu instead. |
| `wait-then-loop.sh` | Waits until the tablet answers on adb or fastboot, then runs `spike-loop.sh` and prints the session's results. For use after a forced restart. |
| `resume-after-reset.sh` | After a Power-key reset: boots the image in recovery from fastboot, replaces it with the current spike over the serial channel, boots that and brings the USB network link up. |
| `pull-crashlog.sh` | After the spike reset itself into fastboot: boots LineageOS 19.1, whose boot image reserves the spike's ramoops zone (`los-boot-ramoops.py`), and saves the spike's console next to the run. It boots 19.1 with `fastboot reboot`, which since 2026-12-24 starts the menu; `fastboot oem reboot-recovery` reaches 19.1 now. |
| `fastboot-unstick.py` | Written to free LK's fastboot after a download that stalled, by sending filler bytes until LK answers (a download alone writes nothing to flash). On 2026-11-22 it only confirmed the hang: LK was not reading, and only a 15 s hold of the Power key helped (docs/bring-up-log.md, "Test loop without fastboot downloads"). Root. |
| `preloader-mode.py` | Sends a boot mode (default `FASTBOOT`) to the MediaTek preloader in the two seconds it is on USB at every start: the way out of a restart loop without holding Volume-Down. Root. |
| `preloader-peek.py` | 32-bit reads and, with `--write`, writes of registers through the preloader's download protocol, for a tablet that does not get past its bootloader. Root. |

## LineageOS 24 on the tablet: measuring and debugging

Root adb over the USB network link. See docs/bring-up-log.md, "A bit sluggish", "A
compositor waiting for ever" and "Mesa 26.3.1".

| File | What it does |
|---|---|
| `android-ui.py` | Drives Android's UI over adb without looking at it: prints the visible texts of a uiautomator dump, or taps the first node whose text or description matches a word. `android-ui.py [--addr HOST:PORT] show`, `... tap WORD [WORD...]`. |
| `android-scroll-bench.sh` | Frame times of a scrolling list: scrolls Settings three times down and up with injected swipes and prints HWUI's frame statistics by stage. |
| `android-framestats.py` | Median and 90th percentile per stage of the frames in `dumpsys gfxinfo PKG framestats` (on stdin). |
| `android-perf.sh` | simpleperf CPU profile of Settings while its list scrolls: the busiest threads, then the driver's entry points and the hottest functions of the render thread and of zink's submit thread. |
| `android-gpu-jobs.sh` | Traces the DRM scheduler while Settings scrolls and prints the GPU jobs of a few consecutive frames. |
| `android-swap-lib.sh` | Tries rebuilt vendor libraries on the running Android: stops the framework, bind-mounts each new file over the installed one, starts the framework again. Gone at the next restart; `--undo` goes back sooner. |
| `android-try-libs.sh` | Runs one command with the Mesa libraries of an `out-android` directory bind-mounted in a mount namespace of its own; the running system keeps its own libraries. |
| `android-sleepwake-soak.sh` | Screen off and on N times, checking after each that the compositor answers and the panel shows a picture; stops at the first failure. |
| `android-coldstart-loop.sh` | Tablet. Cold-starts a few applications N times and counts the GPU firmware's recoveries and the fatal signals. |
| `android-ui-stress.sh` | Tablet. Keeps the interface busy the way a person does until a stop file appears or a hang or stall capture has been taken. |
| `android-sleepwake-loop.sh` | Tablet. Screen off and on in a loop with varying pauses, until a stop file appears or a hang or stall capture has been taken. |
| `gputrace-setup.sh` | Tablet. Sets up the kernel trace for the GPU tests: scheduler, fences, the GPU's interrupt, power transitions, display commits, task switches. `lean` leaves out task switches, interrupts, clocks and regulators, so that the buffer reaches back many minutes. |
| `hangwatch.sh` | Tablet. Keeps that trace running and, when the compositor stops answering three checks in a row, saves what is needed to find the fence everybody waits for (through `stallcap.sh`). |
| `stallcap.sh` | Tablet. `begin` saves the kernel side of a stall (thread stacks, interrupts, GPU and display state) without stopping the trace; `end` stops the trace and saves it with the logs. |
| `hwr-watch.sh` | Tablet. Watches the GPU firmware's hardware-recovery counter and notes which process the faulting job belonged to. |
| `soak-monitor.sh` | Host side of a soak: asks the tablet every 2 minutes about restarts, captures, GPU recoveries, the overlay watch, the load script and the battery, and stops at the first event or after HOURS. `soak-monitor.sh LABEL HOURS`, for a soak that writes to `/data/local/tmp/LABEL`. |
| `los24-soak-start.sh` | Starts a soak on LineageOS 24 over root adb: `android-ui-stress.sh` with `hwr-watch.sh`, `ovl-watch.sh` and `hangwatch.sh`, all detached on the tablet, logs in `/data/local/tmp/LABEL`. Saves the stay-awake setting and the kernel trace state first. `los24-soak-start.sh LABEL HOURS`, then `soak-monitor.sh LABEL HOURS` on the host. |
| `los24-soak-stop.sh` | Stops that soak and reports on it (rounds, GPU recoveries, captures, crashes and ANRs, kernel warnings, battery), copies the logs to `$OUT/LABEL-logs/` and puts back what the start script saved. |
| `los24-verify.sh` | After a new boot or vendor image: kernel, the GLES and Vulkan driver builds, cgroup and composer errors, crashes, SELinux denials. `WANT_KERNEL`, `WANT_GLES` and `WANT_VK` are printed beside what the tablet reports. |
| `los24-uibench.sh` | The same interface scenarios before and after a change, ROUNDS times each: Settings list scroll, app drawer, notification shade, recents, with SurfaceFlinger's timestats and the app's frame statistics per scenario; then cold starts of three apps. Touches only runtime state, except the stay-awake setting, which it puts back. `los24-uibench.sh LABEL [ROUNDS]`; `SCEN` picks scenarios, `COLD=0` skips the cold starts. |
| `los24-uibench-summary.py` | The medians of `los24-uibench.sh` runs side by side: frame rate while animating, share of single-refresh intervals, GPU-composed frames, the app's janky share and percentiles, cold-start times. `los24-uibench-summary.py DIR [DIR...]`. |

## USB link, network block devices and the gadget

See docs/bring-up-log.md, "LineageOS 24 with the framework" (a packet the tablet cannot
receive).

| File | What it does |
|---|---|
| `link-up.sh` | Host side of the USB network link: gives the cdc_ncm interface with MAC 02:77:00:00:00:01 the address 10.77.0.1/24 and keeps NetworkManager off it. `reset` first makes the host enumerate the tablet again. Needed again after every restart and every resume of the tablet. |
| `android-host.sh` | Host side of the tethered boot (`android-boot.conf`): exports system, vendor, userdata and metadata as network block devices, encrypted with `nbd-encrypt.py` and the key of `android-boot.conf`, and gives the link its address when it appears. `FRESH=1` starts from empty userdata and metadata. `[FRESH=1] android-host.sh [PRODUCT_OUT]`. |
| `nbd-encrypt.py` | Encrypts an image (or with `-d` decrypts it) the way the tablet's dm-crypt reads it back: AES-256-XTS, 4096-byte sectors. What crosses USB is then ciphertext, which the tablet's receiver takes. `nbd-encrypt.py [-d] IN OUT HEXKEY`. |
| `ncm-replay.py` | Replays a region of a file to the tablet as lone full-size UDP datagrams. |
| `ncm-burst.py` | Sends bursts of UDP datagrams that cdc_ncm packs into one NTB each. |
| `ncm-pattern.sh` | Sends datagrams of one repeated byte pattern each and counts the NCM framing errors the gadget logs: which patterns the tablet's receiver cannot take. |
| `killer-test.sh` | Sends the datagram the receiver cannot take (a stretch of the system image, three quarters of it 0xCC) N times and counts the framing errors. |
| `killer-measure.py` | Sends a payload N times and reads from usbmon how long each bulk OUT transfer takes on the host; one that needs link-level retries takes milliseconds. Root. |
| `phy-poke.sh` | Tries one value of a USB PHY register and puts the old value back whatever happens, from a background job started on the tablet before the write. |

## Display and panel probes

See docs/bring-up-log.md, "A black panel that everything reported as on" and "A
compositor waiting for ever".

| File | What it does |
|---|---|
| `panel-x.sh` | Runs a list of steps on the panel through the driver's bring-up attributes (`dcs`, `rst`) from the spike's shell and prints what the panel reports. |
| `panel-rd-android.sh` | Panel status under Android: power mode, page-0 register 0xb7 (0x00 with a picture, 0x40 without), the panel's brightness readout, the bias register, the backlight level and the wakefulness. |
| `panel-dump.py` | Dumps the NT35523's registers through the driver's raw DCS attribute: the status registers, then 0xb0 to 0xff of each manufacturer page. Spike shell, root. |
| `tps-probe.sh` | Tablet, display asleep. Drives the panel supply enables by hand and reads the TPS65132's voltage registers. |
| `disp-regs.sh` | Tablet. The display pipeline's registers as they are (overlay, RDMA, DSI, mutex, mmsys routing), through /dev/mem. Reads only. |
| `ovl-watch.sh` | Tablet. Reports the moment the overlay's frame interrupt count stops while the display is on, with the overlay's flow-control state. |
| `los-regs.sh` | Tablet, under the stock LineageOS 19.1 kernel. Display registers through that kernel's dispsys debugfs file. Its output is [docs/captures/los-display-registers.txt](../docs/captures/los-display-registers.txt). |

## Hardware tests (`hw-tests/`)

See docs/bring-up-log.md, "The rest of the hardware", "Deep sleep" and "adb under
LineageOS 19.1".

| File | What it does |
|---|---|
| `audio-test.sh` | Runs on the host and drives the tablet over adb (`SERIAL`, default 10.77.0.2:5555): the steps for the sound card, lowest level first (stage K: k0 to k9; stage A: a1 to a4), one step per call, with the speaker safety rules at its top. Written before the card first played; what was measured is in the log ("The rest of the hardware", Audio). |
| `gen-tones.py` | Makes the test tones: 1 kHz, 48 kHz stereo 16-bit WAV, at -40, -30 and -20 dBFS, and at -30 dBFS on the left or the right channel only. |
| `tone-check.py` | Level of a capture per channel: overall RMS and the 1 kHz component, in dBFS. |
| `wav-level.py` | Peak, RMS and DC offset per channel of a 16-bit WAV, and the RMS of each half second (the microphone test, step k9). |
| `sleep-test.sh` | Host side of the staged sleep tests, one stage per call (0, A1 to E for suspend-to-idle, F1 to I for deep sleep); prints `RESULT: PASS`, `FAIL`, `RESET` or `LOST`. |
| `sleep-ontablet.sh` | Tablet. The tablet side of those stages, started detached by `sleep-test.sh`; every stage that suspends arms a dead-man restart first. |
| `cut.sh` | Tablet, debug kernel. Suspends and resumes the devices again and again, taking the USB port down a set time after the host's bus reset, and stops at the first cycle that leaves the controller deaf. |
| `runcut.sh` | Host side of `cut.sh`, over adb on Wi-Fi (`ADB_WIFI`). |
| `rapid.sh` | Tablet. Suspend-to-idle cycles back to back, each ended by an RTC alarm, with mtu3's trace events on; stops when the gadget is found deaf. |
| `cure.sh` | Tablet. One attempt per call to revive a deaf USB controller, weakest first. Writes controller and PHY registers. |
| `usb-state.sh` | Tablet. Everything readable about the USB controller, to compare a working gadget with a deaf one. Reads only. |
| `watch.sh` | Tablet. Samples the USB controller as fast as it can and writes a line whenever something changed. Reads only. |
| `adb-usb-integrity.sh` | Pushes and pulls whole files of random data over adb on USB, compares SHA-256 on both ends and times each transfer, then runs many short shell round trips. Written for LineageOS 19.1's adbd. `KEEP=DIR` fetches a damaged push back a MiB at a time. |
| `adb-corrupt-where.py` | Where and how a transfer went wrong: the differing byte ranges, and whether the wrong bytes are zeros, a copy of other data from the stream, or something else. |
| `preloader-pmic.py` | PMIC registers through the PMIC wrapper, read and written by way of `../preloader-peek.py`. |
| `runs/` | Logs of runs on this tablet (`sleep-test.sh` and `runcut.sh` write there). Not published: the kernel logs carry serial numbers. |

## Multi-boot (`multiboot/`)

The storage conversion of 2026-12-20 and the tools to keep the volumes. See
[docs/multiboot.md](../docs/multiboot.md).

| File | What it does |
|---|---|
| `backup-19.1.sh` | Raw backup of 19.1's userdata partition, taken from LineageOS 19.1 over adb with the framework stopped. The partition comes over in checksummed pieces, and a damaged piece is fetched again. `[MINBATT=30] [CHUNK=2048] [PIECE=32] [RESUME=1] backup-19.1.sh OUTDIR`. The restore is one line in its header; it is untested. |
| `gpt-plan.py` | On the host, from saved images of the old partition table (its first 34 and last 33 sectors): shrinks userdata to `--keep-mib` and gives the space behind it to an entry nobody uses (`bk2` by default), renamed (`lvm` by default). Adds no entry: LK stops at a 32nd. `gpt-plan.py --in DIR --out DIR --keep-mib N [--reuse bk2] [--name lvm]`, or `--in DIR --show`. |
| `multiboot-convert.py` | Converts the storage one stage per call (`status`, `check`, `shrink`, `gpt`, `lvm`, `map`), driving the rescue shell of the multi-boot image over the USB serial port; stops at the first answer that is not as expected. `status` and `check` write nothing; `map` writes the volume map to `--map-out FILE`; `--no-discard` leaves out the discard in `lvm`. `multiboot-convert.py [--socket PATH] --gpt DIR --keep-mib N STAGE`. |
| `multiboot-fill.sh` | Writes an image into one logical volume from LineageOS 19.1 over adb, with dd at the volume's place in the `lvm` partition, in pieces checked before and after writing. A second run skips what is there. Re-authorizes the USB device through sudo when adb hangs. `[PIECE=64] multiboot-fill.sh MAPFILE VOLUME IMAGE`. |
| `volumes.map` | This tablet's map as the `map` stage wrote it: volume name, offset in the `lvm` partition and size, both in MiB. `linux_root`, made later, is not in it. |
| `vendor-manifest.py` | Read-only manifest of an ext4 image through debugfs (type, path, mode, owner, size, SHA-256 or link target, xattrs, mtime), to compare two images. |
| `build-tools.sh` | Static builds of lvm, dmsetup and e2fsprogs (e2fsck, resize2fs, mke2fs, tune2fs, dumpe2fs, debugfs) for the initramfs and for adb root under 19.1, from LVM2 2.03.44, e2fsprogs 1.47.4 and libaio 0.3.113. `build-tools.sh [ARCH]`, `arm64` (default) or `x86_64`. |
| `build-vmkernel.sh` | An arm64 kernel for QEMU's `virt` machine from the tablet's kernel tree, for a disk on an emulated SDHCI PCI controller, so that the device names are the tablet's (`mmcblk0pN`). |
| `build-vmkernel-x86.sh` | The x86-64 twin, for the same rehearsal under KVM. |
| `ondevice/lvm.conf` | lvm's configuration in the initramfs: the eMMC's partitions only, no udev, no metadata backup or archive. |
| `ondevice/lvm-android.conf` | For the static lvm run inside LineageOS 24 from `/data/local/tmp/lvm`: scans /dev/block, accepts only `mmcblk0p27`, no udev. |
| `ondevice/android-boot-lvm.conf` | The same file as `../android-boot-lvm.conf` above. |
| `cappu-kexec.c` | Stand-alone test of `kexec_file_load()` for the tablet (static, no kexec-tools): `cappu-kexec [-n] KERNEL INITRD\|- CMDLINE` loads the kernel and initrd and, without `-n`, jumps. A gzip kernel must be unpacked first. |
| `install-boot-entry.sh` | Run on the host: copies a kernel and initrd to the tablet's `/boot` over ssh and writes a boot entry, each file checked by SHA-256 before it is renamed into place and the entry written last, then shows the menu as the loader would read it. `install-boot-entry.sh ID TITLE SORT-KEY KERNEL INITRD OPTIONS`. Ubuntu's own kernels need no such step: `kernel-install` writes their entries. |

`multiboot/vm/` is the rehearsal of the conversion in QEMU before it ran on the tablet.
`run-x86.sh` and `run-arm64.sh` need `GPT_DUMPS` to name a directory with the tablet's
own saved GPT (`pgpt-first34.bin` and `sgpt-last33.bin`). That is not published: it
carries the disk's GUIDs. The drivers also take the new table that `gpt-plan.py` made
from it.

| File | What it does |
|---|---|
| `run-x86.sh` | x86-64 guest under KVM. `disk` makes a virtual eMMC of the tablet's size with its table and an ext4 with 19.1's features; `initrd` packs the guest's initramfs (the host's busybox, lvm and e2fsprogs, and x86 builds of `cappu-helper`, `vm-init` and `fake-init`, which the script does not make); `fill`, `verify` and `localprep` run `rehearse.sh`; `convert` runs its full mode, which fails for want of `/convert.sh`; `boot NAME [KEYS...]` starts the helper as init and sends KEYS to its menu. |
| `run-arm64.sh` | An emulated arm64 guest with the tablet's own initramfs binaries (`cappu-helper`, toybox, the static tools of `build-tools.sh`): `disk`, `initrd`, `boot NAME [KEYS...]`. |
| `rehearse-driver-x86.sh` | The conversion as on the tablet: the x86 guest sits in the helper's rescue shell and `multiboot-convert.py` drives it stage by stage over a serial socket; then Android and Linux are booted from the menu. |
| `rehearse-driver-arm64.sh` | The same in the arm64 guest, with `--no-discard` (the emulated eMMC writes zeros for a discard) and the `map` stage. It writes `menu-arm64.conf` and `menu-linux-arm64.conf` from `rescue-arm64.conf`. |
| `rehearse-arm64.py` | arm64 guest, over the rescue shell: `fill` puts files on the data file system and keeps their checksums; `verify` compares them after the conversion, checks the volumes and makes a small Linux root. |
| `rehearse.sh` | Runs inside the x86 guest, chosen by `rehearse=` on the kernel command line: `fill`, `verify`, and `localprep` (image files for the older image-file mode). Its full mode calls a `/convert.sh` that the initramfs of `run-x86.sh` does not contain. |
| `vm-init.c` | PID 1 of the guest for `rehearse.sh`: runs it with the console as its output, then powers off. |
| `fake-init.c` | Stands in for Android's init and for a Linux `/sbin/init`: reports what it was handed, then powers off. |
| `menu.conf`, `rescue.conf` | x86 guest configurations: logical volumes, the menu for 3 s with LineageOS 24 or the rescue shell as default, the shell on the second serial port, no USB gadget. |
| `menu-arm64.conf`, `menu-linux-arm64.conf`, `rescue-arm64.conf` | The same for the arm64 guest, with LineageOS 24, Linux or the rescue shell as default; the shell is on `/dev/ttyS0`, a PCI serial port beside the console. The first two are copies of the third made by `rehearse-driver-arm64.sh`, and keep its first comment line. |
| `local.conf` | Guest configuration of the older image-file mode. |

## Keeping this repository in step

| File | What it does |
|---|---|
| `sync-from-work.sh` | Copies the working files into this repository: from the scratch directory of the machine they were written on (`CAPPU_WORK`, default `/mnt/aosp/tmp/work`) the scripts of this directory, `multiboot/`, `ubuntu/` and `userspace/tests/gpu-bench/`; from the other trees there the Android device tree and the changes to other Android projects, the Mesa recipes and the Mesa 26.3 series, LineageOS 19.1's kernel patches with `build19.sh` and `mkboot19.sh`, and `userspace/tests/android/`. In the copies of eight scripts the tablet's serial number becomes a read of `local.env` and `ANDROID_SERIAL`. When `local.env` names the serial number, the script stops if it is left in any file git would take. `hw-tests/`, `swap-kernel-bootimg.sh`, `multiboot/cappu-kexec.c`, `multiboot/install-boot-entry.sh`, `ubuntu/build-cappu-tablet.sh`, `ubuntu/cappu-tablet/` and this file are not among what it copies: they are kept here by hand. |
| `local.env` | Not tracked. The place for `ANDROID_SERIAL`. |

## Superseded since 2026-12-20: the image-file mode

From 2026-11-23 LineageOS 24 ran from image files in `/data/los24` on LineageOS 19.1's
userdata partition (docs/bring-up-log.md, "Standalone: LineageOS 24 from the tablet's
own storage"). The conversion of 2026-12-20 moved it to logical volumes and deleted
`/data/los24` ([docs/multiboot.md](../docs/multiboot.md)). The helper still reads the
`local` and `image` lines, but the files below belong to the old arrangement and are
kept for the record. So are `multiboot/vm/local.conf` and the `localprep` phase of
`multiboot/vm/rehearse.sh`.

| File | What it did |
|---|---|
| `android-boot-local.conf` | Helper configuration for LineageOS 24 from image files on the tablet's storage, with `misc.img` standing in for the misc partition. |
| `android-install-local.sh` | Put the LineageOS 24 system and vendor images into `/data/los24` from a tablet up on the mainline kernel; with `FRESH=1` it removed the old data and metadata images, which the helper then made anew. |
| `userdata-backup.sh` | Raw backup of 19.1's userdata partition from the mainline Android over the USB network link: compressed on the tablet, with the SHA-256 and length of what arrives computed on the host. It made the copy taken before the image files went in. The backup before the conversion was made with `multiboot/backup-19.1.sh`. |
