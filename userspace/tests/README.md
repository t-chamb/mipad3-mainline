# Test programs

Small programs written to test one thing each on the tablet. They are records of what
was measured, in the state they were last used; none of them is a test suite to run
unattended. Each program starts with a comment that says what it does and lists its
options, if it has any.

The files directly in this directory and in `android/` are the earliest ones (a
triangle through Vulkan and through OpenGL ES, a look at what Android's Vulkan loader
and EGL hand out, a GPU power race). The bring-up log,
[docs/bring-up-log.md](../../docs/bring-up-log.md), describes them where they were used;
`android/vk_exts.c` and `android/vk_pmrace.c` are not named there, and their header
comments say what they do.

Two toolchains build the C programs below, except those of `gpu-bench/`, which has a
build script of its own:

- `aarch64-linux-gnu-gcc` for static programs that run on any userspace. Where a program
  uses the V4L2 or media controller interface it is built against the uapi headers of
  the kernel tree (`make ARCH=arm64 headers_install INSTALL_HDR_PATH=hdr`, then
  `-Ihdr/include`), written `$UAPI` below.
- the Android NDK (r26) for programs that use Android's libraries, written `$NDK` for
  `toolchains/llvm/prebuilt/linux-x86_64/bin` of it. Its `shader-tools` have the `glslc`
  the Vulkan tests need.

## vulkan/

`vkplanes.c` checks how the PowerVR Vulkan driver handles images with an explicit
layout (`VK_EXT_image_drm_format_modifier`): single-plane images that start at an
offset in their memory, offsets the hardware cannot address, two- and three-plane
images, views of single planes. This is the path a hardware-decoded video frame takes
into the GPU. It prints PASS or FAIL per check. The Mesa patches it was written for are
in [`android/mesa-26.3-cappu/`](../../android/mesa-26.3-cappu/).

`asrace.c` is the reproducer for the compute stores the driver loses on the GX6250
(patch 0007 there, and the notes next to it). It runs one of vkplanes' checks in a
loop, looks at every word of the result and reads it again after a delay, to tell data
that is late from data that is lost.

```sh
glslc -fshader-stage=compute --target-env=vulkan1.1 -mfmt=c comp.comp -o comp.spv.inc
{ echo 'static const uint32_t comp_spv[] ='; cat comp.spv.inc; echo ';'; } > comp.spv.h
glslc -fshader-stage=compute --target-env=vulkan1.2 -O -mfmt=c pat.comp -o pat.spv.inc
glslc -fshader-stage=compute --target-env=vulkan1.2 -O -mfmt=c lay.comp -o lay.spv.inc
$NDK/aarch64-linux-android34-clang -O2 -Wall -o vkplanes vkplanes.c -lvulkan
$NDK/aarch64-linux-android34-clang -O2 -Wall -o asrace asrace.c -lvulkan
```

Both run from a root shell under Android. The losses only show with other work on the
GPU, so asrace was run with Android's interface busy.

## video/

Two layers, two pairs of tools.

`vdec-test.c` and `venc-test.c` drive the MT8173 decoder and encoders through V4L2
directly, without Android. vdec-test feeds an H.264 Annex B stream or a VP8/VP9 IVF
file, converts every MT21C frame to I420 and prints its MD5, the same hash
`ffmpeg -f framemd5 -pix_fmt yuv420p` gives, so a decode can be compared bit for bit
with ffmpeg's. Its options cover what Android's Codec2 does to a decoder: whole access
units in one buffer, a data offset, dma-heap input buffers, drain and restart, seeks,
resolution changes. venc-test encodes raw NV12 in the buffer layouts a client may use
(driver buffers, one dma-buf per plane, one dma-buf for both planes) and has the
matching drain and restart tests.

```sh
M=android/device-xiaomi-cappu_ml/mt21c      # in this repository
aarch64-linux-gnu-gcc -static -O2 -Wall -Wno-unused-result -I$UAPI -I$M/test/ref \
    -o vdec-test vdec-test.c $M/test/ref/drm-tests_mt21_converter_k7raw.c
aarch64-linux-gnu-gcc -static -O2 -Wall -Wno-unused-result -I$UAPI -o venc-test venc-test.c
```

With `-DWITH_LIBMT21C`, `-I$M/include -I$M/src`, `$M/src/mt21c.c` and `-lpthread`
added, vdec-test can also convert with the library Android uses (`-c lib`) and compare
it with the reference converter (`-c libcpu`).

`c2dec.c` and `c2enc.c` do the same through Android's own interface (NDK MediaCodec,
which ends in the Codec2 service), so they test the whole stack the way an app uses it.
c2dec prints one MD5 per output frame, for ByteBuffer output and for output to a
Surface, and has flows for seeks, starts in the middle of a GOP, a corrupt first frame,
early end of stream and held output buffers.

```sh
$NDK/aarch64-linux-android33-clang -O2 -o c2dec c2dec.c -lmediandk -landroid -lnativewindow -ldl
$NDK/aarch64-linux-android33-clang -O2 -o c2enc c2enc.c -lmediandk -landroid -ldl
```

`run-corpus.sh` runs c2dec over a list of clips on the tablet and keeps the kernel
lines of each run; `cmpmd5.py` checks an output against a reference list on the host.
A reference list is

