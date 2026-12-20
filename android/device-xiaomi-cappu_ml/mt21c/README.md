# libmt21c: MT21C to NV12, YV12 and I420

The hardware video decoder of the MT8173 and MT8176 (`mtk-vcodec-dec`, `/dev/video5` in the
runs below) writes one pixel format only, `V4L2_PIX_FMT_MT21C`: MediaTek's compressed,
16x32-tiled, two-plane YUV 4:2:0 format. Android's `external/v4l2_codec2` accepts only linear
YUV. libmt21c converts MT21C frames on the CPU to NV12 or to planar chroma (YV12, I420). It is
a standalone C11 port of Chromium's MT21 decompressor (BSD licence, Neon, written for the
MT8173), with two decoding fixes that upstream lacks. This directory holds the library, its
tests and a benchmark tool. The patches that plug it into v4l2_codec2 are in
`../../source-patches/external-v4l2_codec2/`.

Everything measured here was measured on a Xiaomi Mi Pad 3 (cappu, MT8176: two Cortex-A72,
cpu2 and cpu3, up to 2.1 GHz, and four Cortex-A53, cpu0, cpu1, cpu4 and cpu5, up to 1.7 GHz)
on mainline Linux 7.4-rc3 plus the patches of this port.

| Item | State |
|------|-------|
| Port, host (scalar) and aarch64 (Neon) builds | tests pass (section 4) |
| Android build (Soong, clang-r584948, bionic, `-Werror`) | builds with the device tree; `mt21c_test` passes on the tablet (section 4) |
| Real decoder output, on the tablet, inside the decode loop | 3,296 of 3,296 conversions bit-exact with FFmpeg: 30 clips, 2,494 distinct frames, VP9 with cached and with coherent buffers (section 5.2) |
| Upstream decoding bugs found and fixed | two (section 5.1) |
| Speed on the tablet | about 160 Mpx/s on one A72, 79 Mpx/s on one A53, content-independent; 1080p30 sustained for 5 minutes on one A72 or one A53; 2160p30 not sustainable on the A72s (thermal) and only just on all four A53s (section 6) |
| Under Android | v4l2_codec2 converts every decoded frame with it; 79 of 82 runs of a test corpus through MediaCodec are bit-exact, and the three misses are odd picture sizes in byte-buffer mode, which the software decoders miss too (section 7) |

## 1. The MT21C format

MT21C is V4L2 fourcc `MT21`, two memory planes. The compression is lossless: the output of the
converter is bit-exact with the decoder's reconstruction. Decompressed, the data is MM21,
MediaTek's uncompressed format with the same 16x32 tiles, which is then detiled.

### 1.1 Tiles, blocks, subblocks

| Unit | Size | Holds |
|------|------|-------|
| Y tile | 16x32 bytes | four blocks, one below the other |
| CbCr tile | 16x16 bytes (8x8 chroma pairs, Cb and Cr interleaved, half height) | two blocks |
| block | 16x8 = 128 bytes | two subblocks |
| subblock | 16x4 = 64 bytes | Y: 16x4 pixels; CbCr: a V half and a U half of 8x4 each |

- Plane 0 is Y, plane 1 is CbCr. Tiles are stored tile row by tile row; the tile row stride is
  `bytesperline`, which is the coded width and a multiple of 16. The coded height is a multiple
  of 32.
- Every block occupies 128 bytes whatever its content, so each block can be found without
  reading the ones before it. The first subblock starts at the block's first byte, the second
  right after the stored bytes of the first; the rest of the block is padding.
- A subblock is stored in 16, 32 or 48 bytes when it is Golomb-Rice coded, or in 64 bytes when
  it is raw ("passthrough": the 64 pixel bytes as they are).

### 1.2 Footer

The stored size of every subblock is in a footer behind the tiles of its plane.

- Two bits per subblock: the value plus one is the number of 16-byte rows (1 to 3 coded, 4 =
  passthrough). The fields are packed from the least significant bit up, four subblocks (two
  blocks) per byte, so the footer is `plane bytes / 128 / 2` bytes long.
- The Y footer starts at the beginning of the last page of the plane, the CbCr footer at the
  beginning of the last half page: offset = `(size - footer size)` rounded down to a multiple
  of 4096 (Y) or 2048 (CbCr).
- `size` in that rule is the size the decoder firmware was given for the plane, not the length
  of the buffer. The driver hands the firmware `picinfo.fb_sz[i]`, which is exactly the CAPTURE
  format's `plane_fmt[i].sizeimage` (`drivers/media/platform/mediatek/vcodec/decoder/`
  `mtk_vcodec_dec_stateful.c:308` and `:313`, `mtk_vcodec_dec.c:695`, line numbers of
  v7.4-rc3). Section 2 says what follows from that for the caller.

### 1.3 A coded subblock

The bitstream of a subblock is read in rows of 16 bytes, each row from its last byte to its
first, most significant bit first.

1. 3 bits: `k - 1`, so k is 1 to 8.
2. 8 bits: the top-right pixel.
3. k = 8: a solid subblock. Every pixel has the value of the top-right pixel and nothing
   follows.
4. k = 7 in a chroma half: raw values follow (section 1.4).
5. Otherwise the other pixels follow from right to left and from top to bottom. Each is
   predicted from pixels already decoded, and a signed residual, Golomb-Rice coded with
   parameter k, is added modulo 256.

