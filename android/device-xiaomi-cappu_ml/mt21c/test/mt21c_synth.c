// Copyright 2023 The Chromium Authors
// Copyright (C) 2026 The LineageOS Project (modifications)
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MODIFIED FILE: port of the encoder helpers of mt21_decompressor_unittest.cc, generalised
// (see ../UPSTREAM; unmodified copy in ../upstream/).
//
// See mt21c_synth.h.

#include "mt21c_synth.h"

#include <stdlib.h>
#include <string.h>

enum {
  kBitsInByte = 8,
  kSubblockWidth = 16,
  kSubblockHeight = 4,
  kSubblockSize = kSubblockWidth * kSubblockHeight,
  kBlockSize = 2 * kSubblockSize,
  kTileWidth = 16,
  kTileHeight = 32,
  kYFooterAlignment = 4096,
  kUVFooterAlignment = 2048,
};

#define ALIGN_UP(x, a) (((x) + (a)-1) / (a) * (a))

static uint64_t rng_state = 0x9E3779B97F4A7C15ull;

void synth_seed(uint64_t seed) {
  rng_state = seed ? seed : 0x9E3779B97F4A7C15ull;
}

uint32_t synth_rand(void) {  // xorshift64*
  rng_state ^= rng_state >> 12;
  rng_state ^= rng_state << 25;
  rng_state ^= rng_state >> 27;
  return (uint32_t)((rng_state * 0x2545F4914F6CDD1Dull) >> 32);
}

static int rand_range(int lo, int hi) {  // inclusive
  return lo + (int)(synth_rand() % (uint32_t)(hi - lo + 1));
}

// Upstream MT21BlockWriter.
struct writer {
  uint8_t* block;
  size_t bit_idx;
};

static int write_bit(struct writer* w, int bit) {
  size_t byte_idx = w->bit_idx / kBitsInByte;
  if (byte_idx >= kBlockSize)
    return 0;
  size_t row = byte_idx / kSubblockWidth;
  size_t col = (kSubblockWidth - 1) - (byte_idx % kSubblockWidth);
  byte_idx = row * kSubblockWidth + col;
  w->block[byte_idx] |= (uint8_t)((bit & 1)
                                  << ((kBitsInByte - 1) - (w->bit_idx % kBitsInByte)));
  w->bit_idx++;
  return 1;
}

static void write_n_bits(struct writer* w, int val, int n) {
  for (int i = n - 1; i >= 0; i--)
    write_bit(w, (val >> i) & 1);
}

static size_t num_rows(const struct writer* w) {
  return ALIGN_UP(w->bit_idx, kSubblockWidth * kBitsInByte) /
         (kSubblockWidth * kBitsInByte);
}

// Upstream GeometricRandomNum(): clz of a uniform 31-bit number, so the
// magnitude is >= 1 (P(1) = 1/2, P(2) = 1/4, ...). The MIXED mode also allows
// 0 and scales the magnitude by 2^shift so larger k values see larger
// residuals.
static int geometric_random(int shift, int upstream) {
  uint32_t u = synth_rand() >> 1;  // like RandIntInclusive(0, RAND_MAX)
  int ret;
  if (upstream) {
    ret = u ? __builtin_clz(u) : 31;  // upstream: clz(0) is undefined
  } else {
    ret = u ? __builtin_clz(u) - 1 : 31;
    ret <<= shift;
    if (shift)
      ret += rand_range(0, (1 << shift) - 1);
    if (ret > 127)
      ret = 127;
  }
  return (synth_rand() & 1) ? -ret : ret;
}

// 1 if |symbol| can be Golomb-Rice coded with |k| (the escape code's binary
// part has only 7 or 8 bits).
static int encodable(int symbol, int k) {
  int u = symbol < 0 ? symbol * -2 + 1 : symbol * 2;
  int base = 1 << k, esc = 7 + k;
  if (u / base < esc)
    return 1;
  return u - esc * base < (1 << (k >= 4 ? 7 : 8));
}

// Upstream GolombRiceEncode().
static void golomb_rice_encode(struct writer* w, int symbol, int k) {
  if (!symbol) {
    write_n_bits(w, 0, k);
    return;
  }
  int base = 1 << k;
  if (symbol < 0)
    symbol = symbol * -2 + 1;
  else
    symbol *= 2;
  int escape_sequence = 7 + k;
  if (symbol / base >= escape_sequence) {
    write_n_bits(w, (1 << escape_sequence) - 1, escape_sequence);
    write_n_bits(w, symbol - (escape_sequence * base), k >= 4 ? 7 : 8);
    return;
  }
  while (symbol >= base) {
    write_bit(w, 1);
    symbol -= base;
  }
  write_bit(w, 0);
  write_n_bits(w, symbol, k);
}