```sh
ffmpeg -i CLIP -noautoscale -f framemd5 -pix_fmt yuv420p - | grep -v '^#' |
    awk -F, '{ gsub(/ /, "", $6); print $6 }' > CLIP.md5s
```

(with `-ignore_editlist 1` in front of `-i` for MP4). The clips themselves are not
here. All of them were made with ffmpeg (libx264, libvpx) from its own generators:
`testsrc2` with noise, and a source with the statistics of camera footage (Perlin
clouds, a Mandelbrot zoom blended in, a slow pan, grain). The set: H.264 baseline, main
and high from 360p to 2160p, streams with several slices per picture, with access unit
delimiters, filler data and prefix NAL units; VP8 and VP9, with odd sizes (641x361,
853x479, 1279x719) and coded widths that are not multiples of 64 (854x480, 1366x768);
VP9 with `show_existing_frame`; and streams that change resolution on key frames and
between them.

For the panel's size ([docs/bring-up-log.md](../../docs/bring-up-log.md), "Video at the
panel's size"):

- `CodecCaps.java` prints, for every video codec of Android's codec list, the sizes,
  the performance points and, for each `WxH@fps` given, whether the size, the size at
  that rate and a performance point cover it. Built against the SDK's `android.jar`
  with javac and `d8 --min-api 30`, then
  `CLASSPATH=/data/local/tmp/codeccaps.dex app_process /system/bin CodecCaps 1536x2048@30`.
- `vp8seg-enc.c` encodes raw I420 into VP8 with libvpx and gives it a segment map
  (four bands with different quantizers), sent on the first frame and then every N
  frames: the streams that show the hardware decoder's segment-map fault (at widths
  over 1024 pixels). Its usage is at its top; it builds against libvpx with `-lvpx`.
- `gst-panel-test.sh` runs GStreamer's V4L2 encoders and the MDP (`v4l2convert`) on raw
  NV12 files on the tablet's Ubuntu, and `gst-panel-compare.sh` gives the PSNR of what
  came out against what went in, on the host. The inputs are the panel clips decoded
  and scaled with FFmpeg; the names they need are at the top of the script.

## camera/

What brought the cameras up, before libcamera: `cam-stage.sh` loads the drivers one
stage at a time on a kernel that has them as modules (numbered in a `mods` directory:
CSI PHY, media and V4L2 core, sensor interface, the two sensors, videobuf2, capture
unit) and stops at the first kernel warning; `cam-capture.c` sets the formats
along the chain, captures raw frames and prints their statistics. The others are
helpers for the media graph: `mc-dump.c` prints entities, links and formats, `mc-link.c`
switches a link, `subdev-ctrls.c` lists controls, `subdev-fmt.c` sets a pad format.

```sh
aarch64-linux-gnu-gcc -static -O2 -Wall -I$UAPI -o cam-capture cam-capture.c
```

and the same for the helpers. These carry a GPL-2.0 line.

## ashmem/

`ashmem-test.c` is the unit test of the ashmem driver in the `cappu-ashmem` kernel
branch and of libcutils' use of it: mapping rules after a protection mask, passing the
descriptor to another process, pin and unpin, purging by the shrinker and under real
memory pressure, and the NDK's `ASharedMemory` on top. It exits with the number of
failed checks. It has run only in an x86_64 KVM guest with a kernel built from the
same tree, as a static binary without the `ndk` test; the `cappu-ashmem` kernel has not
run on the tablet ([docs/bring-up-log.md](../../docs/bring-up-log.md), "Shared memory
(ashmem), lost compute stores, and a battery that shut Android down").

```sh
$NDK/aarch64-linux-android34-clang -O2 -Wall -o ashmem-test ashmem-test.c -landroid
gcc -static -O2 -Wall -o ashmem-test ashmem-test.c    # for the x86_64 test VM, no ndk test
```

## colour/

`colourcheck.py` checks whether the colours of a video on the panel match the video. It
takes a screenshot of a clip of 8 by 4 flat colour patches on the panel and the clip
itself, decodes the clip's first frame with ffmpeg, and reports which conversion
(BT.601, BT.709 or BT.2020 matrix, narrow or full range, and what SurfaceFlinger does to
the layer afterwards) explains the screenshot, against the one expected. `expect.py` derives the expected one
from the layer's dataspace and from the clip's own colour tags. Host tools: Python 3
with numpy and Pillow, ffmpeg and ffprobe.

## gpu-bench/

The measurements behind patches 0008 to 0016 of the Mesa series, discussed in
[`android/mesa-26.3-cappu/NOTES.txt`](../../android/mesa-26.3-cappu/NOTES.txt). On the
tablet they ran under Ubuntu, OpenGL ES through zink on the PowerVR Vulkan driver.
`fillbench` and `compbench` time what a compositor's full-screen passes cost,
`rendertest` and `rtcmp.py` compare off-screen scenes between two drivers pixel for
pixel, `ubotest` checks which uniform words arrive, the `deqp-*.py` scripts choose,
run and compare dEQP-VK cases, and the `trace-*.sh` scripts record the GPU scheduler
in the Wayland session. `build-bench.sh` builds the programs for the tablet with clang
against an arm64 sysroot of the tablet's Ubuntu (`ubuntu/build-sysroot.sh`), and
`tablet-driver.sh` runs them on the tablet with a driver build that is not installed.
[gpu-bench/README.md](gpu-bench/README.md) has the details.
