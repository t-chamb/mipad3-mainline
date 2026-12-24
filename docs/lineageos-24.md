# LineageOS 24

LineageOS 24 (Android 17) on the mainline kernel: what runs, how it is built, how it gets
onto the tablet, the tablet's own properties and switches, where restarts and exits land,
and what is not done. How each part came about is in [bring-up-log.md](bring-up-log.md),
from "Android userspace: first steps" on. The eMMC layout and the boot menu are in
[multiboot.md](multiboot.md), the kernel and the boot image in [building.md](building.md).

## What runs

LineageOS 24 is android-17.0.0_r1 with LineageOS's manifest branch `lineage-24.0`. It is
built from a device tree of the tablet's own, `device/xiaomi/cappu_ml`; the copy here is
[../android/device-xiaomi-cappu_ml/](../android/device-xiaomi-cappu_ml/). The tree was
modelled on AOSP's `device/linaro/dragonboard`, the reference device for Android on a
mainline kernel. It has two products:

| Product | Lunch target | What |
|---|---|---|
| `lineage_cappu_ml` | `lineage_cappu_ml-cp2a-userdebug` | the system in use: LineageOS with the framework (`common_full_tablet_wifionly`), Google apps when their tree is there |
| `cappu_ml_mini` | `cappu_ml_mini-cp2a-userdebug` | init, the service managers, logd, adbd, vold and a shell, no framework; it was used to get the boot path right |

Both write to `out/target/product/cappu_ml`, so building one replaces the images of the
other.

It is a bring-up build, and these settings are deliberate:

- userdebug, and adb without the authorisation dialog (`WITH_ADB_INSECURE := true` in
  `lineage_cappu_ml.mk`);
- SELinux permissive: `androidboot.selinux=permissive` is on the kernel's built-in command
  line (`cappu-spike.config`);
- no verified boot, no A/B, no super partition (`BoardConfig.mk`);
- no kernel in the tree (`TARGET_NO_KERNEL`): the kernel is `github.com/t-chamb/linux`
  (since 2026-12-24 the tablet runs `cappu-rc7-perf2` as
  `7.4.0-rc7-cappu-00134-gf3f84e86b395`, which is `cappu-rc7-next` plus two commits; five of
  the top seven commits of `cappu-rc7-next` are from 2026-12-22, "Interface speed" below),
  and the boot image is packed outside the tree.

Rendering is on the GPU by default: OpenGL ES through zink on Mesa's PowerVR Vulkan driver.
Mesa is `github.com/t-chamb/mesa`, branch `cappu-26.3.3` (Mesa 26.3.3 plus 27 commits, head
53ed71b). The vendor volume on the tablet has carried libraries built from that head since
2026-12-23, and the system reports "OpenGL ES 3.1 Mesa 26.3.3 (git-53ed71bfe1)".
`persist.vendor.cappu.gfx=sw` and a restart switch to ANGLE on SwiftShader, at about half
the speed ("Properties and switches" below).

The parts of the device tree that are the tablet's own:

| Path in the device tree | What |
|---|---|
| `init.cappu.rc` | mounts, the properties below, the services `cappu-btaddr`, `vendor.cappu-venc-probe` and `vendor.cappu-audio-setup`, the camera provider with libcamera's log in logcat |
| `fstab.cappu` | `/dev/block/dm-0` to `dm-4` (system, vendor, data, metadata, misc), zram swap, USB sticks for vold |
| `health/` | a health HAL: AOSP's default service with one change, Critical becomes Low and Dead becomes Good while the level is above 0 |
| `sensors/` | an AIDL sensors HAL that polls the IIO devices through sysfs, with gyroscope and magnetometer calibration |
| `btaddr/` | `cappu-btaddr`: writes the tablet's own Bluetooth address to the controller |
| `codec2/` | the hardware codec lists and performance points, `cappu-venc-probe`, the seccomp policy of the Codec2 service |
| `mt21c/` | `libmt21c`, the CPU converter from MediaTek's MT21C frame format (its own `README.md`) |
| `audio/` | the audio policy and `cappu-audio-setup.sh`, the mixer setup of the sound card |
| `camera/` | `camera_hal.yaml` for libcamera's Android HAL, the media profiles |
| `overlay-*/` | Ethernet kept off the gadget's `usb0`, the automatic brightness curve, automatic rotation on by default, the notification light, LineageOS's light capabilities, no wallpaper zoom, smaller task snapshots, Wi-Fi verbose logging only when chosen in Developer options |
| `mesa-prebuilt/`, `firmware/` | module definitions for the Mesa libraries and the VPU firmware, which this repository does not carry |
| `sepolicy/` | the policy for the tablet's own services and devices |

What works under LineageOS 24, with the section of [bring-up-log.md](bring-up-log.md)
that has the details:

| Area | Under LineageOS 24 | Log section |
|---|---|---|
| Display and GPU | 1536x2048, brightness from Android; zink on the PowerVR driver, OpenGL ES 3.1 | "The GPU under Android", "Mesa 26.3.1" |
| Touch and keys | FT5426 multi-touch; the three keys below the panel (Recents, Home, Back) as hardware keys with LineageOS's key settings, and their light; power and volume keys (all checked by a person) | "Keys, their light, and Wi-Fi under Android", "The keys, and the Ubuntu desktop by default" |
| Wi-Fi | BCM4356 through wificond and wpa_supplicant, no Wi-Fi HAL; both bands | the same |
| Bluetooth | the generic AIDL HAL on hci0's user channel; on, own address, scans | "The rest of the hardware" |
| Audio | the generic AIDL HAL; the speakers play (opt-in), the built-in microphone records at the card level | the same |
| Sensors | six sensors and AOSP's fusion sensors on top | "Sensors" |
| Cameras | both, through libcamera and its software ISP, in the LineageOS camera app | "Cameras" |
| Video | H.264, VP9 and VP8 decoders and H.264 and VP8 encoders as Codec2 components | "Hardware video: the VPU, the decoder, the encoders, the MDP", "Video at the panel's size" |
| Lights | notification and battery light (KTD2026) through LineageOS's light HAL | "Brightness and lights" |
| Battery | the health HAL above keeps a battery that sags under load from shutting Android down | "Shared memory (ashmem), lost compute stores, and a battery that shut Android down" |
| USB host | opt-in with `persist.vendor.cappu.usbhost=1` | "The rest of the hardware" |
| Sleep | Android suspends by itself when `persist.vendor.cappu.sleep` is 1; deep sleep through the SPM on `cappu-rc7-next` | "Deep sleep" |

