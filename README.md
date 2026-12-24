# Xiaomi Mi Pad 3 (cappu) on mainline Linux

Bring-up notes and tools for running mainline Linux on the Mi Pad 3 (MediaTek MT8176,
MT8173 family) from its stock bootloader. A mainline kernel in the boot slot starts
LineageOS 24 (Android 17) or Ubuntu 26.04 from LVM volumes on the eMMC, chosen in a boot
menu; LineageOS 19.1 is in the recovery slot with its 3.18 kernel. The tablet runs branch
`cappu-rc7-perf2` of `github.com/t-chamb/linux` (`7.4.0-rc7-00134-gf3f84e86b395`,
`cappu-rc7-next` plus two commits); the other branches are in
[docs/building.md](docs/building.md#branches). Both systems use
Mesa from `github.com/t-chamb/mesa`, branch `cappu-26.3.3` (Mesa 26.3.3 plus 27 commits).

See also `github.com/Neur-alx/nura-xiaomi-cappu`, Nura Linux (with postmarketOS
packaging) for the same tablet on v7.4-rc7. It had deep sleep through the SPM (Ryan
Brue's driver) first; `cappu-rc7-next` carries that driver in the form Nura gave it. Nura
also drives the lens focus motor (DW9763), which this port does not, and its cameras run
on the seninf and CAMSV drivers of MediaTek's ISP 3.0 series.

## Status (2026-12-22)

| Area | State |
|------|-------|
| Boot | From the stock LK and BL31 as an Android boot image in the boot slot (since 2026-12-24; the recovery slot before): the multi-boot image, the `cappu-rc7-perf2` kernel with `cappu-helper` as its init. At power-on without a key the helper shows a menu on the panel (LineageOS 24, Linux, Rescue shell (USB), LineageOS 19.1 (restart), Power off; volume keys move, the Power key starts) and starts LineageOS 24 after 5 s; a plain restart from any system comes back to it. With the tablet off and a charger in it shows the charge level until the Power key opens the menu. The recovery slot holds LineageOS 19.1 on its 3.18 kernel, with three upstream f_fs fixes for adb and one that makes it boot from that slot as a normal boot: Volume Up held at power-on, or "restart to recovery" from any system, starts it. Volume Down held at power-on is LK's fastboot |
| CPUs | All six (4x A53, 2x A72); cpufreq (A53 0.5 to 1.7 GHz, A72 0.5 to 2.1 GHz) with thermal throttling; no cpuidle yet |
| Storage | eMMC, HS400. LineageOS 19.1's data partition is 12 GiB; GPT entry 27 is now a 43039 MiB LVM physical volume, volume group `cappu`, holding the volumes of LineageOS 24 and Ubuntu |
| Console | LK's framebuffer until the display driver binds; USB serial gadget; pstore |
| Display | mediatek-drm, dual-link DSI, 1536x2048 at 59.97 Hz, panel power (reset, bias at 5.6 V) and backlight; survives blanking and Android's display sleep |
| GPU | PowerVR GX6250 with drm/imagination and Mesa's Vulkan driver: Mesa 26.3.3 plus the 27 commits of `t-chamb/mesa` `cappu-26.3.3`. OpenGL ES 3.1 through zink; LineageOS 24 reports "OpenGL ES 3.1 Mesa 26.3.3 (git-53ed71bfe1)". Under Ubuntu (package `mesa-cappu`) Phosh and GNOME with a full-screen client draw at every refresh, 60 fps; under LineageOS 24 lists scroll at 60 fps, while the app drawer runs at about 52 fps, the notification shade at 41 to 43 and recents at 37, held back by the GPU's fragment rate |
| Power | bq24297 charger and bq27520 gauge; charges at about 1.4 A from a 3 A USB-C port. Under Android a health HAL of the tablet's own keeps a battery that sags under load from shutting the system down |
| Wi-Fi | BCM4356 over SDIO (brcmfmac). Under Android through wificond and wpa_supplicant: scans both bands, connects. Under Ubuntu it has connected, but the image has no profile for it |
| Touch | FT5426 multi-touch works under Android (taps, swipes); the three keys below the panel are mapped (Recents, Home, Back) and lit |
| IOMMU | M4U with all six larbs; the display runs behind it from the first modeset |
| Android | LineageOS 24 (Android 17), built from a device tree of its own, runs standalone from five LVM volumes (system and vendor read-only, data, metadata, misc) next to LineageOS 19.1: usable by hand, all 4 GB of RAM, Google apps built in. Rendering on the GPU by default (zink on the PowerVR Vulkan driver), or on ANGLE over SwiftShader (about half the speed) with `persist.vendor.cappu.gfx=sw` |
| Ubuntu | Ubuntu 26.04 on the 10 GiB `linux_root` volume, started by the menu's "Linux" entry. GDM logs in to Phosh by itself; GNOME and Lomiri are the other sessions. Sound is off on purpose: the amplifiers have no speaker protection, and the safe routes and levels of Android's script are not ported |
| USB | serial and network gadget; the high-speed receive side cannot take long runs of 0xCC (see [docs/bring-up-log.md](docs/bring-up-log.md), "a packet the tablet cannot receive"): a PHY termination setting and dm-crypt on the block devices keep it out of the way, cause open |
| Bluetooth | BCM4356 over UART1 (hci_bcm, patch RAM from the stock blob); under Android the generic AIDL HAL on hci0's user channel: on, own address, scans. Pairing and profiles with audio not tried |
| Audio | card "cappu": MT8173 AFE, RT5659, two TFA9891. Speakers and built-in microphone work (measured with a tone and the microphone), under Android through the generic AIDL HAL; the amplifiers have no speaker protection, so their level is capped. Headphones not tried |
| Sleep | suspend-to-idle works and Android suspends by itself when told it may (`persist.vendor.cappu.sleep`); 172 mA asleep against about 370 mA awake with the panel off (15 minutes, 2026-11-26). Deep sleep through the SPM (2026-12-21) works on `cappu-rc7-next` and is its default: about 27 mA over 20 minutes of Android's own suspends, against 156 mA with suspend-to-idle in the same test. Under Ubuntu 3 of 3 `systemctl suspend` runs woke on the RTC alarm |
| USB host | works: the port changes role (xHCI, the charger's boost as VBUS, or the hub's own power), opt-in with `persist.vendor.cappu.usbhost=1`. Tried with a USB 2.0 hub that passes a charger's power through and a card reader with a 478 GiB exFAT card: found by itself after boot, mounted, battery charging meanwhile. Not tried: a bare stick or keyboard (the boost), unplugging while mounted |
| Sensors | BMI160 accelerometer and gyroscope, AK09916 compass and CM3232 light sensor through IIO; under Android an AIDL sensors HAL of the tablet's own, with AOSP's fusion sensors on top; under Ubuntu iio-sensor-proxy, with a mount-matrix entry of its own (`ubuntu/files/61-sensor-local.hwdb`) |
| Cameras | both work through new drivers: S5K3L8 (rear, up to 4208x3120) and S5K5E8 (front, 2592x1944) at 30 fps through the MT8173 sensor interface and CAMSV. Under Android through libcamera and its software ISP: preview, photos and video in the LineageOS camera app, slowly (preview about 15 fps in a dim room, recording 13 to 15 fps with the hardware encoder) |
| Video | the MT8173 hardware codecs with the VPU firmware of linux-firmware: H.264, VP9 and VP8 decode, bit-exact at the panel's 1536x2048 both ways, H.264 and VP9 up to 4K (VP8 frames wider than 1024 pixels that keep a segment map come out wrong: a firmware limit), H.264 and VP8 encode up to 1920x1088, the MDP scales and converts. Under Android as Codec2 components through v4l2_codec2, decoders offered at the panel's size, the screen recorder at 1088x1450; under Ubuntu the encoders and the MDP through GStreamer (a rebuilt gst-plugins-good), decoding at the V4L2 level only |
| Lights | panel brightness from Android, notification and battery LED (KTD2026), the light of the keys |
| Not yet | cpuidle; waking from deep sleep by the Power key or the cover (only the RTC alarm so far); headphones and Bluetooth pairing are untried; choosing a menu entry with the keys, and screen rotation under Ubuntu, have not been tried by a person; the boot menu does not stop the helper's 120 s dead-man timer, so after a key press an entry has to be started within about two minutes of power-on (read from the code, not seen on the tablet); deep sleep of LineageOS 19.1 on battery from the recovery slot is untried; sound under Ubuntu; WebView pages stay blank (most likely for lack of ashmem; the ashmem kernel and the vendor change that goes with it have not run on the tablet) |

## Where to start

| Document | What it covers |
|---|---|
| [docs/building.md](docs/building.md) | building the kernel and the boot images, flashing the boot and recovery slots, LK's limits, recovering from a bad kernel, the named kernel builds |
| [docs/multiboot.md](docs/multiboot.md) | the eMMC layout and the volume group `cappu`, the boot menu, moving between systems, the conversion, filling and managing volumes, backups, known limits |
| [docs/lineageos-24.md](docs/lineageos-24.md) | building LineageOS 24 and putting it on the volumes, its properties and switches, restarts and exits, known issues |
| [docs/ubuntu.md](docs/ubuntu.md) | the Ubuntu 26.04 root file system, `mesa-cappu`, GStreamer, the sessions, what is unfinished |
| [docs/board.md](docs/board.md) | where each board fact comes from, validation of the device tree, what the stock LK does with a kernel, prior art (Ryan Brue's Fire HD 10 port) |
| [docs/bring-up-log.md](docs/bring-up-log.md) | the dated notebook: findings in the order they were made |
| [docs/camera-drivers.md](docs/camera-drivers.md) | the reasoning behind each camera driver |
| [docs/camera-mt8173-registers.md](docs/camera-mt8173-registers.md) | the camera registers of the MT8173, as read from the stock libraries and as the hardware answered |
| [docs/audio-vendor-facts.md](docs/audio-vendor-facts.md) | what the vendor sources say about the audio hardware |
| [docs/panel-nt35523-sharp.md](docs/panel-nt35523-sharp.md) | the panel, as the vendor driver describes it |
| [docs/captures/README.md](docs/captures/README.md) | raw captures: I2C devices and display registers under the stock kernel, display registers as LK hands them over, GPU clock registers, a glmark2 run |
| [tools/README.md](tools/README.md) | every script in `tools/` |
| [userspace/tests/README.md](userspace/tests/README.md) | the test programs and how to build them |
| [android/source-patches/README](android/source-patches/README) | the changes to other projects of the LineageOS 24 tree, the six binaries this repository leaves out, the Google apps |
| [android/mesa-26.3-cappu/NOTES.txt](android/mesa-26.3-cappu/NOTES.txt) | the 16 Mesa commits: what each was for and what was measured |
| [android/device-xiaomi-cappu_ml/mt21c/README.md](android/device-xiaomi-cappu_ml/mt21c/README.md) | libmt21c, the CPU converter from MT21C to NV12, YV12 and I420 |
| [ubuntu/README.md](ubuntu/README.md) | index of `ubuntu/` |
| [lineageos-19.1/README.md](lineageos-19.1/README.md) | the 19.1 system in the recovery slot and its kernel patches |

## Moving between the systems

Since 2026-12-24 the boot menu is in the boot slot and LineageOS 19.1 in the recovery
slot. LK loads the recovery slot only for Volume Up held at power-on, the RTC's recovery
flag, or a "boot-recovery" message in the misc partition; everything else starts the boot
slot.

| From | Command | Lands in | Tried on the tablet |
|---|---|---|---|
| power-on | no key | the boot menu, then LineageOS 24 after 5 s | yes |
| power-on | Volume Up held | LineageOS 19.1 | yes |
| power-on | Volume Down held | LK's fastboot | no test recorded |
| switched off, charger in | the Power key on the charging screen | the boot menu | yes (power-off from LineageOS 24 with the cable in) |
| LineageOS 19.1 | a plain restart | the boot menu, then LineageOS 24 | yes |
| LineageOS 19.1 | `reboot recovery`, or Restart, Recovery in the power menu | LineageOS 19.1 | no; from the code |
| LineageOS 24 | `reboot recovery`, or Restart, Recovery in the power menu | LineageOS 19.1 | in the old layout |
| LineageOS 24 | a plain restart, or a panic or watchdog reset once Android is up | the boot menu, then LineageOS 24 | before the menu existed |
| LineageOS 24 | `reboot bootloader` | LK's fastboot | before the menu existed |
| Ubuntu | `systemctl reboot` | the boot menu, then its default | in the old layout |
| Ubuntu | `cappu-boot reboot [ENTRY]`, or a panic or watchdog reset once `multi-user.target` is reached | the boot menu, then its default (or ENTRY) | no; from the code |
| Ubuntu | `systemctl reboot recovery` | LineageOS 19.1 | no; from the code |
| the boot menu | volume keys to an entry, then the Power key | that entry | not by a person |
| the boot menu | the entry "LineageOS 19.1 (restart)" | LineageOS 19.1 | only in the QEMU rehearsal |
| the rescue shell | `/bin/cappu-helper restartto recovery` | LineageOS 19.1 | in the old layout |
| the rescue shell | `/bin/cappu-helper restartto bootloader` | LK's fastboot | no |
| LK's fastboot | `fastboot reboot` | the boot menu | no; from the layout |
| LK's fastboot | `fastboot oem reboot-recovery` | LineageOS 19.1 | no; from the layout |

"In the old layout" means with the menu in the recovery slot and 19.1 in the boot slot
(2026-12-20 to 2026-12-24), where the same command reached the same system. "Before the
menu existed" means in the image-file mode, when the recovery slot started LineageOS 24
directly. Restart, Recovery in the power menu needs Advanced restart
(`settings put --lineage secure advanced_reboot 1`). On the tablet the LineageOS 24,
Linux and rescue entries have run only as the default of their image. The details are in
[docs/multiboot.md](docs/multiboot.md).

## Layout

| Path | What |
|------|------|
| `mt8176-xiaomi-cappu.dts` | working copy of the board device tree; `cappu-rc7-next` has the same file but for one comment. `cappu-mainline` and `cappu-rc7` lack the deep-sleep nodes at the end (the `mcucfg` syscon and `spm-suspend`) and their driver |
| `cappu-spike.config` | kernel config fragment on top of the arm64 defconfig: the board and the bring-up aids |
| `cappu-trim.config` | takes out what a Mi Pad 3 cannot use (other SoC families, PCI, SCSI, ...), to stay under LK's 28 MB |
| `cappu-android.config` | what Android needs: Rust binder, dma-heaps, f2fs, zram, the netfilter set of AOSP's base fragment, userfaultfd, tracepoints for BPF; ashmem, which only `cappu-ashmem` has |
| `cappu-camera.config`, `cappu-sensors.config`, `cappu-vcodec.config` | one fragment each for the cameras, the IIO sensors and the video codecs |
| `cappu-sleep.config` | the debug options used for the work on suspend, and the SPM deep-sleep driver (`CONFIG_MTK_SPM_SUSPEND`, `cappu-rc7-next` only; a build of `cappu-mainline` reports it as NOT APPLIED) |
| `cappu-kexec.config`, `cappu-target.config` | the boot menu's kernel (kexec on) and the kernels it starts (command line from the boot entry), see `docs/multiboot.md` |
| `docs/` | the longer documents (see "Where to start"); `captures/` has the raw captures |
| `tools/` | build, pack and test-loop scripts; `cappu-helper.c`, the init of the boot image with the boot menu; `mkandroid-bootimg.sh`, which packs the multi-boot image; the helper's configurations (`android-boot-*.conf`); `multiboot/`, the backup of 19.1's data, the storage conversion, the filling of volumes, the static LVM and e2fsprogs build, the LVM configurations used on the tablet and the QEMU rehearsal; `hw-tests/`, the scripts of the hardware tests |
| `android/` | the LineageOS 24 device tree (`device-xiaomi-cappu_ml/`), the changes to other projects of the Android tree (`source-patches/`), the Mesa series both systems use (`mesa-26.3-cappu/`) with its Android recipe (`mesa-26.3-BUILD-NOTES.txt`, `mesa-android-aarch64.cross`), and three fixes Mesa main needs on the GX6250 (`mesa-main-gx6250/`). `mesa-BUILD-NOTES.txt` and `mesa-pvr-android.patch` are the earlier 26.1.6, kept for the record |
| `ubuntu/` | the Ubuntu 26.04 root file system (`build-rootfs.sh`), the `mesa-cappu` package (`build-sysroot.sh`, `build-mesa.sh`, `mesa-aarch64-ubuntu.cross`), dEQP-VK (`build-deqp.sh`), the rotation entry for iio-sensor-proxy (`files/`) and the rebuilt gst-plugins-good (`gst-plugins-good/`) |
| `lineageos-19.1/` | the 19.1 system in the recovery slot: three upstream f_fs fixes cherry-picked onto its 3.18 kernel and the patch that boots it from the recovery slot as a normal boot (`kernel/`), the build of that kernel (`build19.sh`) and the repacking of a 19.1 boot image around it (`mkboot19.sh`) |
| `userspace/` | scripts that assemble the Vulkan userspace of the boot image from Alpine packages, and the test programs (`tests/`): triangles, Vulkan image layouts, video decode and encode at the V4L2 and the Android level, camera capture, ashmem, colour, and the Mesa measurements behind `android/mesa-26.3-cappu/NOTES.txt` (`tests/gpu-bench/`) |
| `canary/` | bare-metal payloads used to find out what LK does before any kernel ran |
| `LICENSE` | the Apache License 2.0 |

The scripts carry the paths of the machine they were written on (`/mnt/aosp/...`,
`/ssd/...`); treat them as a record of the method rather than as something to run
unchanged. They take the tablet's serial number from `ANDROID_SERIAL`, which several of
them read from `tools/local.env` (not tracked).

## Licence

Apache License 2.0 (`LICENSE`) for everything here that does not say otherwise: the
notes, the scripts in `tools/`, `ubuntu/`, `userspace/` and `lineageos-19.1/`, the config
fragments and the Android device tree in `android/device-xiaomi-cappu_ml/`. What says
otherwise:

- `mt8176-xiaomi-cappu.dts` and `tools/cappu-helper.c` are GPL-2.0-only, and the C
  programs in `userspace/tests/camera/` GPL-2.0 (their SPDX lines; `GPL-2.0` is the
  older identifier of GPL-2.0-only);
- the patches in `lineageos-19.1/kernel/` are under the licences of the files they change:
  0001 to 0003 are upstream Linux commits, GPL version 2 or later for `f_fs.c`, GPL
  version 2 for `u_fs.h`; 0004 changes MediaTek's `mt_boot_common.c`, GPL version 2;
- `android/device-xiaomi-cappu_ml/mt21c/` is a port of BSD-licensed code from Chromium
  and ChromiumOS and stays under those terms (its `LICENSE`, `NOTICE` and `UPSTREAM`);
- `android/device-xiaomi-cappu_ml/camera/camera_hal.yaml` is CC0-1.0 (its SPDX line);
- `android/device-xiaomi-cappu_ml/firmware/LICENCE.mediatek` is the licence of the VPU
  firmware, which is not in this repository (`WHENCE.mt8173-vpu` names it);
- the patches and diffs under `android/` and `ubuntu/gst-plugins-good/patches/`, and
  `userspace/tests/gpu-bench/EXPERIMENT-opaque-classification.diff`, are changes to
  other projects (Mesa, libcamera, v4l2_codec2, minigbm, drm_hwcomposer, libyaml, vold,
  LineageOS's hardware interfaces, frameworks/base, GStreamer), each under the licence
  of the project it changes; the four files that the libcamera diff adds (three
  `Android.bp` files and `soong/config.h`) carry CC0-1.0 SPDX lines.

## Sections cited from elsewhere

Until 2026-12-21 the dated notebook was the second half of this README; it is now
[docs/bring-up-log.md](docs/bring-up-log.md), with its section titles unchanged. Texts
written before the move cite these titles as being "in the README": the board DTS and
`cappu_spike.config` in the published commits of all four `t-chamb/linux` branches,
`mt8176-xiaomi-cappu.dts` and `cappu-spike.config` here, and the other files below as
published up to commit 0c14f5d (they now name docs/bring-up-log.md).

| Title | Where it is now | Cited by |
|---|---|---|
| "a packet the tablet cannot receive" | a paragraph in ["LineageOS 24 with the framework"](docs/bring-up-log.md#lineageos-24-with-the-framework-2026-11-23-from-0120) | the board DTS, here and on the kernel branches |
| "A compositor waiting for ever" | [its section](docs/bring-up-log.md#a-compositor-waiting-for-ever-2026-11-24) | `cappu-spike.config`, `cappu_spike.config` on the kernel branches, `android/mesa-BUILD-NOTES.txt` |
| "Hardware video" | [its section](docs/bring-up-log.md#hardware-video-the-vpu-the-decoder-the-encoders-the-mdp-2026-11-27-to-2026-11-28) | `android/source-patches/README`, the device tree (`full.mk`, `codec2/media_codecs_v4l2_c2.xml`) |
| "Video at the panel's size" | [its section](docs/bring-up-log.md#video-at-the-panels-size-2026-12-21) | the device tree (`codec2/media_codecs_v4l2_c2.xml`), `ubuntu/gst-plugins-good/README.md`, `userspace/tests/README.md` |
| "Cameras" | [its section](docs/bring-up-log.md#cameras-2026-11-26-to-2026-11-27) | `android/source-patches/README` |
| "The rest of the hardware" | [its section](docs/bring-up-log.md#the-rest-of-the-hardware-2026-11-26-afternoon) | `tools/hw-tests/audio-test.sh`, `tools/hw-tests/sleep-test.sh` |
| "Deep sleep" | [its section](docs/bring-up-log.md#deep-sleep-2026-12-21) | `tools/hw-tests/sleep-test.sh` |
| "USB power in the spike" | [its section](docs/bring-up-log.md#usb-power-in-the-spike-solved-2026-11-22) | [docs/audio-vendor-facts.md](docs/audio-vendor-facts.md) |
| "Audio policy" | an item in ["LineageOS 24 with the framework"](docs/bring-up-log.md#lineageos-24-with-the-framework-2026-11-23-from-0120) | [docs/audio-vendor-facts.md](docs/audio-vendor-facts.md) |
| no title ("see the README", on the GPU page fault of 2026-11-26) | ["Mesa 26.3.1"](docs/bring-up-log.md#mesa-2631-2026-11-25) | `android/mesa-26.3-BUILD-NOTES.txt` |
| no title ("see README", on LK's `boot_linux_fdt`) | [docs/board.md](docs/board.md#what-the-stock-lk-does-with-the-kernel-reverse-engineered), "What the stock LK does with the kernel" | `tools/mkspike-bootimg.sh` |

## Credits

- Ryan Brue: the Fire HD 10 (suez, MT8173) port this one started from
  ([docs/board.md](docs/board.md), "Prior art"); his commits on the kernel branches (the
  power-up of the CPUs, the GPU driver and its clock, the USB gadget, pinctrl); the H.264
  access unit handling of the video decoder, which his tree had first; and the SPM
  deep-sleep driver.
- Neur-alx: Nura, and the MT8176 form of the SPM deep-sleep driver that
  `cappu-rc7-next` carries.
- libmt21c is a port of Chromium's MT21 decompressor, and its tests link the reference
  converter of ChromiumOS drm-tests (its README names the sources).
- The patches 0001 to 0003 in `lineageos-19.1/kernel/` are upstream Linux commits and
  keep their authors.
