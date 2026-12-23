# gst-plugins-good for the tablet's Ubuntu 26.04

Ubuntu's own source package of gst-plugins-good (1.28.2-2ubuntu0.7) with five patches,
rebuilt for arm64 as `1.28.2-2ubuntu0.7+cappu5`. apt installs it over Ubuntu's build,
and the next Ubuntu update of the package replaces it. Without it GStreamer has no
usable hardware encoder on the tablet ([docs/bring-up-log.md](../../docs/bring-up-log.md),
"Video at the panel's size") and no hardware decoder at all, because the MT8173's decoder
writes only MediaTek's tiled MT21C format, which only the MDP reads ("Mesa 26.3.3 and
hardware decoding in GStreamer").

| patch | what |
|---|---|
| `0001-v4l2-size-each-plane-s-memory-at-the-plane-size.patch` | `v4l2h264enc` and `v4l2vp8enc` crashed on the first frame: mtk-vcodec-enc asks for more memory per plane than the plane has, and GStreamer then placed the chroma plane inside the luma plane's memory. Regression from 170dcd58db (1.22.6, 1.24.0), still on main |
| `0002-v4l2object-providing-aligned-size-when-propose-allocation.patch` | upstream 3c5abead9af2 (MediaTek), in the 1.28 branch from 1.28.9 |
| `0003-v4l2videoenc-ask-for-the-stream-header-with-the-first-frame.patch` | `v4l2h264enc` dropped the IDR picture of the first frame, because the driver returns the SPS and PPS in a buffer of their own by default and GStreamer took that buffer for the first frame. GStreamer now asks for the header with the first frame, as Chromium does |
| `0004-v4l2-add-mt21c-caps-and-decoder-converter-bin.patch` | Alex Novak's MT21C patch from Nura (gst-patches/0001), ported to 1.28.2: MT21C as `video/x-mtk-mt21c`, and each decoder whose only output is MT21C registered as a bin of the decoder (`v4l2h264decraw` and so on) and `v4l2convert` (the MDP, importing the decoder's buffers as dma-bufs), at rank primary + 1 so that playbin and decodebin take it. Two fixes in the port: MT21C goes through `fourcc_nc`, 1.28's way of marking a two-plane format (main has a table flag), and the bin's class data is filled in before the raw decoder is registered, since registering it frees the data the original read afterwards (the plugin crashed while loading) |
| `0005-v4l2-preserve-visible-crop-when-importing-tiled-mt21c.patch` | Nura's gst-patches/0002, unchanged: the MDP keeps the visible size of a picture whose height is not a multiple of the 32-row tile |

0001, 0003, 0004 and 0005 are not upstream (`Forwarded: no`). Their headers give the
reason, and 0003's gives what was measured.

## Build

`build-gst-good.sh` (as root) builds in an arm64 chroot made from Ubuntu's
`ubuntu-base-26.04.1-base-arm64.tar.gz`, run on an x86-64 host through qemu-user. It
needs a qemu-aarch64 binfmt handler, and checks the tarball against the `SHA256SUMS`
beside it (`/mnt/aosp/tmp/work/linux/dl/` on the machine it was written on):

```sh
build-gst-good.sh setup     # the chroot and the build dependencies
build-gst-good.sh build     # source, patches, changelog entry, build, packages
```

Without a stage it runs both. `package` makes the binary packages again from a built
tree, and `shell` opens a shell in the chroot. The packages (with the debug symbols as
`.ddeb`), the `.buildinfo` and `.changes`, a `SHA256SUMS` of the `.deb` files and the
patches end up in `/ssd/tmp/gst-build/out` (`B=` to change). The test suite is not run
(`nocheck`); the encoders were tested on the tablet.

Two steps leave the chroot, because Ubuntu 26.04's GNU tar opens every file with
`openat2()`, which qemu-user 8.2 does not implement: the source package is unpacked by
the host's `dpkg-source` after apt has downloaded and checked it in the chroot, and the
`.deb` files are put together by the host's `dh_builddeb`, run for arm64
(`DEB_HOST_ARCH`) with the arguments `dh` gave it in the chroot, where a stand-in only
writes them down. The host needs debhelper for that, and the script checks that its
dpkg and debhelper are the chroot's versions. With a qemu-user that implements
`openat2()` both steps could run in the chroot.

## Install

```sh
apt install ./gstreamer1.0-plugins-good_1.28.2-2ubuntu0.7+cappu5_arm64.deb
```

Then delete GStreamer's registry cache (`~/.cache/gstreamer-1.0/registry.*.bin`) and check
the encoder with `gst-inspect-1.0 v4l2h264enc` and the decoders with
`gst-inspect-1.0 video4linux2` (`v4l2h264dec`, `v4l2vp8dec`, `v4l2vp9dec` and their `...raw`
halves). `gst-inspect-1.0 -b` lists a plugin that crashed while loading.

Only `gstreamer1.0-plugins-good` was installed on the tablet; the other packages of the
source (gtk3, pulseaudio, qt5, qt6) are built too and are needed only where Ubuntu's
are installed. Compared with Ubuntu's own build of 1.28.2-2ubuntu0.7, the package has the
same files and dependencies plus the translations, which Ubuntu's build machines move
into language packs.

## Use

One of the pipelines of `userspace/tests/video/gst-panel-test.sh`, which ran on the
tablet:

```sh
gst-launch-1.0 filesrc location=in.nv12 ! rawvideoparse format=nv12 width=1408 height=1056 framerate=30/1 \
  ! v4l2h264enc ! 'video/x-h264,stream-format=byte-stream,alignment=au,profile=high,level=(string)4.2' \
  ! h264parse ! filesink location=out.h264
```

Give the profile and level in the caps: without them GStreamer picks the lowest level
the driver offers and the stream says level 1.0. Sizes go in steps of 16 up to
1920x1088 (VP8 landscape only); a larger picture, the panel's 2048x1536 or 1536x2048,
goes through the MDP first (`v4l2convert ! video/x-raw,format=NV12,width=1408,height=1056`
turned, `width=816,height=1088` upright).

Decoding needs no options: `decodebin`, `playbin` or the element by name.

```sh
gst-launch-1.0 filesrc location=in.h264 ! h264parse ! v4l2h264dec \
  ! video/x-raw,format=NV12 ! filesink location=out.nv12
```

The decoder takes H.264 in the constrained baseline, main and high profiles; a stream
marked baseline (the default of `v4l2h264enc`) is refused at negotiation.
`userspace/tests/gpu-bench/gst-decode-check.sh` on the tablet and `gst-decode-cmp.py`
beside it, on a host, compare the decoders' pictures with libvpx's and openh264's. With
`cappu-rc7-next` from 9918dd7deffd (2026-12-23) all six are identical, frame for frame:
H.264, VP8 and VP9 at 1280x720 and at 1920x1080. 1080p H.264 (coded 1088 rows high) needs
that commit: it makes the kernel's decoder give its visible rectangle as the default
compose rectangle, which is what GStreamer reads; with an older kernel the MDP scales the
1088 rows into 1080 (19.5 dB against openh264). The MDP imports the decoder's buffers
without a copy.