### Interface speed

Until 2026-12-22 every frame of the app drawer, the notification shade and recents was
composed on the GPU, and those animations ran at 14 to 18 frames per second. The changes of
that day:

| Where | Change | What it was for |
|---|---|---|
| kernel | drm/mediatek: lower the minimum framebuffer size to 1x1 on the MT8173 | the driver refused every buffer under 64 pixels wide or high, among them the status bar (1536x56) and the caption handle (200x56). drm_hwcomposer composes one contiguous range of layers on the GPU, so with the status bar there and the scaled wallpaper below it, every layer in between went to the GPU as well |
| kernel | drm/mediatek: ovl: premultiplied blending on the MT8173 | the overlay blended Android's premultiplied layers as coverage, applying alpha twice: glyph edges, shadows and scrims on overlay planes came out too dark |
| kernel | drm/mediatek: ovl: use the top byte of the plane alpha | a layer fading at 50 % got a constant alpha of 0 and vanished |
| kernel | cgroup/v1: let CAP_SYS_NICE move tasks between cgroups | system_server could not move apps between the cpu, cpuset and blkio groups ("AddTidToCgroup failed"), so the launcher and System UI stayed out of top-app and its CPU floor |
| kernel | arm64: configs: cappu: writeback throttling, blkio priority class | a burst of writes cannot take every request of the eMMC's single queue from the reads an app waits for; init.rc's `blkio.prio.class` writes work |
| drm_hwcomposer | the cursor plane as a fourth overlay plane (`ro.vendor.hwc.drm.cursor_plane_as_overlay`) | mediatek-drm offers the overlay's fourth layer as a cursor plane, which drm_hwcomposer kept for a cursor |
| device tree | `vendor.hwc.drm.scale_with_gpu=1` | the OVL has no scaler, so mediatek-drm refuses a scaled layer (-ERANGE), and drm_hwcomposer then composed the whole frame on the GPU. The wallpaper is scaled (a 1920x1920 crop at 1536x2048); now it alone goes to SurfaceFlinger's client target |
| device tree | `config_wallpaperMaxScale` 1 | the wallpaper zoomed while the shade, the drawer or recents opened, so that client target changed at every frame of those animations, about 20 ms of GPU each; without the zoom it is reused |
| device tree | `config_highResTaskSnapshotScale` 0.6, `config_lowResTaskSnapshotScale` 0.3 | SurfaceFlinger takes the recents thumbnails on the GPU during the home and recents transitions, and a full-size one costs about a frame's composition |
| device tree | `debug.sf.use_phase_offsets_as_durations`, `debug.sf.late.sf.duration` 10.5 ms, `debug.sf.late.app.duration` 21.8 ms | with the legacy phase offsets SurfaceFlinger woke 1.1 ms after each vblank and held its latch for 15.2 ms; an app frame finishing just after that waited a refresh, which gave fast flings in Settings a 2-1-1 cadence (about 45 fps; the slower swipes of the table below were not affected) |
| device tree | background apps on the A53s (`/dev/cpuset/background` and `restricted` 0-1,4-5) | init.rc gives every cpuset all six cores and leaves the split to the device; the app in front runs on the two A72s |
| device tree | ART heap sizes for 4 GB (`phone-xhdpi-4096-dalvik-heap.mk`) | the 2 GB presets keep only 512 KB free after a collection, so an app collected about twice as often, on the cores its UI and render threads use |
| Mesa | 0017 to 0021 | submissions chained by default, load op shaders kept, the texture sample fix from Mesa's main branch, shorter sample vectors ([NOTES.txt](../android/mesa-26.3-cappu/NOTES.txt)) |

The kernel commits are the top five of `cappu-rc7-next` (d6d4b362499f). The tablet reports
g86cba18691a4: the same tree, built before the message of the last commit was reworded. The
device tree's lines carry the reasons and the measurements as comments
(`graphics-common.mk`, `full.mk`, `init.cappu.rc`, `overlay-frameworks/`).

Frames per second while the animation runs, medians of three rounds of
[tools/los24-uibench.sh](../tools/los24-uibench.sh):

| Animation | Before | Kernel, composer and device tree | And Mesa 0017 to 0021 | Fewer layers, Mesa 0022 and 0023 |
|---|---|---|---|---|
| Settings list scroll | 62.1 | 62.1 | 61.2 | 62.5 |
| app drawer, open and close | 17.8 | 37.0 | 37.5 | 51.7 |
| notification shade, pull and close | 13.9 | 35.7 | 38.7 | 40.8 |
| recents, open and close | 17.3 | 28.2 | 28.0 | 36.6 |

