// Copyright 2023 The Chromium Authors
// Copyright (C) 2026 The LineageOS Project (modifications listed below)
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MODIFIED FILE. Frame-level MT21C -> NV12 driver. Port of Chromium's
// media/gpu/v4l2/mt21/mt21_decompressor.cc (see ../UPSTREAM; the unmodified
// file is ../upstream/mt21_decompressor.cc), reworked for a standalone
// library:
//   * no Chromium base/, gfx/ or libyuv dependencies (the detiler is local);
//   * source stride (bytesperline) and coded height, destination strides and
//     the visible size are parameters, and only the tile rows that cover the
//     visible height are decompressed;
//   * upstream decompresses a whole plane (one quarter of the frame per
//     thread) into a frame-sized pivot and then detiles it; this driver
//     decompresses a strip of N tile rows (Y and CbCr) into a small pivot that
//     stays in L2, then detiles that strip straight into the destination;
//   * upstream runs exactly four threads pinned with sched_setaffinity() to
//     MT8173's two A53s (CbCr) and two A72s (Y). This driver runs a
//     configurable number of unpinned threads that take strips from a shared
//     counter (the caller works too), and never changes affinity, so it needs
//     nothing beyond the default media.c2 seccomp policy;
//   * scalar decoding reads through a zero-padded copy near the end of a
//     plane buffer, so malformed input cannot read past the buffer;
//   * the footer basis is the plane's sizeimage (the size the decoder
//     firmware wrote the frame against), passed separately from the optional
//     mapped buffer length, and every footer offset is range-checked without
//     arithmetic that can wrap;
//   * the chroma can also be written planar (I420/YV12), split while it is
//     detiled.
// The per-strip decompression (bin, passthrough copy, 16-lane Neon batches,
// scalar remainder) is upstream's MT21ToMM21().

#include "mt21c.h"

#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "mt21c_util.h"

#define ALIGN_UP(x, a) (((x) + (a)-1) / (a) * (a))

// Bytes the scalar bit reader may touch past the start of a subblock when the
// bitstream is malformed (64 symbols of at most 22 bits, plus the 64-bit
// look-ahead, rounded up to rows).
#define SCALAR_READ_MARGIN 256

struct mt21c_converter;

struct worker {
  struct mt21c_converter* owner;
  uint8_t* pivot;          // one strip of MM21 (Y size; CbCr reuses it)
  MT21Subblock* bins;      // bin storage for one strip
  size_t bins_cap;
  uint8_t* scratch;        // kMT21ScratchMemorySize, 16-byte aligned
  pthread_t thread;
};

struct job {
  struct mt21c_src src;
  struct mt21c_dst dst;
  const uint8_t* y_footer;
  const uint8_t* uv_footer;
  unsigned width, height;
  unsigned tile_rows;   // tile rows to decompress
  unsigned strip_rows;  // tile rows per item
  unsigned n_items;
};

struct mt21c_converter {
  GolombRiceTableEntry* symbol_cache;
  unsigned nthreads;  // workers[] entries (allocated)
  unsigned nstarted;  // worker threads running (workers[1..nstarted])
  unsigned strip_rows;
  unsigned flags;
  struct worker* workers;  // [0] is the calling thread
  size_t sized_strip_bytes;

  pthread_mutex_t mu;
  pthread_cond_t cv_start;
  pthread_cond_t cv_done;
  unsigned generation;
  unsigned busy;  // workers still in the current generation
  int shutdown;
  atomic_uint next_item;
  struct job job;
};

static void free_worker_buffers(struct worker* w) {
  free(w->pivot);
  free(w->bins);
  w->pivot = NULL;
  w->bins = NULL;
  w->bins_cap = 0;
}

static int size_workers(mt21c_converter* c, unsigned stride,
                        unsigned strip_rows) {
  size_t strip_bytes = (size_t)stride * kMT21TileHeight * strip_rows;
  if (strip_bytes <= c->sized_strip_bytes)
    return 0;
  for (unsigned i = 0; i < c->nthreads; i++) {
    struct worker* w = &c->workers[i];
    free_worker_buffers(w);
    w->pivot = aligned_alloc(64, ALIGN_UP(strip_bytes, 64));
    w->bins_cap = strip_bytes / kMT21SubblockSize;
    w->bins = malloc(w->bins_cap * sizeof(MT21Subblock));
    if (!w->pivot || !w->bins) {
      free_worker_buffers(w);
      c->sized_strip_bytes = 0;
      return -ENOMEM;
    }
  }
  c->sized_strip_bytes = strip_bytes;
  return 0;
}