// Upstream PredictPixelValue() (itself a copy of drm-tests' predict()).
static uint8_t predict(const uint8_t* sb, int x, int y, int width) {
  if (y == 0)
    return sb[x + 1];
  if (x == width - 1)
    return sb[(y - 1) * width + x];
  int up_right = sb[(y - 1) * width + x + 1];
  int up = sb[(y - 1) * width + x];
  int right = sb[y * width + x + 1];
  int max_ur = up > right ? up : right;
  int min_ur = up < right ? up : right;
  if (x == 0) {
    if (up_right <= max_ur && up_right >= min_ur)
      return (uint8_t)(right + up - up_right);
    return (uint8_t)(up_right > max_ur ? max_ur : min_ur);
  }
  int up_left = sb[(y - 1) * width + x - 1];
  if (up_right <= max_ur && up_right >= min_ur)
    return (uint8_t)(right + up - up_right);
  if (up_left <= max_ur && up_left >= min_ur)
    return (uint8_t)(up - up_left + right);
  return (uint8_t)(up_left >= max_ur ? max_ur : min_ur);
}

// Upstream GenerateRandomSubblock(), plus a k parameter and solid mode.
static void gen_subblock(struct writer* w, uint8_t* gold, int width, int k,
                         int top_right, int upstream) {
  gold[width - 1] = (uint8_t)top_right;
  write_n_bits(w, k - 1, 3);
  write_n_bits(w, top_right, 8);
  if (k == 8) {
    memset(gold, top_right, (size_t)width * kSubblockHeight);
    return;
  }
  if (k == 7 && width == kSubblockWidth / 2) {
    // Raw chroma half (see FIX(k7-raw) in src/mt21c_util.h).
    for (int y = 0; y < kSubblockHeight; y++) {
      for (int x = (y ? (width - 1) : (width - 2)); x >= 0; x--) {
        int v = rand_range(0, 255);
        write_n_bits(w, v, 8);
        gold[y * width + x] = (uint8_t)v;
      }
    }
    return;
  }
  for (int y = 0; y < kSubblockHeight; y++) {
    for (int x = (y ? (width - 1) : (width - 2)); x >= 0; x--) {
      int delta = geometric_random(k - 1, upstream);
      const int pred = predict(gold, x, y, width);
      if (!upstream && rand_range(0, 99) < 4) {
        // Large residual, as the hardware emits at sharp edges: the target
        // pixel minus the prediction in integers, |delta| up to 255, i.e.
        // unsigned Golomb-Rice values up to 511 (see FIX(sym256)).
        delta = rand_range(0, 255) - pred;
        if (!encodable(delta, k))
          delta += delta < 0 ? 256 : -256;  // same pixel modulo 256
      }
      golomb_rice_encode(w, delta, k);
      gold[y * width + x] = (uint8_t)(pred + delta);
    }
  }
}

static void pick_params(enum synth_mode mode, int* k, int* top_right,
                        struct synth_stats* st) {
  if (mode == SYNTH_UPSTREAM) {
    *k = 1;
    *top_right = rand_range(0, 0x7F) + 0x7F;
    return;
  }
  int r = rand_range(0, 99);
  if (r < 6) {
    *k = 8;
    st->solid++;
  } else {
    // Real content mostly uses small k; weight towards 1..3.
    static const int ks[] = {1, 1, 1, 2, 2, 2, 3, 3, 4, 5, 6, 7};
    *k = ks[rand_range(0, (int)(sizeof(ks) / sizeof(ks[0])) - 1)];
  }
  *top_right = rand_range(0, 255);
}