Prediction:

| Pixel | Predicted from |
|-------|----------------|
| first row | the pixel to its right |
| rightmost column of the other rows | the pixel above |
| leftmost column | up, up-right and right: `right + up - up_right` when up-right lies between up and right, otherwise the smaller of up and right (up-right below both) or the larger (up-right above both) |
| elsewhere | up-left, up, up-right and right: `right + up - up_right` when up-right lies between up and right; otherwise `right + up - up_left` when up-left lies between them, the smaller of up and right when up-left is below both, the larger when it is above both |

A residual, as the scalar decoder reads it (`ReadGolombRiceSymbol()` in `src/mt21c_util.h`):

- A unary part: 1 bits ended by a 0 bit. At most `7 + k` ones are read; that many is the escape
  and no 0 bit follows it.
- No 1 bit: `k - 1` bits follow. If they are zero the residual is 0 (a zero has no sign bit).
  Otherwise one more bit follows, and the unsigned value u is those `k - 1` bits with that bit
  appended as the least significant one.
- n ones, below the escape: u is `n * 2^k` plus the next k bits.
- The escape: u is `(7 + k) * 2^k` plus the next 8 bits (7 bits when k >= 4).
- The residual is `u >> 1` when u is even and `-(u >> 1)` when u is odd.

A chroma subblock is two half subblocks of 8x4, V first and then U, each with its own k and
top-right pixel, written one after the other without padding. They are interleaved (U, V) into
the 16x4 CbCr bytes after decoding.

### 1.4 The raw chroma half, k = 7

A chroma half with k = 7 is not Golomb-Rice coded. After the 8-bit top-right pixel come 31
plain 8-bit pixel values in decoding order (right to left, top to bottom), without prediction:
3 + 8 + 31 x 8 = 259 bits. Luma never needs this case: a raw 16x4 subblock does not fit in 48
bytes and is sent as passthrough. Neither Chromium nor drm-tests knows the case (section 5.1).

## 2. API (`include/mt21c.h`, version 1.2.0)

```c
mt21c_converter *mt21c_create(unsigned nthreads);   /* 0 or 1 = the caller only */
void mt21c_destroy(mt21c_converter *c);

struct mt21c_src {
  const uint8_t *y;  size_t y_len;    /* plane 0 mapping, and its sizeimage (footer basis) */
  const uint8_t *uv; size_t uv_len;   /* plane 1 mapping, and its sizeimage */
  unsigned stride, coded_height;      /* bytesperline (%16), format height (%32) */
  size_t y_footer, uv_footer;         /* MT21C_FOOTER_AUTO, or explicit offsets */
  size_t y_buf_len, uv_buf_len;       /* mapped lengths (v4l2_plane.length), 0 = unchecked */
};

struct mt21c_dst {
  uint8_t *y;  size_t y_stride;       /* luma, width x height bytes used */
  uint8_t *uv; size_t uv_stride;      /* NV12 CbCr, or NULL for planar chroma */
  uint8_t *u;  size_t u_stride;       /* planar Cb, (width+1)/2 x (height+1)/2 bytes used */
  uint8_t *v;  size_t v_stride;       /* planar Cr, same size */
};

int mt21c_convert(mt21c_converter *c, const struct mt21c_src *src,
                  const struct mt21c_dst *dst, unsigned width, unsigned height);
int mt21c_to_nv12(c, src_y, src_y_sizeimage, src_uv, src_uv_sizeimage, stride,
                  coded_height, dst_y, dst_y_stride, dst_uv, dst_uv_stride, width, height);
```

The header also has `mt21c_set_strip_rows()` (tile rows per work item, default 2),
`mt21c_set_flags()` (`MT21C_FLAG_SCALAR_ONLY`, for testing), `mt21c_footer_offset()`,
`mt21c_min_y_len()`, `mt21c_min_uv_len()` and `mt21c_have_neon()`.

- Footer basis = sizeimage. The hardware puts each plane's footer against the size it was
  given (section 1.2), so `y_len` and `uv_len` are the G_FMT sizeimage, not the vb2 plane
  length. The two are equal only for MMAP buffers from REQBUFS. A buffer from CREATE_BUFS with
  a larger size, or a DMABUF, is longer, and a basis 4 KiB too large reads every subblock
  length from the wrong bytes: garbage pixels, no error. Only bytes below sizeimage are read.
- Length check. With `y_buf_len` and `uv_buf_len` set, the conversion fails with `-EINVAL`
  unless the mapped buffer is at least sizeimage, which catches a buffer allocated before a
  resolution change.
- Destination. Any NV12 layout (minigbm: one dmabuf, stride `ALIGN(w, 64)`, CbCr at
  `stride * h`), or, since 1.2.0, planar chroma: `uv` NULL and `u`, `v` with their strides
  (I420, YV12). The CbCr pairs are split while the tiles are copied out, at no extra cost.
  Only `width x height` is written, front to back, so write-combined gralloc memory costs
  nothing (section 6).
- Errors. `-EINVAL` for inconsistent geometry, a short buffer, or a footer that overlaps the
  tiles or runs past sizeimage (checked without arithmetic that can wrap, so any explicit
  footer offset is safe); stride and coded height are limited to 16384. `-ENOMEM` when the
  working buffers cannot be allocated. Malformed bitstreams give garbage pixels but never read
  or write out of bounds (tested under ASan with random input).
