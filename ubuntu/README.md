# Ubuntu 26.04 for the tablet

How the tablet's Ubuntu root file system and its Mesa and GStreamer packages are built.
What runs, how it went onto the tablet and what is not done: [docs/ubuntu.md](../docs/ubuntu.md).
The scripts carry the paths of the machine they were written on; the table at the top of
[docs/ubuntu.md](../docs/ubuntu.md) lists them.

| file | what |
|---|---|
| `build-rootfs.sh` | the root file system: an ext4 image for the volume `linux_root`, from ubuntu-base, with Phosh, GNOME, Lomiri, GDM and mesa-cappu (host, as root) |
| `build-sysroot.sh` | the arm64 sysroot with the -dev packages the Mesa cross build needs (host, as root) |
| `build-mesa.sh` | the mesa-cappu package: Mesa 26.3.1 with the tablet's 16 commits, cross-built, installed under `/opt/mesa-cappu` |
| `mesa-aarch64-ubuntu.cross` | the meson cross file of `build-mesa.sh` (clang-21 against the sysroot) |
| `build-deqp.sh` | the Vulkan conformance tests (deqp-vk) cross-built against the sysroot; only for repeating the GPU test numbers |
| `files/61-sensor-local.hwdb` | the accelerometer's mount matrix for iio-sensor-proxy (auto-rotation) |
| `gst-plugins-good/README.md` | Ubuntu's gst-plugins-good rebuilt with three patches for the V4L2 encoders: why, how and how to install it |
| `gst-plugins-good/build-gst-good.sh` | builds that package in an arm64 chroot (host, as root) |
| `gst-plugins-good/patches/` | the three patches, `0001` to `0003` |
