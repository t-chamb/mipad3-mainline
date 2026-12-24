# Ubuntu 26.04 for the tablet

How the tablet's Ubuntu root file system and its Mesa, GStreamer and phoc packages are
built.
What runs, how it went onto the tablet and what is not done: [docs/ubuntu.md](../docs/ubuntu.md).
The scripts carry the paths of the machine they were written on; the table at the top of
[docs/ubuntu.md](../docs/ubuntu.md) lists them.

| file | what |
|---|---|
| `build-rootfs.sh` | the root file system: an ext4 image for the volume `linux_root`, from ubuntu-base, with Phosh, GNOME, Lomiri, GDM and mesa-cappu (host, as root) |
| `build-sysroot.sh` | the arm64 sysroot with the -dev packages the Mesa cross build needs (host, as root) |
| `build-mesa.sh` | the mesa-cappu package: Mesa 26.3.3 with the tablet's commits, cross-built, installed under `/opt/mesa-cappu` |
| `mesa-aarch64-ubuntu.cross` | the meson cross file of `build-mesa.sh` (clang-21 against the sysroot) |
| `build-deqp.sh` | the Vulkan conformance tests (deqp-vk) cross-built against the sysroot; only for repeating the GPU test numbers |
| `build-deqp-gles.sh` | the OpenGL ES conformance tests (deqp-gles2, -gles3, -gles31) from the same source, for zink on the tablet |
| `apply-tuning.sh` | brings a running system to the tuning of `files/tuning.list` (host makes a bundle, the tablet applies it as root) |
| `files/tuning.list` and the files it names | the tuning: crash policy, zram, packages kept out, the Phosh session's services, LVM, the GStreamer pin, the CPU floor |
| `files/uclamp/` | the CPU floor (`cpu.uclamp.min` 65) for the session's shells and the applications, and its README: why, what it covers, how it was measured |
| `ubuntu-write-volume.sh` | writes a LineageOS 24 system or vendor image into its volume (`los24_system`, `los24_vendor`) from Ubuntu and reads it back |
| `ubuntu-write-vendor.sh` | the same for `los24_vendor` alone (calls `ubuntu-write-volume.sh`) |
| `build-cappu-tablet.sh` | the `cappu-tablet` package from `cappu-tablet/`: `kernel-install` set up for the boot menu's entries on `/boot` (the volume `cappu/boot`), the hooks that keep Ubuntu's entry current, the firmware in the initrd, `cappu-helper daemon` as a service, systemd's watchdog, restarts back to the menu, and `cappu-boot` (`VERSION=X HELPER=cappu-helper.c build-cappu-tablet.sh`). Version 0.4 is on the tablet: `cappu-restart-to-menu.service` and `cappu-boot reboot` write `menu` to `cappu_spike.exit` (0.3 wrote `recovery`, the old name of the same place); the restart word `recovery` still goes to LineageOS 19.1 |
| `ubuntu-write-recovery.sh` | writes a boot image into the recovery slot from Ubuntu and reads it back. Since 2026-12-24 that slot holds LineageOS 19.1's boot image and the boot menu is in the boot slot ([docs/multiboot.md](../docs/multiboot.md), "The two slots") |
| `files/61-sensor-local.hwdb` | the accelerometer's mount matrix for iio-sensor-proxy (auto-rotation) |
| `gnome-shell/README.md` | Ubuntu's gnome-shell rebuilt with two patches to the on-screen keyboard (it did not fit on the screen) |
| `gnome-shell/build-gnome-shell.sh` | builds that package in an arm64 chroot (host, as root) |
| `gnome-shell/patches/` | the two patches |
| `gst-plugins-good/README.md` | Ubuntu's gst-plugins-good rebuilt with three patches for the V4L2 encoders: why, how and how to install it |
| `gst-plugins-good/build-gst-good.sh` | builds that package in an arm64 chroot (host, as root) |
| `gst-plugins-good/patches/` | the three patches, `0001` to `0003` |
| `phoc/README.md` | Ubuntu's phoc rebuilt with one patch: opaque surfaces drawn without blending |
| `phoc/build-phoc.sh` | builds that package in an arm64 chroot, with phoc's test suite (host, as root) |
| `phoc/patches/` | the patch |