static inline void decompress_scalar(MT21Subblock sb, int chroma,
                                     const uint8_t* src_end,
                                     const GolombRiceTableEntry* cache) {
  uint8_t padded[SCALAR_READ_MARGIN] __attribute__((aligned(16)));
  if ((size_t)(src_end - sb.src) < SCALAR_READ_MARGIN) {
    memset(padded, 0, sizeof(padded));
    memcpy(padded, sb.src, sb.len);
    sb.src = padded;
  }
  if (chroma)
    DecompressSubblockHelperUV(sb, cache);
  else
    DecompressSubblockHelperY(sb, cache);
}

// Upstream MT21ToMM21() for tile rows [tr0, tr1) of one plane, into |pivot|.
static void decompress_strip(const mt21c_converter* c, struct worker* w,
                             int chroma, const uint8_t* src, size_t src_len,
                             const uint8_t* footer, unsigned stride,
                             unsigned tr0, unsigned tr1) {
  const size_t tile_row_bytes =
      (size_t)stride * (chroma ? kMT21TileHeight / 2 : kMT21TileHeight);
  const size_t start = tr0 * tile_row_bytes;
  const size_t end = tr1 * tile_row_bytes;
  const uint8_t* src_end = src + src_len;
  MT21SubblockBins bins = {w->bins, w->bins_cap, 0, 0};

  for (size_t off = start; off < end; off += kMT21BlockSize) {
    BinSubblocks(src + off, footer, w->pivot + (off - start),
                 off / kMT21BlockSize, &bins);
  }

  // Handle high-entropy passthrough subblocks.
  for (size_t i = 0; i < bins.n_passthrough; i++) {
    const MT21Subblock* sb = &bins.list[bins.capacity - 1 - i];
    memcpy(sb->dest, sb->src, kMT21SubblockSize);
  }

  size_t i = 0;
#if MT21C_HAVE_NEON
  // Vector decompress as many blocks as possible.
  if (!(c->flags & MT21C_FLAG_SCALAR_ONLY)) {
    if (chroma) {
      for (; i + kNumOutputLanes - 1 < bins.n_compressed;
           i += kNumOutputLanes)
        VectorDecompressSubblockHelperUV(bins.list, (int)i, w->scratch);
    } else {
      for (; i + kNumOutputLanes - 1 < bins.n_compressed;
           i += kNumOutputLanes)
        VectorDecompressSubblockHelperY(bins.list, (int)i, w->scratch);
    }
  }
#else
  (void)c;
#endif
  // Scalar decompress the remainder.
  for (; i < bins.n_compressed; i++)
    decompress_scalar(bins.list[i], chroma, src_end, c->symbol_cache);
}

// MM21 strip -> linear rows. |pivot| holds tile rows starting at image row
// |row0|; rows [row0, row1) are written.
static void detile_strip(const uint8_t* pivot, unsigned stride,
                         unsigned tile_h, unsigned row0, unsigned row1,
                         uint8_t* dst, size_t dst_stride, unsigned row_bytes) {
  const size_t tile_bytes = (size_t)kMT21TileWidth * tile_h;
  const unsigned full = row_bytes / kMT21TileWidth;
  const unsigned rem = row_bytes % kMT21TileWidth;
  for (unsigned r = row0; r < row1; r++) {
    const unsigned rr = r - row0;
    const uint8_t* s = pivot + (size_t)(rr / tile_h) * stride * tile_h +
                       (rr % tile_h) * kMT21TileWidth;
    uint8_t* d = dst + (size_t)r * dst_stride;
    unsigned t = 0;
#if MT21C_HAVE_NEON
    for (; t + 4 <= full; t += 4) {
      uint8x16_t a = vld1q_u8(s);
      uint8x16_t b = vld1q_u8(s + tile_bytes);
      uint8x16_t e = vld1q_u8(s + 2 * tile_bytes);
      uint8x16_t f = vld1q_u8(s + 3 * tile_bytes);
      vst1q_u8(d, a);
      vst1q_u8(d + 16, b);
      vst1q_u8(d + 32, e);
      vst1q_u8(d + 48, f);
      s += 4 * tile_bytes;
      d += 64;
    }
#endif
    for (; t < full; t++) {
      memcpy(d, s, kMT21TileWidth);
      s += tile_bytes;
      d += kMT21TileWidth;
    }
    if (rem)
      memcpy(d, s, rem);
  }
}