// One subblock (Y: 16x4; UV: V 8x4 then U 8x4, interleaved to UVUV) at bit
// position |w->bit_idx| (row aligned). Returns its length in rows; writes the
// golden MM21 subblock (64 bytes).
static size_t gen_any_subblock(struct writer* w, uint8_t* gold, int chroma,
                               enum synth_mode mode, struct synth_stats* st) {
  const size_t start_bit = w->bit_idx;
  const size_t start_row = start_bit / (kSubblockWidth * kBitsInByte);
  uint8_t* row_base = w->block + start_row * kSubblockWidth;
  for (int attempt = 0;; attempt++) {
    int k, tr;
    memset(row_base, 0, kSubblockSize);
    w->bit_idx = start_bit;
    pick_params(mode, &k, &tr, st);
    if (!chroma) {
      gen_subblock(w, gold, kSubblockWidth, k, tr, mode == SYNTH_UPSTREAM);
    } else {
      uint8_t v[kSubblockSize / 2], u[kSubblockSize / 2];
      gen_subblock(w, v, kSubblockWidth / 2, k, tr, mode == SYNTH_UPSTREAM);
      int k2, tr2;
      pick_params(mode, &k2, &tr2, st);
      gen_subblock(w, u, kSubblockWidth / 2, k2, tr2, mode == SYNTH_UPSTREAM);
      for (int i = 0; i < kSubblockSize / 2; i++) {
        gold[2 * i] = u[i];
        gold[2 * i + 1] = v[i];
      }
    }
    size_t rows = num_rows(w) - start_row;
    int force_raw = mode == SYNTH_MIXED && rand_range(0, 99) < 3;
    if (rows < kSubblockHeight && !force_raw) {
      st->compressed++;
      w->bit_idx = (start_row + rows) * kSubblockWidth * kBitsInByte;
      return rows;
    }
    if (mode == SYNTH_UPSTREAM && attempt < 1000)
      continue;  // upstream re-draws until the subblock compresses
    // Passthrough: 64 raw bytes of the golden subblock.
    memcpy(row_base, gold, kSubblockSize);
    st->passthrough++;
    w->bit_idx = (start_row + kSubblockHeight) * kSubblockWidth * kBitsInByte;
    return kSubblockHeight;
  }
}

void synth_detile(const uint8_t* mm21, unsigned stride, unsigned rows,
                  unsigned tile_h, uint8_t* out) {
  for (unsigned y = 0; y < rows; y++) {
    for (unsigned x = 0; x < stride; x++) {
      size_t tile = (size_t)(y / tile_h) * (stride / kTileWidth) + x / kTileWidth;
      out[(size_t)y * stride + x] =
          mm21[tile * kTileWidth * tile_h + (y % tile_h) * kTileWidth +
               x % kTileWidth];
    }
  }
}

static int gen_plane(uint8_t* mt21, uint8_t* footer, uint8_t* mm21,
                     size_t plane_size, int chroma, enum synth_mode mode,
                     struct synth_stats* st) {
  for (size_t off = 0; off < plane_size; off += kBlockSize) {
    struct writer w = {mt21 + off, 0};
    size_t len1 = gen_any_subblock(&w, mm21 + off, chroma, mode, st);
    size_t len2 =
        gen_any_subblock(&w, mm21 + off + kSubblockSize, chroma, mode, st);
    size_t idx = off / kBlockSize;
    uint8_t code = (uint8_t)((len1 - 1) | ((len2 - 1) << 2));
    footer[idx / 2] |= (uint8_t)(code << ((idx % 2) * 4));
  }
  return 0;
}

int synth_make(struct synth_frame* f, unsigned stride, unsigned coded_height,
               enum synth_mode mode, struct synth_stats* st) {
  struct synth_stats dummy;
  if (!st)
    st = &dummy;
  memset(st, 0, sizeof(*st));
  memset(f, 0, sizeof(*f));
  f->stride = stride;
  f->coded_height = coded_height;
  size_t y_plane = (size_t)stride * coded_height;
  size_t uv_plane = y_plane / 2;
  size_t y_foot = ALIGN_UP(y_plane, kYFooterAlignment);
  size_t uv_foot = ALIGN_UP(uv_plane, kUVFooterAlignment);
  // Same layout as upstream AllocateMT21Plane().
  f->y_len = y_foot + ALIGN_UP(y_plane / kSubblockSize * 2, kBitsInByte) / kBitsInByte;
  f->uv_len = uv_foot + ALIGN_UP(uv_plane / kSubblockSize * 2, kBitsInByte) / kBitsInByte;
  f->y = calloc(1, f->y_len);
  f->uv = calloc(1, f->uv_len);
  f->gold_y = malloc(y_plane);
  f->gold_uv = malloc(uv_plane);
  uint8_t* mm_y = malloc(y_plane);
  uint8_t* mm_uv = malloc(uv_plane);
  if (!f->y || !f->uv || !f->gold_y || !f->gold_uv || !mm_y || !mm_uv) {
    free(mm_y);
    free(mm_uv);
    synth_free(f);
    return -1;
  }
  gen_plane(f->y, f->y + y_foot, mm_y, y_plane, 0, mode, st);
  gen_plane(f->uv, f->uv + uv_foot, mm_uv, uv_plane, 1, mode, st);
  synth_detile(mm_y, stride, coded_height, kTileHeight, f->gold_y);
  synth_detile(mm_uv, stride, coded_height / 2, kTileHeight / 2, f->gold_uv);
  free(mm_y);
  free(mm_uv);
  return 0;
}

void synth_free(struct synth_frame* f) {
  free(f->y);
  free(f->uv);
  free(f->gold_y);
  free(f->gold_uv);
  memset(f, 0, sizeof(*f));
}
