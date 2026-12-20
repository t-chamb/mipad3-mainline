/*
 * MT21C (MediaTek MT8173 compressed, 16x32-tiled, two-plane YUV 4:2:0) to
 * NV12 converter. Standalone C port of Chromium's MT21 decompressor
 * (media/gpu/v4l2/mt21/, BSD licence, see LICENSE, NOTICE and UPSTREAM).
 *
 * Copyright 2023 The Chromium Authors (decompression algorithm, from
 *   media/gpu/v4l2/mt21/mt21_decompressor.h)
 * Copyright (C) 2026 The LineageOS Project (this interface; modified from the
 *   upstream file, see the change list in src/mt21c.c)
 * Use of this source code is governed by a BSD-style license that can be
 * found in the LICENSE file.
 *
 * MT21C layout, as produced by the mt8173 mtk-vcodec decoder (V4L2 fourcc
 * 'MT21', V4L2_PIX_FMT_MT21C, two memory planes):
 *   - plane 0 (Y) and plane 1 (CbCr interleaved, half height) are split into
 *     16x32 (Y) / 16x16 (CbCr) byte tiles stored tile row by tile row; the
 *     tile row stride is bytesperline (= coded width, multiple of 16);
 *   - every tile is a column of 128-byte blocks (16x8), every block holds two
 *     16x4 subblocks, each either Golomb-Rice coded (16, 32 or 48 bytes) or
 *     raw (64 bytes, "passthrough");
 *   - a footer of 2-bit subblock sizes sits at the start of the last page of
 *     the Y buffer and at the start of the last half page of the CbCr buffer.
 * The compression is lossless: the output is bit-exact with the decoder's
 * reconstruction.
 */
#ifndef MT21C_H_
#define MT21C_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT21C_VERSION "1.2.0"

/* Footer offset: derive it from the plane buffer length (Chromium rule). */
#define MT21C_FOOTER_AUTO ((size_t)-1)

typedef struct mt21c_converter mt21c_converter;

/* Flags for mt21c_set_flags(). */
#define MT21C_FLAG_SCALAR_ONLY 0x1u /* never use the Neon path (testing) */

/*
 * One decoded MT21C frame, as the two CAPTURE planes of mtk-vcodec-dec.
 *
 * y_len / uv_len are the plane sizes the decoder wrote the frame against:
 * the CAPTURE format's plane_fmt[i].sizeimage from G_FMT, which is the
 * firmware's fb_sz[i] (mtk_vcodec_dec_stateful.c hands the firmware only
 * fb_sz, never the vb2 plane length). The hardware puts each plane's footer
 * at the end of that size, so it is the footer basis. Do NOT pass the vb2
 * plane length (v4l2_plane.length): it is only equal to sizeimage for MMAP
 * buffers from REQBUFS. CREATE_BUFS with a larger size, and DMABUF buffers
 * (length = dmabuf size), are longer, and a basis that is 4 KiB or more too
 * large reads the footer from the wrong page: garbage pixels, no error.
 * Only bytes [0, y_len) and [0, uv_len) are read.
 *
 * y_buf_len / uv_buf_len are the mapped lengths of the planes
 * (v4l2_plane.length). They are optional (0 = not checked); when given, the
 * conversion fails with -EINVAL unless y_buf_len >= y_len and
 * uv_buf_len >= uv_len, i.e. unless the buffer can hold a frame of the
 * current format (a buffer from before a resolution change cannot).
 */
struct mt21c_src {
  const uint8_t* y;    /* plane 0 mapping (CPU-readable, ideally cached) */
  size_t y_len;        /* plane 0 sizeimage (G_FMT) = footer basis, see above */
  const uint8_t* uv;   /* plane 1 mapping */
  size_t uv_len;       /* plane 1 sizeimage (G_FMT) = footer basis */
  unsigned stride;     /* bytesperline of both planes = coded width; %16 == 0 */
  unsigned coded_height; /* V4L2 format height of plane 0; %32 == 0 */
  size_t y_footer;     /* footer byte offset in plane 0, or MT21C_FOOTER_AUTO */
  size_t uv_footer;    /* footer byte offset in plane 1, or MT21C_FOOTER_AUTO */
  size_t y_buf_len;    /* plane 0 mapped length (v4l2_plane.length), 0 = unchecked */
  size_t uv_buf_len;   /* plane 1 mapped length, 0 = unchecked */
};