// Like detile_strip() for the chroma plane, into planar Cb and Cr:
// |pairs| CbCr pairs per row, split while they are copied out of the tiles.
static void detile_strip_planar(const uint8_t* pivot, unsigned stride,
                                unsigned tile_h, unsigned row0, unsigned row1,
                                uint8_t* dst_u, size_t u_stride, uint8_t* dst_v,
                                size_t v_stride, unsigned pairs) {
  const size_t tile_bytes = (size_t)kMT21TileWidth * tile_h;
  const unsigned per_tile = kMT21TileWidth / 2;
  const unsigned full = pairs / per_tile;
  const unsigned rem = pairs % per_tile;
  for (unsigned r = row0; r < row1; r++) {
    const unsigned rr = r - row0;
    const uint8_t* s = pivot + (size_t)(rr / tile_h) * stride * tile_h +
                       (rr % tile_h) * kMT21TileWidth;
    uint8_t* du = dst_u + (size_t)r * u_stride;
    uint8_t* dv = dst_v + (size_t)r * v_stride;
    unsigned t = 0;
#if MT21C_HAVE_NEON
    for (; t + 2 <= full; t += 2) {
      uint8x8x2_t a = vld2_u8(s);
      uint8x8x2_t b = vld2_u8(s + tile_bytes);
      vst1q_u8(du, vcombine_u8(a.val[0], b.val[0]));
      vst1q_u8(dv, vcombine_u8(a.val[1], b.val[1]));
      s += 2 * tile_bytes;
      du += 2 * per_tile;
      dv += 2 * per_tile;
    }
#endif
    for (; t < full; t++) {
      for (unsigned k = 0; k < per_tile; k++) {
        du[k] = s[2 * k];
        dv[k] = s[2 * k + 1];
      }
      s += tile_bytes;
      du += per_tile;
      dv += per_tile;
    }
    for (unsigned k = 0; k < rem; k++) {
      du[k] = s[2 * k];
      dv[k] = s[2 * k + 1];
    }
  }
}

static void run_item(mt21c_converter* c, struct worker* w, unsigned item) {
  const struct job* j = &c->job;
  const unsigned tr0 = item * j->strip_rows;
  unsigned tr1 = tr0 + j->strip_rows;
  if (tr1 > j->tile_rows)
    tr1 = j->tile_rows;
  const unsigned stride = j->src.stride;

  // Luma.
  decompress_strip(c, w, 0, j->src.y, j->src.y_len, j->y_footer, stride, tr0,
                   tr1);
  unsigned row0 = tr0 * kMT21TileHeight;
  unsigned row1 = tr1 * kMT21TileHeight;
  if (row1 > j->height)
    row1 = j->height;
  detile_strip(w->pivot, stride, kMT21TileHeight, row0, row1, j->dst.y,
               j->dst.y_stride, j->width);

  // Chroma (same image rows, half the lines).
  decompress_strip(c, w, 1, j->src.uv, j->src.uv_len, j->uv_footer, stride,
                   tr0, tr1);
  const unsigned uv_rows = (j->height + 1) / 2;
  row0 = tr0 * (kMT21TileHeight / 2);
  row1 = tr1 * (kMT21TileHeight / 2);
  if (row1 > uv_rows)
    row1 = uv_rows;
  if (j->dst.uv)
    detile_strip(w->pivot, stride, kMT21TileHeight / 2, row0, row1, j->dst.uv,
                 j->dst.uv_stride, (j->width + 1) & ~1u);
  else
    detile_strip_planar(w->pivot, stride, kMT21TileHeight / 2, row0, row1,
                        j->dst.u, j->dst.u_stride, j->dst.v, j->dst.v_stride,
                        (j->width + 1) / 2);
}

static void drain_items(mt21c_converter* c, struct worker* w) {
  for (;;) {
    unsigned item = atomic_fetch_add_explicit(&c->next_item, 1,
                                              memory_order_relaxed);
    if (item >= c->job.n_items)
      break;
    run_item(c, w, item);
  }
}

static void* worker_main(void* arg) {
  struct worker* w = arg;
  mt21c_converter* c = w->owner;
  unsigned seen = 0;
  pthread_mutex_lock(&c->mu);
  for (;;) {
    while (!c->shutdown && c->generation == seen)
      pthread_cond_wait(&c->cv_start, &c->mu);
    if (c->shutdown)
      break;
    seen = c->generation;
    pthread_mutex_unlock(&c->mu);

    drain_items(c, w);

    pthread_mutex_lock(&c->mu);
    if (--c->busy == 0)
      pthread_cond_signal(&c->cv_done);
  }
  pthread_mutex_unlock(&c->mu);
  return NULL;
}