- Threads. `nthreads - 1` unpinned workers, created once, asleep between frames; no
  `sched_setaffinity`, so nothing beyond the default media.c2 seccomp policy is needed. One
  converter per decoder instance (not reentrant).

How the frame driver differs from Chromium's: it takes the source stride, the coded height, the
destination strides and the visible size as parameters, and decompresses only the tile rows
that cover the visible height. Upstream decompresses a whole plane (a quarter of the frame per
thread) into a frame-sized intermediate buffer and then detiles it, on exactly four threads
pinned to the MT8173's two A53s (CbCr) and two A72s (Y). libmt21c decompresses a strip of tile
rows (Y and CbCr) into a small buffer that stays in the L2 cache and detiles that strip
straight into the destination; its threads take strips from a shared counter, and the caller
works too. The decompression of a strip (sort the subblocks, copy the passthrough ones, decode
batches of 16 subblocks with Neon, the remainder with the scalar decoder) is upstream's.

## 3. Provenance and licence

- `src/mt21c_util.h` is Chromium's `media/gpu/v4l2/mt21/mt21_util.h` translated to C11;
  `src/mt21c.c` is a rework of `mt21_decompressor.cc`; `test/mt21c_test.c`,
  `test/mt21c_synth.c` and `test/mt21c_synth.h` port Chromium's unit tests and their encoder.
  These files are marked `MODIFIED FILE` with the list of changes, keep the line "Copyright
  2023 The Chromium Authors" and stay under the BSD licence in `LICENSE`.
- The files that are new here (`tools/mt21c-tool.c`, `test/mt21c_real_vectors.h`) are under
  the same licence.
- `test/ref/drm-tests_mt21_converter_k7raw.c` is the reference converter of ChromiumOS
  drm-tests with one local change, the k = 7 fix (`upstream/drm-tests_mt21_converter-k7-raw.patch`).
  It is marked `MODIFIED FILE`, points at `upstream/LICENSE.chromiumos` and is linked into the
  tests only. `test/ref/pixel_formats/mt21_converter.h` is its unmodified header.
- `upstream/` holds the unmodified upstream sources (not built). `UPSTREAM` has the exact
  commits and blob ids (Chromium `1b3e08dd62`, drm-tests `6a72340c80`) and says which file
  became which; `NOTICE` says what comes from where.
- `Android.bp` has one `license` module, `SPDX-license-identifier-BSD-3-Clause`, with
  `LICENSE`, `upstream/LICENSE.chromiumos` and `NOTICE`.

## 4. Build and test

### 4.1 Android

`Android.bp` defines three vendor modules, all C11 with `-O2 -Wall -Wextra -Werror`:

| Module | Kind | Sources |
|--------|------|---------|
| `libmt21c` | `cc_library_static`, exports `include/` | `src/mt21c.c` |
| `mt21c_test` | `cc_test` without gtest | `test/mt21c_test.c`, `test/mt21c_synth.c`, `test/ref/drm-tests_mt21_converter_k7raw.c` |
| `mt21c-tool` | `cc_binary` | `tools/mt21c-tool.c`, `test/mt21c_synth.c` |

The directory has no `soong_namespace`, so `libmt21c` is a global module name and v4l2_codec2
links it by name. `Android.bp` sets no CPU flags: Soong already passes `-march=armv8-a` and
`-mcpu=cortex-a53` from the board configuration, and clang rejects GCC's big.LITTLE form
`-mtune=cortex-a72.cortex-a53`. The device tree puts `mt21c_test` and `mt21c-tool` into debug
builds (`../full.mk`). On the tablet:

```
/data/nativetest64/vendor/mt21c_test/mt21c_test [perf-iterations]
```

### 4.2 Without an Android tree

There is no makefile here. The commands below are run in this directory and write to `$OUT`.

Host build of the tests, scalar path, with ASan and UBSan:

```
gcc -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra -Wno-unused-function \
    -Wno-sign-compare -Wno-unused-parameter \
    -fsanitize=address,undefined -fno-omit-frame-pointer -fno-sanitize-recover=undefined \
    -Iinclude -Isrc -Itest/ref -o $OUT/mt21c_test \
    src/mt21c.c test/mt21c_test.c test/mt21c_synth.c \
    test/ref/drm-tests_mt21_converter_k7raw.c -lpthread
$OUT/mt21c_test 2
```

`-Wno-sign-compare -Wno-unused-parameter` are for the drm-tests reference, which trips both
warnings. The same for aarch64 (Neon path), static, run under qemu:

```
aarch64-linux-gnu-gcc -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra -Wno-unused-function \
    -Wno-sign-compare -Wno-unused-parameter \
    -march=armv8-a -mtune=cortex-a72.cortex-a53 \
    -Iinclude -Isrc -Itest/ref -static -o $OUT/mt21c_test \
    src/mt21c.c test/mt21c_test.c test/mt21c_synth.c \
    test/ref/drm-tests_mt21_converter_k7raw.c -lpthread
qemu-aarch64-static $OUT/mt21c_test 2
```