/*
 * Destination: NV12 (|uv| set), or planar chroma (|uv| NULL, |u| and |v| set:
 * I420, YV12 or any other three-plane 4:2:0 layout). Planar chroma costs the
 * same: the CbCr pairs are split while the tiles are copied out.
 */
struct mt21c_dst {
  uint8_t* y;          /* luma, width x height bytes used */
  size_t y_stride;     /* >= width */
  uint8_t* uv;         /* NV12 CbCr, ((width+1)&~1) x (height+1)/2 bytes used */
  size_t uv_stride;    /* >= (width + 1) & ~1 */
  uint8_t* u;          /* planar Cb, (width+1)/2 x (height+1)/2 bytes used */
  size_t u_stride;     /* >= (width + 1) / 2 */
  uint8_t* v;          /* planar Cr, same size */
  size_t v_stride;     /* >= (width + 1) / 2 */
};

/*
 * Create a converter. |nthreads| is the number of threads one conversion may
 * use, the calling thread included; 0 and 1 mean "the caller only" (no
 * threads are created). Worker threads are created once and sleep between
 * frames. The library never changes CPU affinity or priority.
 * Returns NULL on allocation failure.
 */
mt21c_converter* mt21c_create(unsigned nthreads);
void mt21c_destroy(mt21c_converter* c);

/* Tile rows (32 luma lines) per work item; default 2. */
void mt21c_set_strip_rows(mt21c_converter* c, unsigned tile_rows);
void mt21c_set_flags(mt21c_converter* c, unsigned flags);

/*
 * Convert the top-left |width| x |height| pixels of one MT21C frame into
 * NV12. Only the tile rows covering |height| are decompressed. The source is
 * only read and the destination only written (rows are written linearly, so
 * write-combined destinations such as gralloc/dumb buffers are fine).
 * Not reentrant per converter: use one converter per decoder instance.
 * Returns 0, or -EINVAL for inconsistent geometry or footer placement, or
 * -ENOMEM.
 */
int mt21c_convert(mt21c_converter* c,
                  const struct mt21c_src* src,
                  const struct mt21c_dst* dst,
                  unsigned width,
                  unsigned height);

/*
 * Flat form of mt21c_convert() with automatic footer placement.
 * src_y_sizeimage / src_uv_sizeimage are the CAPTURE format's sizeimage of
 * each plane (the footer basis, see struct mt21c_src); the mappings must be
 * at least that long.
 */
int mt21c_to_nv12(mt21c_converter* c,
                  const uint8_t* src_y, size_t src_y_sizeimage,
                  const uint8_t* src_uv, size_t src_uv_sizeimage,
                  unsigned src_stride, unsigned src_coded_height,
                  uint8_t* dst_y, size_t dst_y_stride,
                  uint8_t* dst_uv, size_t dst_uv_stride,
                  unsigned width, unsigned height);

/*
 * Footer offset that MT21C_FOOTER_AUTO resolves to (chroma: 0 = Y, 1 = CbCr),
 * for a plane of |sizeimage| bytes. Returns MT21C_FOOTER_AUTO if |sizeimage|
 * is too small for the coded size.
 */
size_t mt21c_footer_offset(unsigned stride, unsigned coded_height,
                           size_t sizeimage, int chroma);

/* Minimum plane buffer lengths for a coded size (as ChromiumOS drm-tests). */
size_t mt21c_min_y_len(unsigned stride, unsigned coded_height);
size_t mt21c_min_uv_len(unsigned stride, unsigned coded_height);

/* 1 if this build has the Neon path. */
int mt21c_have_neon(void);

#ifdef __cplusplus
}
#endif

#endif /* MT21C_H_ */