mt21c_converter* mt21c_create(unsigned nthreads) {
  if (nthreads == 0)
    nthreads = 1;
  if (nthreads > 64)
    nthreads = 64;
  mt21c_converter* c = calloc(1, sizeof(*c));
  if (!c)
    return NULL;
  c->nthreads = nthreads;
  c->strip_rows = 2;
  c->symbol_cache = malloc(sizeof(GolombRiceTableEntry) * kGolombRiceCacheSize);
  c->workers = calloc(nthreads, sizeof(struct worker));
  if (!c->symbol_cache || !c->workers) {
    free(c->symbol_cache);
    free(c->workers);
    free(c);
    return NULL;
  }
  PopulateGolombRiceCache(c->symbol_cache);
  pthread_mutex_init(&c->mu, NULL);
  pthread_cond_init(&c->cv_start, NULL);
  pthread_cond_init(&c->cv_done, NULL);
  for (unsigned i = 0; i < nthreads; i++) {
    struct worker* w = &c->workers[i];
    w->owner = c;
    w->scratch = aligned_alloc(16, kMT21ScratchMemorySize);
    if (!w->scratch)
      goto fail;
    // Defined contents for the red zones (only malformed input reads them).
    memset(w->scratch, 0, kMT21ScratchMemorySize);
  }
  for (unsigned i = 1; i < nthreads; i++) {
    if (pthread_create(&c->workers[i].thread, NULL, worker_main,
                       &c->workers[i]) != 0)
      goto fail;
    c->nstarted = i;
  }
  return c;
fail:
  mt21c_destroy(c);
  return NULL;
}

void mt21c_destroy(mt21c_converter* c) {
  if (!c)
    return;
  pthread_mutex_lock(&c->mu);
  c->shutdown = 1;
  pthread_cond_broadcast(&c->cv_start);
  pthread_mutex_unlock(&c->mu);
  for (unsigned i = 1; i <= c->nstarted; i++)
    pthread_join(c->workers[i].thread, NULL);
  for (unsigned i = 0; i < c->nthreads; i++) {
    free_worker_buffers(&c->workers[i]);
    free(c->workers[i].scratch);
  }
  pthread_cond_destroy(&c->cv_done);
  pthread_cond_destroy(&c->cv_start);
  pthread_mutex_destroy(&c->mu);
  free(c->workers);
  free(c->symbol_cache);
  free(c);
}

void mt21c_set_strip_rows(mt21c_converter* c, unsigned tile_rows) {
  c->strip_rows = tile_rows ? tile_rows : 1;
}

void mt21c_set_flags(mt21c_converter* c, unsigned flags) {
  c->flags = flags;
}

int mt21c_have_neon(void) {
  return MT21C_HAVE_NEON;
}

size_t mt21c_footer_offset(unsigned stride, unsigned coded_height,
                           size_t sizeimage, int chroma) {
  size_t plane = (size_t)stride * coded_height;
  if (chroma)
    plane /= 2;
  if (sizeimage < plane + plane / kMT21BlockSize / 2)
    return MT21C_FOOTER_AUTO;
  return ComputeFooterOffset(plane, sizeimage,
                             chroma ? kMT21UVFooterAlignment
                                    : kMT21YFooterAlignment);
}

size_t mt21c_min_y_len(unsigned stride, unsigned coded_height) {
  size_t plane = (size_t)stride * coded_height;
  return ALIGN_UP(plane, kMT21YFooterAlignment) + plane / kMT21BlockSize / 2;
}

size_t mt21c_min_uv_len(unsigned stride, unsigned coded_height) {
  size_t plane = (size_t)stride * coded_height / 2;
  return ALIGN_UP(plane, kMT21UVFooterAlignment) + plane / kMT21BlockSize / 2;
}

// |plane|: tile bytes of the whole coded plane; |len|: the footer basis
// (sizeimage), also the readable length; |buf_len|: mapped length or 0;
// |decoded_bytes|: tile bytes that will be decompressed (<= plane).
static int check_plane(size_t plane, size_t len, size_t buf_len,
                       size_t* footer, size_t alignment,
                       size_t decoded_bytes) {
  const size_t footer_size = plane / kMT21BlockSize / 2;
  if (buf_len && buf_len < len)
    return -EINVAL;  // buffer shorter than the format's sizeimage
  if (len < plane || len - plane < footer_size)
    return -EINVAL;
  if (*footer == MT21C_FOOTER_AUTO)
    *footer = ComputeFooterOffset(plane, len, alignment);
  // The footer must not overlap the decoded tiles, and the part of it that
  // describes them must lie inside the buffer. Written so that no sum can
  // wrap, whatever explicit offset the caller passes.
  const size_t needed = decoded_bytes / kMT21BlockSize / 2;
  if (*footer < decoded_bytes || *footer > len || needed > len - *footer)
    return -EINVAL;
  return 0;
}