The last column is the images on the volumes since 2026-12-23 (bring-up-log.md, "Fewer
offscreen layers, and less work per pixel").

Recents run on its own, five rounds, gave 37.7 with the middle column's state, and 27.9
with the last column's after a one-hour soak had left 16 tasks in it; whether the
difference is the content of recents or Mesa 0017 to 0021 was not settled (run in the
full bench, the same way both times, the two give 28.2 and 28.0). Cold starts did not
change. What limits the three animations is still the GPU (Known issues).

## Building

### The tree and the device tree

    repo init -u https://github.com/LineageOS/android.git -b lineage-24.0
    repo sync

`android/device-xiaomi-cappu_ml/` goes to `device/xiaomi/cappu_ml/`. It carries its own
`LICENSE` because it is copied on its own.

### Changes to other projects

[../android/source-patches/README](../android/source-patches/README) lists them. In
short:

| File in `android/source-patches/` | Project | Against | Apply with | What |
|---|---|---|---|---|
| `external-v4l2_codec2/` | `external/v4l2_codec2` | 6685af1c6546 | `git am` | 23 patches: the MT8173 decoder and encoders as Codec2 components |
| `hardware-libcamera.diff` | `hardware/libcamera` | 7ae183f58d7c (v0.8.0-63) | `git apply` | libcamera is not a project of the tree: upstream libcamera is cloned to `hardware/libcamera`, then this diff of 44 commits (`hardware-libcamera.commits` lists them) |
| `external-minigbm.diff` | `external/minigbm` | ce79bbee67b3 | `git apply` | DRM master given up after the open, buffers for the encoders and the camera, a colour info query that fails for an unregistered handle |
| `external-drm_hwcomposer.diff` | `external/drm_hwcomposer` | 87daba89b05f | `git apply` | the backlight's scale from `ro.vendor.hwc.drm.backlight_scale`, 1 as the lowest brightness; the cursor plane as a fourth overlay plane (`ro.vendor.hwc.drm.cursor_plane_as_overlay`), with unit tests |
| `hardware-lineage-interfaces.diff` | `hardware/lineage/interfaces` | 4f6225db0d3c | `git apply` | the camera provider ignores SIGPIPE; the light HAL sets the brightness before the timer trigger |
| `external-libyaml.diff` | `external/libyaml` | 318d5470782b | `git apply` | visible to `hardware/libcamera` |
| `system-vold-fsck-timeout.diff` | `system/vold` | 11d8982f824d | `git apply` | 300 s for the check of an untrusted volume, 45 s in AOSP |
| `frameworks-base-screenrecord-size.diff` | `frameworks/base` | c467c3641187 | `git apply` | SystemUI's screen recorder takes a size both the decoder and the encoder support |
| `frameworks-base-render.diff` | `frameworks/base` | 7401fed96 (after the diff above) | `git apply` | overscroll glows instead of stretching where `config_edgeEffectStretch` is false (set so in the device tree's overlay); Quick Settings and the shade header fade without an offscreen layer |
| `packages-apps-Launcher3-render.diff` | `packages/apps/Launcher3` | 0f245c5423ac | `git apply` | the hotseat and the page indicator fade without an offscreen layer |

The plain diffs apply in the project's directory. The screen-recorder change is one commit
on a local branch of `frameworks/base`, published as this diff; it changes the system image,
not vendor ([bring-up-log.md](bring-up-log.md), "Video at the panel's size").

### Files this repository leaves out

Six binaries. The build fails without them, because they are the sources of modules in
`mesa-prebuilt/Android.bp` and `firmware/Android.bp`.

Mesa: build `github.com/t-chamb/mesa`, branch `cappu-26.3.3`, or Mesa 26.3.3 (fdf425f) with
the same twenty-five commits from [../android/mesa-26.3-cappu/](../android/mesa-26.3-cappu/),
as [../android/mesa-26.3-BUILD-NOTES.txt](../android/mesa-26.3-BUILD-NOTES.txt) says: host
tools first (its step 1), then the cross build with `android/mesa-android-aarch64.cross`
for API level 37 (step 2). The tree's own `external/mesa3d` is generated for gfxstream only.
Four of the results go into `device/xiaomi/cappu_ml/mesa-prebuilt/lib64/` under new names:

| Mesa's output | Name in `mesa-prebuilt/lib64/` |
|---|---|
| `libvulkan_powervr_mesa.so` | `vulkan.powervr.so` |
| `libgallium_dri.so` | `libgallium_dri.so` |
| `libEGL.so` | `libEGL_mesa.so` |
| `libGLESv2.so` | `libGLESv2_mesa.so` |

Since 2026-12-22 the libraries on the tablet are built from all twenty-one commits (item 6
of the build notes). `android/mesa-BUILD-NOTES.txt` and `android/mesa-pvr-android.patch` are
the earlier 26.1.6, kept for the record.

VPU firmware: `vpu_d.bin` and `vpu_p.bin` from `mediatek/mt8173/` of linux-firmware
(version string 1.2.0; the device tree names release 20260319), uncompressed, into
`device/xiaomi/cappu_ml/firmware/mediatek/mt8173/`. Their licence is
`firmware/LICENCE.mediatek`.

### Google apps

MindTheGapps for Android 17: `gitlab.com/MindTheGapps/vendor_gapps`, branch `cinnamonbun`,
cloned unchanged to `vendor/gapps`. `lineage_cappu_ml.mk` inherits
`vendor/gapps/arm64/arm64-vendor.mk` when that file is there; `WITH_GMS=false` builds
without. Play services come as an APEX (`com.google.android.gmssystem`), the Play Store and
the setup wizard as privileged apps.

### The build

    source build/envsetup.sh
    lunch lineage_cappu_ml-cp2a-userdebug
    export LINEAGE_BUILD=cappu_ml
    m

Two things the tree needs:

- `out` inside the source tree (a symlink is fine). Siso, which runs in place of ninja in
  Android 17, takes its configuration directory relative to the source tree, and with
  `OUT_DIR` outside it fails with "failed to load @config//main.star".
- `LINEAGE_BUILD` in the environment after `lunch`. With it `build/make/core/config.mk`
  includes `vendor/lineage/config/BoardConfigLineage.mk`, which defines the Soong variables
  of LineageOS's own modules.

[../tools/los24-build.sh](../tools/los24-build.sh) runs the same commands inside a systemd
user scope with a memory limit (56G, no swap) at the lowest priority, because the build
host runs other services:

    usage: los24-build.sh [-j N] TARGET...      env: LUNCH (default lineage_cappu_ml-cp2a-userdebug)

It runs 12 jobs unless told otherwise; its comment asks for `-j 4` when the Java modules
rebuild (Siso alone held 16.5 GB, and each job slot can be two JVMs of 3 to 7 GB). It has
the tree's path on the machine it was written on (`/mnt/aosp/lineage-24.0`).

What the tablet takes from the build: `system.img` and `vendor.img` for the volumes, and
`ramdisk.img` for the boot image. The build's images are sparse Android images; the volumes
take raw ones (`tools/android-install-local.sh` shows the `simg2img` step). The build's
`userdata.img` is not used.

## Putting it on the tablet

Since 2026-12-20 LineageOS 24 runs from five logical volumes of the LVM volume group
`cappu` on GPT entry 27 (partition name `lvm`), beside LineageOS 19.1 and Ubuntu.
[multiboot.md](multiboot.md) has the layout, the conversion that made it, and the
procedures for filling and managing the volumes. This section says what LineageOS 24 needs
from them.

### The volumes

| Volume | Size | Activated | Device | fstab mount point | Content |
|---|---|---|---|---|---|
| `los24_system` | 6144 MiB | read-only | dm-0 | `/system` | `system.img` of the build, raw |
| `los24_vendor` | 1024 MiB | read-only | dm-1 | `/vendor` | `vendor.img` of the build, raw |
| `los24_data` | 16384 MiB | read-write | dm-2 | `/data` | ext4, `formattable` in the fstab |
| `los24_metadata` | 64 MiB | read-write | dm-3 | `/metadata` | ext4, `formattable` in the fstab |
| `los24_misc` | 4 MiB | read-write | dm-4 | `/misc` | messages of Android's init to the bootloader |

System and vendor are the sizes `BoardConfig.mk` gives their images. The order is fixed:
the helper in the boot image activates the volumes in the order of the `volume` lines of
its configuration (`tools/android-boot-lvm.conf`). The first has to become dm-0, the second
dm-1 and so on, because `fstab.cappu` names dm-0 to dm-4; when one does not, the helper
gives up the boot and serves the rescue shell.

`los24_misc` stands in for the misc partition. Android's init writes a message for the
bootloader to `/misc` before a `reboot recovery`, and gives the restart up when it cannot.
LK must never see such a message on the real misc partition: it would start the recovery
slot (LineageOS 19.1 since 2026-12-24) for ever, before it even looks at the keys.

On the tablet all five were written on 2026-12-20 from LineageOS 19.1 over adb, from
copies of the earlier install's image files (19.1's `/data/los24`) taken with the backup
before the conversion, with `tools/multiboot/multiboot-fill.sh`:

    usage: [PIECE=64] multiboot-fill.sh MAPFILE VOLUME IMAGE      IMAGE: a raw image

It runs on the host, needs root adb on 19.1, and re-enumerates the USB device through sudo
when adb hangs. Every run has to end with `FILL-OK VOLUME SHA256`. System and vendor were
written again on 2026-12-21 the same way, after their contents had been compared with
`tools/multiboot/vendor-manifest.py`. The procedure is in [multiboot.md](multiboot.md).

Not tried in this layout: a first start from empty data and metadata volumes. Before
`formattable` was in the fstab, an empty metadata image made system_server loop on
"Invalid feature flag" ([bring-up-log.md](bring-up-log.md), "Standalone: LineageOS 24 from
the tablet's own storage").

### The boot image

The boot slot holds the multi-boot image (since 2026-12-24; until then it was in the
recovery slot, which now holds LineageOS 19.1: [multiboot.md](multiboot.md), "The two
slots"): the kernel, the `ramdisk.img` of the LineageOS 24 build with `cappu-helper` in
front of it as `/init` (Android's init is kept as `/init.real`), a configuration as
`/android-boot.conf`, and static builds of lvm and the e2fsprogs tools.
`tools/mkandroid-bootimg.sh` packs it, and `tools/swap-kernel-bootimg.sh` puts another
kernel under an existing ramdisk:

    usage: [CONF=FILE] [IMG=NAME] [TOOLS=DIR] mkandroid-bootimg.sh [RAMDISK]
    usage: [S=TREE] [O=BUILDDIR] [DTS=FILE] swap-kernel-bootimg.sh DONOR.img NEW.img

The fstab and Android's first-stage init are in the ramdisk (`device.mk` copies
`fstab.cappu` there), so a change to either needs a new boot image, not only new volumes
(with the loader, a new initrd for the `los24` entry; see below).
Building the kernel, packing the image and writing it to the boot slot are in
[building.md](building.md).

Three configurations differ only in the default entry of the boot menu (the `menu` line):
`tools/android-boot-lvm.conf` (LineageOS 24), `tools/android-boot-lvm-linux.conf` (Linux)
and `tools/android-boot-rescue.conf` (the rescue shell). Their images start LineageOS 24 on
the image's own kernel. The tablet's image since 2026-12-24, `boot-loader2.img`, is made
from `tools/android-boot-lvm-loader.conf`, which is `android-boot-lvm.conf` plus
`loader boot`: the menu starts LineageOS 24 from its boot entry `los24` on the volume
`cappu/boot` with kexec, on the same kernel as Ubuntu's
(`7.4.0-rc7-cappu-00134-gf3f84e86b395`, built with `cappu-target.config`) and an initrd of
the same ramdisk with `tools/android-boot-lvm-direct.conf`, which has no menu.
`tools/multiboot/install-boot-entry.sh` puts the entry there. The built-in entry stands in
when the volume has none ([multiboot.md](multiboot.md), "Boot entries and kexec").

The earlier ways of starting LineageOS 24, images served by a host over USB
(`tools/android-host.sh` with `tools/android-boot.conf`) and image files in 19.1's
`/data/los24` (`tools/android-boot-local.conf`, `tools/android-install-local.sh`), are
still in the helper. The tablet no longer uses them, and `/data/los24` was deleted in the
conversion, so boot images of the image-file mode find nothing to start.

### The first start

A power-on without a key, or a plain restart from LineageOS 19.1 or Ubuntu, starts the
boot slot. The helper draws the boot menu on the panel and starts LineageOS 24 after 5 s
without a key: it brings up the USB network gadget, activates the five volumes (system and
vendor read-only), and hands over to Android's first-stage init. Checked on 2026-12-20
after the conversion, then with the menu in the recovery slot and reached by `reboot
recovery` from 19.1: dm-0 to dm-4 mounted as above, Wi-Fi, both cameras, six sensors and
the GPU working. Checked on 2026-12-24 after the slot swap: a cold power-on without a key,
and a plain restart from 19.1, reached LineageOS 24 through the menu.

The notes have times from the earlier layouts only: 98 s to the setup wizard when it first
ran from the eMMC (2026-11-23), 134 s to Google's setup wizard at the first start with
Google apps and a fresh data image (2026-11-24), and 75 to 100 s to the home screen in the
status of 2026-11-29. No time is written down for the LVM layout.

### adb and the serial shell

adbd listens on TCP port 5555 (`service.adb.tcp.port`), not on USB: the USB gadget belongs
to the helper, and `init.cappu.rc` keeps Android's configfs handling off
(`sys.usb.configfs 0`). The gadget carries a serial port and a network link. The tablet is
10.77.0.2/24 on it, the host 10.77.0.1, with the made-up MAC addresses 02:77:00:00:00:02
(tablet) and 02:77:00:00:00:01 (host); the `ip` and `mac` lines of the helper's
configuration set them.

On the host the interface needs its address and has to be kept from NetworkManager, which
otherwise takes it back after every resume. `tools/link-up.sh` does both (it needs sudo and
looks for the host-side MAC address above). Then:

    adb connect 10.77.0.2:5555

adbd asks for no authorisation and answers on every network the tablet is on, Wi-Fi
included. `adb root` is behind a developer setting in LineageOS; from the serial shell,
`setprop service.adb.root 1; setprop ctl.restart adbd` does it.

The serial shell is the helper's own, on the gadget's serial port (`ttyGS0`). The host sees
a `/dev/ttyACM*` with USB vendor 0525. `tools/spike-shell.py` talks to it, as root for the
tty:

    usage: spike-shell.py [--wait SEC] [--save DIR] [--timeout SEC] [--upload FILE TARGET] [CMD...]

Under Android the shell runs each command in the root of Android's init, so it sees
Android's file systems. It is the way in when adb is not up. Once Android has the tablet,
the helper's restart timers are off; the hardware watchdog stays armed. The shell is
toybox sh, which has traps of its own ([bring-up-log.md](bring-up-log.md), "A shell that
cannot be killed").

## Properties and switches

The tablet's own properties. Each was checked against the device tree's sources; set them
with `setprop`, for example `adb shell setprop persist.vendor.cappu.audio.speaker 0`.

| Property | Values | Default | What it does | Set or read in |
|---|---|---|---|---|
| `persist.vendor.cappu.gfx` | `sw`, anything else | unset: the GPU | `sw`: from the next start, ANGLE on SwiftShader (`ro.hardware.egl` angle, `ro.hardware.vulkan` pastel, `ro.opengles.version` 196608), and the hardware decoders write YV12. Otherwise Mesa: zink on the PowerVR Vulkan driver, `ro.opengles.version` 196609 (OpenGL ES 3.1), NV12. Takes effect at a restart. | `init.cappu.rc` (`zygote-start`, `early-boot`); `graphics-render.mk` |
| `ro.vendor.cappu.gfx` | `gpu`, `sw` | set at every start | which of the two stacks this start uses; a report, not a switch | `init.cappu.rc` |
| `persist.vendor.cappu.sleep` | `1`, `0` | unset, the same as `0` | `1`: once `sys.boot_completed` is 1, the helper's wakelock `cappu-bringup` is released and Android may suspend; at once, and at every later start. `0`: the lock is taken again. A tablet on a charger stays awake anyway (the helper's `cappu-charging`). | `init.cappu.rc`; the lock is the helper's |
| `persist.vendor.cappu.usbhost` | `1`, `0` | unset, the same as `0`: device only | `1`: the USB-C port becomes a dual-role port that prefers to be the device, once the system is up and at every later start. `0`: device only again, at once (eject a USB stick first: its power goes). Before a shutdown or restart the port is set back to device only. | `init.cappu.rc`, which passes it to the helper's charge guard as one character in `/dev/cappu-usbhost` |
| `persist.vendor.cappu.audio.speaker` | `1`, anything else | unset: amplifiers off | `1`: `cappu-audio-setup.sh` switches the two speaker amplifiers on, 15 dB below full scale; any other value leaves them off. The script runs at every start and at every change of the property. | `init.cappu.rc`, `audio/cappu-audio-setup.sh` |
| `persist.vendor.cappu.sdr_video_convert` | `1` | unset | `1` and a restart: `debug.sf.treat_170m_as_sRGB` 0, Android's own conversion of SDR video. Mid-tones slightly brighter (grey 130 shows as 142), 1080p30 at about 12 fps on the GPU stack. | `init.cappu.rc`; the default is in `graphics-common.mk` |
| `vendor.cappu.venc.portrait` | `1`, `0` | set at every start by `cappu-venc-probe`; unset if no H.264 encoder answers | `1`: `ro.media.xml_variant.codecs` `_portrait`, so the codec list is `media_codecs_portrait.xml` (hardware H.264 encoder first, width and height swappable). `0` or unset: `media_codecs.xml` (hardware H.264 encoder after the software one). Every kernel from #111 on takes portrait frames. | `init.cappu.rc`, `codec2/venc-probe/cappu-venc-probe.c` |

Other settings of the device tree and of the patched projects that matter when something
looks wrong. The `mesa.*` properties are set at every start; only the GPU stack loads Mesa.

| Property | Value | Set or read in | What |
|---|---|---|---|
| `debug.sf.treat_170m_as_sRGB` | 1 | `graphics-common.mk` | SDR video shown as sRGB, without the per-pixel shader that cost the GX6250 about 42 ms per 1080p frame |
| `ro.config.avoid_gfx_accel` | true | `device.mk` | HWUI does the overscroll stretch as a plain scale (44 ms of GPU time per frame with the shader, 11 ms without) |
| `sys.use_memfd` | true | `device.mk` | memfd in place of ashmem, which mainline does not have; set for every kernel |
| `service.adb.tcp.port` | 5555 | `device.mk` | adbd on TCP |
| `ro.vendor.hwc.drm.backlight_scale` | linear | `graphics-common.mk`, read by the patched drm_hwcomposer | the 0 to 255 setting goes to the backlight as it is |
| `mesa.loader.driver.override` | zink | `init.cappu.rc` (`early-boot`) | GLES through zink; there is no Gallium driver for the PowerVR |
| `mesa.pvr.i.want.a.broken.vulkan.driver` | 1 | `init.cappu.rc` (`early-boot`) | without it the driver reports no device on the GX6250, and SurfaceFlinger aborts |
| `mesa.zink.debug` | rp | `init.cappu.rc` (`early-boot`) | zink's render-pass tracking; without it a window is drawn in two passes per frame |
| `mesa.pvr.async.submit` | 1 | `init.cappu.rc` (`early-boot`); Mesa patches 0001 and 0017 | `vkQueueSubmit` does not wait for the previous submission. The default since 0017, so setting it changes nothing; 0 turns it off |
| `vendor.hwc.drm.scale_with_gpu` | 1 | `graphics-common.mk`, read by drm_hwcomposer when it starts | layers that need scaling go to SurfaceFlinger's client target, the others to planes; without it one scaled layer (the wallpaper) sends the whole frame to the GPU |
| `debug.sf.use_phase_offsets_as_durations`, `debug.sf.late.sf.duration`, `debug.sf.late.app.duration` | 1, 10500000, 21800000 | `graphics-common.mk` | SurfaceFlinger's frame timing as work durations ("Interface speed"); `service call SurfaceFlinger 1047 i64 SF i64 EARLY_SF i64 APP` changes them at run time |
| `ro.vendor.hwc.drm.cursor_plane_as_overlay` | 1 | `graphics-common.mk`, read by the patched drm_hwcomposer | the OVL's fourth layer, which mediatek-drm offers as a cursor plane, is used as a fourth overlay plane, the topmost. Without it, frames with four layers (wallpaper, launcher, status bar, shade) composed one of them on the GPU |
| `mesa.pvr.debug.renderpass` | not set | Mesa patch 0001 | one log line per render pass with its area, attachments and load and store ops |
| `ro.vendor.v4l2_codec2.mt21c.output_format` | nv12 or yv12 | `init.cappu.rc`, by stack; patched v4l2_codec2 (0022) | the layout the hardware decoders deliver: NV12 for the GPU, YV12 for SwiftShader |
| `vendor.v4l2_codec2.mt21c.cached_capture` | not set (`ro.` value `all`) | patched v4l2_codec2 (0001), `full.mk` | run-time override, `auto`, `all` or `none`: which codecs get cached capture buffers |
| `vendor.v4l2_codec2.encoder.output_memory` | not set (`ro.` value `mmap`) | patched v4l2_codec2 (0012), `full.mk` | run-time override, `mmap` or `dmabuf`: where the encoders write the bitstream |
| `ro.vendor.v4l2_codec2.decode_concurrent_instances` | 2 | `full.mk` | at most two hardware decoders at a time |

Switches at build time:

| Switch | Where | What |
|---|---|---|
| `WITH_GMS=false` | `lineage_cappu_ml.mk` | builds without Google apps |
| `CAPPU_VCODEC_KERNEL` | `full.mk` | `current` (the default) for kernels from #108 on; `107` for a vendor image that runs with kernel #107 (VP8 decoding, uncached VP9 capture buffers, no encoders) |
| `LUNCH`, `-j N` | `tools/los24-build.sh` | the lunch target and the number of jobs |

The helper's configuration lines (`menu`, `volume`, `sleep on`, `gadget off` and the rest)
are in [multiboot.md](multiboot.md).

## Restarts and exits

Where a reset lands is decided by LK from two flags in the RTC register RTC_PDN1: bit 13
for fastboot, and bits 5:4 = 01 for the recovery slot. Neither flag means the boot slot.
Since 2026-12-24 the boot slot holds the boot menu and the recovery slot LineageOS 19.1
([multiboot.md](multiboot.md), "The two slots"). The kernel's `cappu-spike.c` sets the
flags through the parameter `/sys/module/cappu_spike/parameters/exit`
(`cappu_spike.exit`), which names places rather than slots:

| `cappu_spike.exit` | LK starts | RTC_PDN1, menu in the boot slot | Who sets it |
|---|---|---|---|
| `fastboot` | fastboot | bit 13 | the kernel, at every start (`late_initcall`), once the PMIC is there |
| `menu` | the boot menu, LineageOS 24 after 5 s | neither | `init.cappu.rc` at `sys.boot_completed`, under its old name `recovery` |
| `lineage19` | LineageOS 19.1 | bits 5:4 = 01 | the reboot word `recovery`, for one restart (below) |

The kernel finds the menu's slot from the boot mode LK passed in `/chosen/atag,boot` when it
loaded the menu: mode 2 (`RECOVERY_BOOT`) means the recovery slot, any other the boot slot.
kexec passes LK's `/chosen` on, so LineageOS 24 sees the mode LK used for the menu. The log
says which, for example `cappu-spike: LK started the menu in boot mode 0: the menu is in
the boot slot`; with the menu in the recovery slot the flags of `menu` and `lineage19`
change places. One kernel works with either layout.

The names from the time the menu was always in the recovery slot still work and mean the
same places: `recovery` is `menu`, `normal` is `lineage19`. Reading the parameter gives
the new name. These names came with kernel 134 (commit f3f84e86b395 on `cappu-rc7-perf2`);
an older kernel knows only `recovery` and `normal` as slots, so in the present layout its
`recovery` would send restarts to 19.1. `cappu_spike.fastboot` is the same switch as a
boolean (1 is `fastboot`, 0 is `lineage19`). Until LineageOS 24 is up the standing exit is
fastboot, so a system that cannot boot does not loop.

What `init.cappu.rc` does when `sys.boot_completed` becomes 1:

- writes 65 to `/dev/cpuctl/top-app/cpu.uclamp.min`, which keeps the app in front on the
  A72 cores;
- writes `recovery` to `/sys/module/cappu_spike/parameters/exit` (line 40). With kernel
  134 that old name means `menu`; on 2026-12-24 the parameter read `menu` under LineageOS
  24. The line changes to `menu` with the next vendor image;
- with `persist.vendor.cappu.sleep` at 1, writes `cappu-bringup` to
  `/sys/power/wake_unlock` (at 0, to `/sys/power/wake_lock`);
- with `persist.vendor.cappu.usbhost` at 1, writes 1 to `/dev/cappu-usbhost` and `change`
  to the charger's `uevent` file.

At a shutdown with `persist.vendor.cappu.usbhost` at 1 it writes 0 to `/dev/cappu-usbhost`
and waits up to 5 s for `/dev/cappu-usbhost.ufp`.

Two reboot words override the standing exit for one restart, in the kernel's reboot
notifier. Any other word, or none, leaves it as it is:

| From LineageOS 24 | Reboot word | Lands in |
|---|---|---|
| Restart in the power menu, `reboot`, a panic, a watchdog reset, a long press of the Power key | none, or a word other than the two below | the standing exit: the boot menu, then LineageOS 24 |
| Restart, Recovery (advanced restart); `reboot recovery` | `recovery`, written as `lineage19` | LineageOS 19.1, from the recovery slot |
| Restart, Bootloader; `reboot bootloader` | `bootloader`, written as `fastboot` | LK's fastboot |
| Power off (`reboot -p`) with a cable in | none | the rails drop, the cable switches the tablet on again, and LK starts the boot slot in its charging mode: the menu's charging screen, where the Power key opens the menu ([multiboot.md](multiboot.md), "Charging while off") |

So "restart to recovery" leads to LineageOS 19.1 from every system: from LineageOS 24 and
Ubuntu through the kernel's reboot notifier, and from 19.1 itself because its stock kernel
sets the RTC's recovery flag, which now means the slot 19.1 is in. A plain restart from
19.1 leaves no flag and comes to the menu. In the layout of 2026-12-20 to 2026-12-24, with
the menu in the recovery slot, `reboot recovery` from 19.1 led to the menu instead; both
directions were checked then. Checked on 2026-12-24 after the slot swap: a plain restart
from 19.1 reached the menu and LineageOS 24, with the log line above and the parameter
reading `menu`; a power-off from LineageOS 24 with the cable in showed the charging
screen, a key lit it and Power opened the menu; 19.1 started from the recovery slot as a
normal boot (`/sys/class/BOOT/BOOT/boot/boot_mode` 0, the panel blanks). `reboot recovery`
and `reboot bootloader` from LineageOS 24 have not been tried since the swap. The other
rows were checked before the boot menu existed, when the recovery slot started LineageOS
24 directly: `reboot`, a panic through sysrq and `reboot bootloader` on 2026-11-25, the
power-off with a cable on 2026-11-26 (it came back to LineageOS 24 then). Power-off
without a cable has not been tried. Whatever does not switch the tablet off ends in a
reset about half a minute later, because the kernel arms the watchdog again for a
power-off and a halt.

Times measured on 2026-11-26, before the boot menu: a restart reached LineageOS 24's kernel
after 20 s and its home screen after about 75 s, `reboot recovery` reached adb in LineageOS
19.1 after 44 s, `reboot bootloader` reached fastboot after 14 s
([bring-up-log.md](bring-up-log.md), "From one system to the other, and three things found
on the way").

At power-on, Volume Up held starts LineageOS 19.1 and Volume Down held LK's fastboot;
without a key the boot slot, the menu. From LK's fastboot, `fastboot reboot` starts the
boot slot, the menu, and `fastboot oem reboot-recovery` the recovery slot, LineageOS 19.1
(both from the layout; before the swap they led the other way round). A tablet caught in a
restart loop can be sent to fastboot through the preloader's USB handshake
(`tools/preloader-mode.py FASTBOOT`; `tools/exit-test.sh` does it by itself when it sees a
loop). To Ubuntu: restart and choose its entry in the boot menu (the keys are untested,
see below), or make it the menu's default: `default` in `loader/loader.conf` on the volume
`cappu/boot` (`cappu-boot default` under Ubuntu) can name `los24` or Ubuntu's entry, while
the built-in LineageOS 19.1 entry cannot be the default ([multiboot.md](multiboot.md),
[ubuntu.md](ubuntu.md)).

## Known issues

Not done:

- WebView pages stay blank. The reading of the logs is that the renderer needs ashmem,
  which mainline does not have; that has not been shown on the tablet. The fix would be the
  kernel branch `cappu-ashmem` together with a vendor image that sets `sys.use_memfd` only
  where the kernel has no ashmem. That kernel has only run in a virtual machine, and the
  vendor change is not in the published device tree, which sets `sys.use_memfd=true` for
  every kernel.
- No cpuidle.
- Waking from deep sleep by the Power key or the cover has not been tried by hand; so far
  only the RTC alarm has woken it. That matters for `persist.vendor.cappu.sleep=1`.

Untested:

- Bluetooth: pairing, HID and anything with audio. A2DP, AVRCP and HFP are not enabled.
- Audio: headphones (jack detection through the codec) and recording from an Android app.
  The speakers run without the amplifiers' protection, so their level is capped; how loud
  that is to an ear, and whether it may be louder, is not known.
- USB host: a bare stick or a keyboard powered by the charger's boost, and unplugging while
  a volume is mounted.
- Power off without a cable, and the shutdown at 0 %.
- Choosing entries of the boot menu with the volume and Power keys, by a person. The helper
  does not stop its 120 s restart timer during the menu: if a key stops the countdown and
  nothing is chosen within about two minutes of the start, the tablet should restart into
  fastboot. That comes from the code and has not been seen on the tablet
  ([multiboot.md](multiboot.md)).
- A first start from empty data and metadata volumes in the LVM layout.

Known limits:

- Animations that redraw the whole window run at 37 to 52 frames per second (the app
  drawer, the notification shade, recents); scrolling a list runs at 60. The limit is the
  GPU: the bare pass runs at the hardware's rate, and what is left is the shader work of
  each blended full-screen layer, 3.8 ms solid and 7.0 ms textured through zink, and the
  wait for a free buffer in recents ([NOTES.txt](../android/mesa-26.3-cappu/NOTES.txt),
  "Open").
- Cameras are slow: the software ISP debayers on the CPU. Preview about 15 frames per
  second in a dim room, recording 13 to 15 with the hardware H.264 encoder. The ISP hardware
  is not used, the rear camera has no autofocus (no driver for its focus motor), and CTS's
  testHwSupportedLevel fails on the rear camera.
- Video decoding: the hardware H.264 and VP9 decoders rank before the software ones (128,
  v4l2_codec2's own rank, which `codec2/media_codecs_v4l2_c2.xml` leaves as it is, against
  512), so apps get them by default. That file gives the hardware VP8 decoder rank 1024,
  after libvpx, so apps get `c2.android.vp8.decoder` unless they ask for
  `c2.v4l2.vp8.decoder` by name. That decoder takes the panel's size,
  but VP8 frames wider than 1024 pixels that keep the previous frame's segment map come out
  wrong: the VPU firmware keeps the map in SRAM with room for 64 macroblocks a row, and the
  kernel cannot move it ([bring-up-log.md](bring-up-log.md), "Video at the panel's size").
- 4K decodes at about 24 frames per second, short of real time. At most two hardware
  decoders run at a time; a third video can be refused.
- In the GPU stack, 720p60 shows between half and all of the frames depending on the run,
  and composing a 4K frame takes about 81 ms.
- The encoders take 1920x1088 at most (1088x1920 turned for H.264). SystemUI's screen
  recorder records 1088x1450 upright and 1452x1088 turned; `screenrecord` from a shell falls
  back to 720x1280 by itself, and `--size 1088x1450` gives the largest.
- Rendering into a view of one plane of a multi-planar image locks up the GPU (a path
  nothing uses; `android/mesa-26.3-cappu/NOTES.txt`, 0006).
- On the SwiftShader stack (`persist.vendor.cappu.gfx=sw`), as listed on 2026-11-28: the
  camera preview crashes SurfaceFlinger, 1080p30 starves System UI, and only BT.601 video
  has the right colours.
- The vendor's charging mode loops from this kernel, and LK's fastboot does not charge the
  battery. A tablet that is off charges on the boot menu's charging screen (since
  2026-12-24; before that 19.1's own charging mode in the boot slot did it), or while any
  of the systems runs.
- USB: the high-speed receive side cannot take long runs of 0xCC. A PHY termination setting
  keeps it out of the way; the cause is open ([bring-up-log.md](bring-up-log.md), "LineageOS
  24 with the framework", "a packet the tablet cannot receive").
- At the first start with Google apps (2026-11-24) Speech Services crashed twice and left a
  dialog; whether it does so at every start is not known.

The bring-up settings stay: SELinux is permissive, and adbd answers without authorisation
on every network the tablet is on.