The tool, for the host (it needs the kernel's DRM headers, `drm/drm.h`):

```
gcc -std=c11 -D_GNU_SOURCE -O2 -Wall -Wextra -Wno-unused-function \
    -Iinclude -Isrc -o $OUT/mt21c-tool \
    src/mt21c.c tools/mt21c-tool.c test/mt21c_synth.c -lpthread
```

The benchmarks of section 6 used static glibc binaries built with the compiler and CPU flags
of the Android build, so that they have the code generation Android ships and run on the
tablet without an Android build. `$CLANG` is the clang-r584948 of the LineageOS 24 tree
(`prebuilts/clang/host/linux-x86/clang-r584948/bin/clang`); it links against the glibc of the
GCC cross toolchain:

```
$CLANG -target aarch64-linux-gnu -march=armv8-a -mcpu=cortex-a53 \
    -O2 -Wall -Wextra -Werror -Wno-unused-function -std=c11 -D_GNU_SOURCE \
    -ffp-contract=off -fno-strict-aliasing -Iinclude -Isrc \
    -fuse-ld=lld -static -o $OUT/mt21c-tool \
    src/mt21c.c tools/mt21c-tool.c test/mt21c_synth.c -lpthread
```

### 4.3 The tests

`test/mt21c_test.c` has 26 tests; the eight that exercise Neon code run only where the Neon
path is built.

| Tests | What |
|-------|------|
| `MT21UtilTest_*` | port of Chromium's `mt21_util_unittest.cc`, same vectors |
| `MT21DecompressorTest_TestMT21DecompressorPerfTest` | port of `mt21_decompressor_unittest.cc`: a 1920x1088 synthetic frame, k = 1 |
| `RealVectors_*` | subblocks cut from real decoder output that upstream decodes wrongly (`test/mt21c_real_vectors.h`): a raw chroma half, and an unsigned symbol of 256 or more on the Neon path |
| `Frame_*` | whole frames from the synthetic encoder (`test/mt21c_synth.c`): all k values, solid and passthrough subblocks, crops and odd sizes, padded strides, thread counts, strip sizes, scalar against Neon, the drm-tests reference converter, planar chroma against NV12, bad geometry, malformed input |

`Frame_FooterBasisIsSizeimage`: a frame in a buffer 12 KiB longer than its sizeimage converts
exactly with sizeimage as the basis, gives wrong pixels with the buffer length as the basis,
and is refused when the buffer is shorter than sizeimage; explicit footer offsets near
`SIZE_MAX` are refused instead of wrapping the bounds check.

`Frame_PlanarChromaMatchesNV12` (new in 1.2.0): the planar chroma is the NV12 chroma split
into Cb and Cr, for crops of every parity and with threads.

Version 1.2.0:

| Build | Path | Tests | Checks | Failures |
|-------|------|-------|--------|----------|
| host x86-64, gcc 15.2, ASan and UBSan (first command above) | scalar | 18 | 8,448,925 | 0 |
| aarch64 static, gcc 15.2, under qemu (second command above) | Neon | 26 | 8,453,581 | 0 |
| Android build (Soong, clang), on the tablet, 2026-11-28 | Neon | 26 | 8,453,599 | 0 |

Before the planar chroma test was added (2026-11-27; the program had 25 tests):

| Build | Path | Checks, failures |
|-------|------|------------------|
| host x86-64, gcc, `-fsanitize=address,undefined` | scalar | 3,133,960 checks, 0 failures |
| aarch64 static, gcc 15, qemu | Neon | 3,138,616 checks, 0 failures |
| aarch64 static, clang-r584948, qemu | Neon | 3,138,616 checks, 0 failures |
| aarch64-linux-android, clang-r584948, bionic, Soong's flags | (compile only) | all 5 sources clean with `-Werror` |
| tablet, clang static build, on cpu2 (A72) and on cpu0 (A53) | Neon | 3,138,634 / 3,138,624 checks, 0 failures |

### 4.4 `mt21c-tool`

`tools/mt21c-tool.c` has four commands; the options are listed at the top of the source.

| Command | What |
|---------|------|
| `convert` | converts a dumped MT21C frame (the two raw capture planes, footer included) to NV12 or I420 |
| `bench` | times the conversion of a dumped frame |
| `synth` | makes a synthetic frame and times its conversion; `--upstream` makes Chromium's perf-test frame |
| `sustain` | converts a frame at a given rate for a given time, against absolute deadlines and asleep in between, like a player, and prints conversion times (mean, p50, p95, max), late frames, the rate reached, the cpufreq of cpu0 and cpu2 and the thermal zones |

`--src-nc` and `--dst-nc` place the source or the destination in a DRM dumb buffer, whose CPU
mapping is write-combined; without them both are ordinary cached memory (section 6).

## 5. Correctness

### 5.1 Two decoding bugs in upstream

Both were found on real MT8173 decoder output (2026-11-27). In `src/mt21c_util.h` they are
tagged `FIX(...)`.

1. `FIX(k7-raw)`, missing in Chromium and in drm-tests: a chroma half subblock (8x4) with
   k = 7 is stored raw (section 1.4). Golomb-Rice decoding it corrupts that 8x4 V or U area,
   and the U half after a raw V. Fixed in the scalar and in the Neon decoder; in Neon only
   batches that have such a lane take the loop that can read raw values. The same fix for the
   drm-tests converter is `upstream/drm-tests_mt21_converter-k7-raw.patch`.
2. `FIX(sym256)`, in Chromium's Neon path only: `VectorReadGolombRiceSymbol()` narrows the
   unsigned Golomb-Rice value to 8 bits before the sign mapping (`value >> 1`), which drops
   bit 8. Unsigned values of 256 or more (residuals of magnitude 128 or more, at sharp edges
   for one) then decode 128 off. The scalar path is right. The port narrows to 16 bits first
   and shifts there.

### 5.2 On the tablet, inside the decode loop (2026-11-27)

A V4L2 test program decoded each clip on the hardware decoder and converted every frame twice:
with libmt21c (Neon, the clang build) into an NV12 buffer laid out as minigbm lays it out, with
the G_FMT sizeimage as footer basis and the plane lengths checked, and with the drm-tests
scalar converter. Both outputs were compared with `ffmpeg -f framemd5 -pix_fmt yuv420p` and
with each other. H.264 was fed one NAL unit per buffer, which the kernel of that day needed.
The test program is `../../../userspace/tests/video/vdec-test.c` (its `-c libcpu` mode); the
clips are not included.

3,296 of 3,296 conversions match FFmpeg, libmt21c and drm-tests agree on every frame, no
converter error, no kernel message.

| Group | Clips | Frames |
|-------|-------|--------|
| synthetic content (testsrc2, smptehdbars, mandelbrot): H.264 Baseline, Main and High 360p to 2160p (9 x 120 + 60 frames), VP8 720p, one with alt-ref frames (2 x 120), VP9 720p, 1080p and 2160p (2 x 120 + 60) | 15 | 1,680 |
| natural statistics (1/f Perlin clouds in colour, a zooming Mandelbrot blended in, camera pan, temporal grain): H.264 High 1080p and 2160p, VP9 1080p, 2160p and 360p | 5 | 300 |
| sizes that are not a multiple of 64: H.264 854x480 (coded 864) and 1366x768 (coded 1376), VP9 854x480 and 1366x768 (coded 896x512 and 1408x768) | 4 | 240 |
| odd sizes: VP9 853x479, VP9 1279x719, VP8 641x361 (coded 656x384: a stride that is not even a multiple of 32) | 3 | 180 |
| VP9 with 22 inserted show_existing_frame packets, 14 of which show a hidden alt-ref frame again | 1 | 82 |
| fine-grain intra frames, 1080p and 2160p | 2 | 12 |
| all VP9 clips again with coherent (uncached) CAPTURE buffers | 10 | 802 more conversions |

The show_existing_frame clip (one-byte frames that show again the slot a hidden or a shown
frame refreshed) decodes bit-exactly with cached CAPTURE buffers too. The kernel path it
exercises in v7.4-rc3 (`vp9_swap_frm_bufs()` in `vdec_vp9_if.c`: a memcpy through cacheable
mappings, no cache maintenance) is therefore not wrong every time. That does not prove it
safe. The kernel branch of this port has "media: mediatek: vcodec: keep the VP9
show_existing_frame copy coherent"; on kernels without it v4l2_codec2 keeps the VP9 buffers
coherent (section 7).

### 5.3 Subblock statistics of real decoder output

| Frames (visible picture only) | Luma passthrough | Luma k = 1 / 2 / 3 / 4 / 5-7 / 8 (solid) | Chroma halves k = 5 / 6 / 7 (raw) |
|---|---|---|---|
| 27 frames of the synthetic clips | 17,559 | 119,972 / 3,951 / 4,044 / 2,780 / 0 / 708,494 | 541 / 44 / 7 |
| 8 frames: natural H.264 and VP9 1080p x2 and 2160p, grain 1080p and 2160p | 22,794 | 354,094 / 136,468 / 26,303 / 7,790 / 0 / 3,351 | 19 / 0 / 0 |

The 8 frames of the second row convert bit-exactly on the host too (scalar = Neon = FFmpeg).
Natural content looks very different from the synthetic clips: half the luma subblocks need
k = 2 and almost none are solid. But luma k never exceeds 4 in a visible area, so no luma
subblock with k >= 5 from real output exists as a test vector. The first frame of the natural
H.264 2160p clip has 275 luma subblocks with k = 5 to 7, all of them in the 16 rows between the
visible height (2160) and the coded height (2176), which are cropped away and checked by
nothing. They include combinations no valid subblock can have (k = 6 in 16 bytes), so they are
no use as vectors. Of the 12 raw chroma halves found in the frames of the first row, 5 were in
such rows; the table counts the other 7. Luma decoding with k = 5 to 7 stays covered by the
synthetic frame tests against the independent drm-tests converter.

The cropped rows are also why memory safety matters here: libmt21c decodes whole tile rows, and
real hardware output has such malformed subblocks in them.

## 6. Performance on the tablet (2026-11-27)

Conditions, unless a table says otherwise: the clang static build of section 4.2, one thread
pinned with `taskset`, frames dumped from the real decoder, cached source, the tablet at room
temperature with Android idling.

`mt21c-tool` does not use V4L2 buffers. A "cached" source or destination is ordinary memory,
which stands in for an MMAP buffer allocated with `V4L2_MEMORY_FLAG_NON_COHERENT`. An uncached
one (`--src-nc`, `--dst-nc`) is a DRM dumb buffer, write-combined (WC), which is the memory
type of both a coherent MMAP buffer and a gralloc buffer on this device. The V4L2 runs of
section 5.2 agree with the tool: there the conversion of a VP9 1080p frame took 12.78 ms from
cached and 15.37 ms from coherent buffers.

### 6.1 One thread

| Frame | One A72 (cpu2, 2.1 GHz) | One A53 (cpu0, 1.7 GHz) |
|---|---|---|
| 640x360 (H.264) | 1.8 ms | 2.9 ms |
| 1280x720 (VP8, VP9) | 5.7-6.0 ms | 11.6-11.8 ms |
| 1920x1080 synthetic (H.264, VP9) | 12.8-13.1 ms (160 Mpx/s) | 26.1-26.3 ms (79 Mpx/s) |
| 1920x1080 natural (H.264, VP9) | 12.4-13.2 ms | 25.7-27.0 ms |
| 1920x1080 grain (worst case) | 13.7-14.0 ms | 27.7-28.0 ms |
| 3840x2160 synthetic | 50.8-51.5 ms | 112.6-114.9 ms |
| 3840x2160 natural | 52.5-53.5 ms | 117.5-118.5 ms |
| 3840x2160 grain | 53.5-55.1 ms | 121.6-122.4 ms |
| Chromium's perf-test frame (1920x1088, k = 1) | 13.75 ms (152 Mpx/s; Chromium claims 156) | 28.2 ms |

- Content hardly matters: natural and grain frames cost 0 to 8 % more than the synthetic ones.
  The Golomb-Rice path for k = 1 is the vectorised common case either way.
- A write-combined destination costs nothing (within 1 to 2 % of a cached one): rows are
  written front to back.
- GCC is about 25 % slower than clang on the same code (16.5 against 13.1 ms at 1080p).
- An uncached source (a coherent MMAP buffer): +18 to 23 % on an A72 (1080p 15.4-15.6 ms,
  2160p 60.9-65.0 ms), +30 to 40 % on an A53 (1080p 34-36 ms). That is far from the "several
  times slower" of the bit-by-bit scalar converter of drm-tests, which in the runs of section
  5.2 took 437 ms from uncached against 66 ms from cached buffers at 1080p: libmt21c reads each
  subblock once, with 16-byte loads.

### 6.2 Threads

WC destination, strips of one tile row.

| Frame | 2 threads on cpu2 and cpu3 (A72s) | 4 threads on cpu0, 1, 4, 5 (A53s) | 4 threads on cpu0-3 | 6 threads, all cores |
|---|---|---|---|---|
| 1920x1080 | 6.7 ms | 7.3 ms | 4.9 ms | 3.9-4.0 ms |
| 3840x2160 | 26.0 ms | 30.4 ms | 18.2 ms | 15.5 ms |

Scaling is near-linear. Towards the end of these runs the thermal governor capped the A72s at
507 MHz (cpu-thermal at 62 C), and natural 1080p on the two A72s then took 18.6 ms:
`power_allocator` throttles hard and early.

### 6.3 Sustained, paced like a player

`mt21c-tool sustain`, natural content, WC destination.

| Run (300 s) | Frames | Mean / p95 / max ms | Late | Duty | Clock, temperature at the end |
|---|---|---|---|---|---|
| 1080p30, 1 thread, one A72 | 9,000 at 30.0 fps | 18.4 / 19.9 / 23.7 | 0 | 55 % | schedutil holds cpu2 at 1.2-1.4 GHz; 48 C |
| 1080p30, 1 thread, one A53 | 9,000 at 30.0 fps | 25.6 / 25.9 / 37.5 | 14 (0.16 %) | 77 % | cpu0 at 1.7 GHz; 47 C |
| 2160p30, 2 threads, both A72s | 8,301 = 27.7 fps | 32.4 / 45.3 / 81.8 | 2,923 (35 %) | 90 % | late frames from 20 s on; the governor cut the A72 limit 2.1 -> 1.8 -> 1.6 -> 1.4 -> 1.2 -> 1.0 GHz; cpu-thermal up to 86 C |
| 2160p30, 4 threads, four A53s | 8,993 at 30.0 fps | 31.4 / 31.9 / 43.6 | 74 (0.8 %) | 94 % | A53s at 1.7 GHz throughout; up to 70 C; no headroom at all |
| VP9 1080p30, uncached source, 1 thread, one A72 (120 s) | 3,600 at 30.0 fps | 19.7 / 19.7 / 24.1 | 0 | 59 % | cpu2 at 1.6 GHz; 52 C |

The 1080p A72 run started right after the multi-thread runs, at 58 C, and cooled to 48 C while
converting. The 14 late frames of the A53 run came in one window of 10 seconds (background
activity); the rest of the run had none.

### 6.4 What follows for the thread count

v4l2_codec2 picks the number of converter threads from the coded area (`threadsForArea()` in
its `Mt21Converter.cpp`): one below 1280x720 for a cached source and two for an uncached one,
two from 1280x720 up to 2048x1088, four above.

- 1080p30 fits in one core of either kind, with no thermal trouble. Two threads leave margin
  for 1080p60, for an uncached source and for the scheduler putting the decoder thread on an
  A53.
- 720p gets two threads as well. One A72 converts a 720p frame in about 6 ms at 2.1 GHz, but
  with the A72s capped at 507 MHz, as seen at only 62 C in section 6.2, a 720p frame takes
  about 24 ms: more than the 16.7 ms slot of the 1280x720 at 60 fps that the codec list
  offers. An A53 needs about 14 ms for an uncached 720p frame at full clock.
- 720p60 with the real decoder through MediaCodec, paced at 60 fps, 660 s for each codec: VP9
  39,600 frames with 3 late and none dropped, VP8 39,600 frames with none late or dropped,
  cpu-thermal at 39 to 46 C, the limit of the A72s never lowered. The room was cool; the case
  of 62 C and 507 MHz did not occur in these runs.
- 2160p30 is not sustainable on two A72s (27.7 fps, 35 % late, the A72s throttled to 1.0 GHz
  at 86 C) and takes 94 % of the four A53s. The hardware alone decodes 2160p at 39 (VP9) to
  47 (H.264) fps. The codec list offers decoding up to 1920x1920
  (`../codec2/media_codecs_v4l2_c2.xml`): 4K decodes under Android but does not keep up, at
  about 24 frames per second.
- An uncached (coherent) source still converts 1080p30 on one A72 with no late frame (19.7 ms,
  59 % duty).

On the screen, with the GPU rendering stack (2026-11-28): 1080p30 plays at full rate (1785 to
1799 of 1801 frames shown), 720p60 does not yet (3260 of 3601 frames shown in one run, down to
half in others). That is the whole path with composition, not the converter alone.

## 7. Use in v4l2_codec2

The series in `../../source-patches/external-v4l2_codec2/` (23 patches on `6685af1c6546` of
LineageOS 24's `external/v4l2_codec2`) adds an MT21C mode to `V4L2Decoder` and a
`Mt21Converter` class that wraps libmt21c. Its first patch has the mode; later ones change the
output layout and the buffer count and follow mtk-vcodec's key frame rules. What concerns the
converter:

- The mode. When the decoder offers MT21C and no linear format, `V4L2Decoder` owns the CAPTURE
  buffers (MMAP), converts each dequeued frame into the Codec2 block and queues the buffer
  again. Secure playback is refused.
- No CAPTURE buffer before the first SOURCE_CHANGE. `setupInitialOutput()` only sets the MT21C
  format. There is no initial EOS buffer: on mtk-vcodec a buffer queued that early (64x64,
  4 KiB + 2 KiB) became the decode target of the first frame. `noStreamYet()` replaces the test
  for the EOS buffer. A drain with every input dequeued and no stream yet completes at once,
  whatever `mPendingDRC` says: mtk-vcodec keeps the input that carries the stream header queued
  until CAPTURE exists, so an empty input queue means the driver found no header (a key frame
  it refused: corrupt, or a size or profile it does not decode). A drain after a key frame
  waits in `pumpDecodeRequest()` until `changeResolution()` posts it again. The device poller
  does not spin meanwhile: with no buffers to poll it only waits for events, and while OUTPUT
  buffers are queued the m2m poll reports no error.
- `flush()` handles a pending resolution change. After both STREAMOFFs (the CAPTURE one makes
  mtk-vcodec switch to the new geometry, `vb2ops_vdec_stop_streaming()`), it dequeues the event
  queue; a resolution change found there, or a deferred one, runs `changeResolution()` instead
  of queueing the old buffers again.
- DECODER_CMD START goes out when the LAST buffer of a drain is dequeued. Until START, vb2
  reports the CAPTURE queue readable and DQBUF fails with EPIPE, so waiting for the pending
  conversions first would make the device poller and the decoder thread loop at full speed.
  Only the drain callback and the move to Idle wait for the conversions; `pumpDecodeRequest()`
  queues nothing while Draining.
- Footer basis from sizeimage. `Mt21Converter::configure()` receives the G_FMT format after
  every allocation; `convert()` passes `plane_fmt[i].sizeimage` as the basis and the plane
  lengths as `y_buf_len` and `uv_buf_len`, and refuses short buffers.
- Cached or coherent CAPTURE buffers are a run-time choice:
  `ro.vendor.v4l2_codec2.mt21c.cached_capture` = `auto` (the default: cached except VP9), `all`
  or `none`, which `vendor.v4l2_codec2.mt21c.cached_capture` overrides. Cached buffers make the
  conversion about 20 % faster (section 6.1). `auto` leaves VP9 coherent for kernels whose
  show_existing_frame copy is not coherent (section 5.2). The kernel branch of this port has
  the fix, and the device tree sets `all` (`../full.mk`).
- `V4L2_BUF_FLAG_NO_CACHE_CLEAN` on every CAPTURE QBUF of a cached buffer (new
  `V4L2WritableBufferRef::addFlags()`): the CPU never writes MT21C, so the clean of up to
  12 MiB per QBUF is skipped; vb2 still invalidates at DQBUF.
- The thread count follows the resolution (section 6.4) unless
  `ro.vendor.v4l2_codec2.mt21c.threads` gives one (1 to 6). The libmt21c instance is created
  anew when the count changes at a resolution change.
- Buffer count: the DPB (`V4L2_CID_MIN_BUFFERS_FOR_CAPTURE`) + 4 up to 2048x1088, + 3 above,
  where a buffer is 12 MiB, counted from the format read after the CAPTURE STREAMOFF and S_FMT
  of a resolution change. The slack also covers the stale DPB size of v7.4-rc3 after a
  resolution change that keeps one dimension (`mtk_vcodec_dec_stateful.c:256` has `||` where
  `&&` is meant; fixed on the kernel branch by "media: mediatek: vcodec: refresh the DPB size
  on every resolution change").
- Output layout. `ro.vendor.v4l2_codec2.mt21c.output_format` = `yv12` (the default) or `nv12`.
  SwiftShader, the software rendering stack, cannot sample NV12 gralloc buffers, so the blocks
  are YV12 there; with the GPU stack they are NV12, which costs two texture fetches per pixel
  instead of three (19 ms instead of 27 ms of GPU time for a 1080p frame drawn at 1536x864).
  `../init.cappu.rc` sets the property for the stack in use. libmt21c writes either layout
  directly.
- H.264 needs `ro.vendor.v4l2_codec2.mt21c.h264=true`: `maybeEnableMt21Mode()` refuses H.264
  otherwise, because the MT8173 firmware takes one NAL unit per call while v4l2_codec2 queues
  access units. The kernel branch splits access units in the driver ("media: mediatek: vcodec:
  decode H.264 access units NAL unit by NAL unit"), and the device tree sets the property.
- The properties are `ro.vendor.v4l2_codec2.mt21c.` followed by `converter`, `threads`,
  `cached_capture`, `h264` or `output_format`.
- The `Mt21Converter` interface: `captureMemory()`, `readsOnCpu()`, `outputUsage()`,
  `configure(format, visibleRect, cachedSource)`, `convert(src, dst)`. A converter on the MDP
  (mtk-mdp) would implement it asynchronously. It is not implemented: it needs kernel fixes
  that are not in mainline (the single-plane NV12 format of mtk-mdp, power for the SMI larb the
  MDP firmware writes through, and the handling of late VPU replies), and it should be selected
  only after a start-up conversion compared against the CPU converter.

Buffer flow:

```
OUTPUT (bitstream, DMABUF)  ->  mtk-vcodec-dec  ->  CAPTURE: MT21C, MMAP, cached or coherent,
                                                    DPB + 3 or 4 buffers owned by V4L2Decoder
serviceDeviceTask(): DQBUF -> mPendingMt21Frames
processPendingMt21Frames(): needs a Codec2 block fetched ahead (YV12 or NV12, CPU_WRITE usage)
    Mt21Converter::convert() on the decoder thread (+ workers), QBUF the MT21C buffer back,
    mOutputCb(frame)
```

The conversion overlaps the hardware decoding the next frame, since the other CAPTURE buffers
stay queued.

What the mode needs from the kernel, all of it on the kernel branch of this port and none of it
in v7.4-rc3:

- After a source change the decoder decodes nothing until CAPTURE has been set up again
  (STREAMOFF, or STREAMON for the first one), so a buffer queued for the old format is never a
  decode target ("media: mediatek: vcodec: wait for new CAPTURE buffers after a resolution
  change"). Buffers queued after that are checked against the new sizeimage when they are
  queued.
- v4l2_codec2's input buffers are cached DMABUFs from the system dma-buf heap, and the VP9
  driver of v7.4-rc3 moves the sub-frames of a super frame inside that buffer with a CPU memcpy
  and no cache maintenance: from such buffers 2 of 110 frames of a 720p stream came out right.
  With "media: mediatek: vcodec: decode VP9 sub-frames from a buffer of the driver's" the
  stream is bit-exact.
- The two fixes named above: the coherent show_existing_frame copy, which makes
  `cached_capture=all` safe for VP9, and H.264 access units.

Memory: a VP9 1080p stream holds (9 + 4) x 3 MiB of MT21C buffers besides its Codec2 blocks.
The input buffers are 4 MB each up to 1080p, and two decoders may run at once.

State under Android (2026-11-28): the decoders run as `c2.v4l2.avc.decoder`,
`c2.v4l2.vp8.decoder` and `c2.v4l2.vp9.decoder` through the AIDL Codec2 service
(`media.c2.hal.selection=aidl`). 79 of 82 runs of a test corpus through MediaCodec are
bit-exact; the three misses are odd picture sizes in byte-buffer mode, which the software
decoders miss too. The hardware VP8 decoder is ranked behind libvpx.

## 8. Files

| Path | What |
|------|------|
| `include/mt21c.h` | public API |
| `src/mt21c_util.h` | port of Chromium's `mt21_util.h` (scalar and Neon decoder) |
| `src/mt21c.c` | frame driver: footers, strips, subblock sorting, detiling, thread pool |
| `test/mt21c_test.c` | Chromium's unit tests (ported) and the frame tests |
| `test/mt21c_synth.c`, `test/mt21c_synth.h` | synthetic MT21C encoder |
| `test/mt21c_real_vectors.h` | regression subblocks cut from real decoder output |
| `test/ref/drm-tests_mt21_converter_k7raw.c`, `test/ref/pixel_formats/mt21_converter.h` | drm-tests reference converter with the k = 7 fix (tests only) |
| `tools/mt21c-tool.c` | convert, bench, synth, sustain |
| `upstream/` | unmodified upstream sources, the k = 7 patch for drm-tests and the ChromiumOS licence |
| `Android.bp` | Soong modules |
| `LICENSE`, `NOTICE`, `UPSTREAM` | licence, notice, exact upstream revisions |