int mt21c_convert(mt21c_converter* c,
                  const struct mt21c_src* src,
                  const struct mt21c_dst* dst,
                  unsigned width,
                  unsigned height) {
  if (!c || !src || !dst || !src->y || !src->uv || !dst->y)
    return -EINVAL;
  // NV12 or planar chroma (see struct mt21c_dst).
  const int planar = dst->uv == NULL;
  if (planar && (!dst->u || !dst->v || dst->u_stride < (width + 1) / 2 ||
                 dst->v_stride < (width + 1) / 2))
    return -EINVAL;
  // Size limits keep every size_t product below 2^31 (also on 32-bit
  // builds); the decoder's maximum is 4096x2304.
  if (!width || !height || src->stride == 0 || src->stride > 16384 ||
      src->coded_height > 16384 ||
      src->stride % kMT21TileWidth || src->coded_height % kMT21TileHeight ||
      width > src->stride || height > src->coded_height ||
      dst->y_stride < width || (!planar && dst->uv_stride < ((width + 1) & ~1u)))
    return -EINVAL;

  struct job* j = &c->job;
  j->src = *src;
  j->dst = *dst;
  j->width = width;
  j->height = height;
  j->tile_rows = (height + kMT21TileHeight - 1) / kMT21TileHeight;
  j->strip_rows = c->strip_rows;
  if (j->strip_rows > j->tile_rows)
    j->strip_rows = j->tile_rows;
  j->n_items = (j->tile_rows + j->strip_rows - 1) / j->strip_rows;

  const size_t y_plane = (size_t)src->stride * src->coded_height;
  const size_t y_decoded = (size_t)src->stride * kMT21TileHeight * j->tile_rows;
  if (check_plane(y_plane, src->y_len, src->y_buf_len, &j->src.y_footer,
                  kMT21YFooterAlignment, y_decoded) ||
      check_plane(y_plane / 2, src->uv_len, src->uv_buf_len,
                  &j->src.uv_footer, kMT21UVFooterAlignment, y_decoded / 2))
    return -EINVAL;
  j->y_footer = src->y + j->src.y_footer;
  j->uv_footer = src->uv + j->src.uv_footer;

  int ret = size_workers(c, src->stride, j->strip_rows);
  if (ret)
    return ret;

  atomic_store_explicit(&c->next_item, 0, memory_order_relaxed);
  if (c->nthreads > 1 && j->n_items > 1) {
    pthread_mutex_lock(&c->mu);
    c->busy = c->nthreads - 1;
    c->generation++;
    pthread_cond_broadcast(&c->cv_start);
    pthread_mutex_unlock(&c->mu);

    drain_items(c, &c->workers[0]);

    pthread_mutex_lock(&c->mu);
    while (c->busy)
      pthread_cond_wait(&c->cv_done, &c->mu);
    pthread_mutex_unlock(&c->mu);
  } else {
    drain_items(c, &c->workers[0]);
  }
  return 0;
}

int mt21c_to_nv12(mt21c_converter* c,
                  const uint8_t* src_y, size_t src_y_sizeimage,
                  const uint8_t* src_uv, size_t src_uv_sizeimage,
                  unsigned src_stride, unsigned src_coded_height,
                  uint8_t* dst_y, size_t dst_y_stride,
                  uint8_t* dst_uv, size_t dst_uv_stride,
                  unsigned width, unsigned height) {
  const struct mt21c_src src = {
      .y = src_y,
      .y_len = src_y_sizeimage,
      .uv = src_uv,
      .uv_len = src_uv_sizeimage,
      .stride = src_stride,
      .coded_height = src_coded_height,
      .y_footer = MT21C_FOOTER_AUTO,
      .uv_footer = MT21C_FOOTER_AUTO,
  };
  const struct mt21c_dst dst = {dst_y, dst_y_stride, dst_uv, dst_uv_stride,
                                NULL, 0, NULL, 0};
  return mt21c_convert(c, &src, &dst, width, height);
}
