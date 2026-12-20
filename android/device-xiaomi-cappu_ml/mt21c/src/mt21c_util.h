// Copyright 2023 The Chromium Authors
// Copyright (C) 2026 The LineageOS Project (modifications listed below)
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MODIFIED FILE (unmodified original: ../upstream/mt21_util.h).
// Standalone C11 port of Chromium's media/gpu/v4l2/mt21/mt21_util.h
// (see ../UPSTREAM for the exact revision). The algorithm, the scalar and
// the Neon code and the upstream comments are kept as they were; the port
// changes only the language mechanics:
//   * C++ classes, templates, references, std::array and std::vector become
//     structs, always_inline functions with constant arguments, pointers,
//     plain arrays and (pointer, count) lists;
//   * the Chromium-only macros (UNSAFE_TODO, RAW_PTR_EXCLUSION, base::span)
//     are dropped;
//   * unaligned loads use memcpy() (the same code on AArch64);
//   * Neon constants are brace-initialised so that they are constant
//     expressions in C;
//   * PopulateGolombRiceCache() zero-fills its scratch buffer (upstream reads
//     uninitialised bytes there, which never changes a stored table entry);
//   * BinSubblocks() takes the source and destination block pointers and the
//     block index instead of a plane base plus offset, so the caller can
//     decompress one strip of tiles into a small cache-resident pivot;
//   * InterleaveUVSubblock() has a scalar version so that the scalar
//     algorithm also builds for non-Arm hosts (used for host testing only).
// Two decoding fixes, both found on real MT8173 decoder output (cappu,
// 2026-11-27) and absent from upstream Chromium and drm-tests:
//   * FIX(k7-raw): a chroma half-subblock (V or U, 8x4) with k = 7 is stored
//     raw: after the 8-bit top-right pixel come 31 8-bit pixel values in
//     decoding order, without prediction (3 + 8 + 31 * 8 = 259 bits).
//     Golomb-Rice decoding it corrupts that 8x4 V or U area (and the U half
//     after a raw V). Luma never needs it (a raw 16x4 subblock does not fit
//     in 48 bytes and is sent as passthrough).
//   * FIX(sym256): upstream's VectorReadGolombRiceSymbol() narrows the
//     unsigned Golomb-Rice value to 8 bits before the sign mapping
//     (value >> 1), which drops bit 8. Unsigned values >= 256 (residuals of
//     magnitude >= 128, e.g. at sharp edges) then decode 128 off. The scalar
//     path is right; the port narrows to 16 bits and shifts there.
// Everything is still in a header, for the reason upstream gives below.

#ifndef MT21C_UTIL_H_
#define MT21C_UTIL_H_

// High performance implementation of the MT21 decompression algorithm. It is
// recommended reading the unoptimized implementation here before diving into
// this
// https://source.chromium.org/chromiumos/_/chromium/chromiumos/platform/drm-tests/+/94106a2845911104895c50aa5d70c6e5fc8972fc:pixel_formats/mt21_converter.c;drc=091692f34d333dec8fd3a8e375a4ad5a65682cb2;bpv=0;bpt=0
//
// This algorithm should achieve a throughput of about 156 megapixels per second
// on a single Cortex A72.

#if !(defined(__GNUC__) || defined(__clang__))
#error "the MT21 decompressor is only intended to be built with GCC or Clang"
#endif

#if !defined(__BYTE_ORDER__) || __BYTE_ORDER__ != __ORDER_LITTLE_ENDIAN__
#error "the MT21 decompressor assumes a little-endian CPU"
#endif

#if defined(__aarch64__) || defined(__ARM_NEON)
#define MT21C_HAVE_NEON 1
#include <arm_neon.h>
#else
#define MT21C_HAVE_NEON 0
#endif

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define MT21_ALWAYS_INLINE static inline __attribute__((always_inline))

enum {
  kNumOutputLanes = 16,
  kMT21TileWidth = 16,
  kMT21TileHeight = 32,
  kMT21TileSize = kMT21TileWidth * kMT21TileHeight,
  kMT21BlockWidth = kMT21TileWidth,
  kMT21BlockHeight = kMT21TileHeight / 4,
  kMT21BlockSize = kMT21BlockWidth * kMT21BlockHeight,
  kMT21SubblocksInBlock = 2,
  kMT21SubblockWidth = kMT21BlockWidth,
  kMT21SubblockHeight = kMT21BlockHeight / kMT21SubblocksInBlock,
  kMT21SubblockSize = kMT21SubblockWidth * kMT21SubblockHeight,
};

// Loops can cause branch mispredictions, so we manually unroll them when
// practical.
//
// Of course, compilers have loop unrolling optimizations built into them, but
// these don't actually seem to trigger often in practice, even with -O2 and
// -funroll-loops. I suspect the compiler is actually shy about loop unrolling
// because it's worried about blowing up the I-cache. We have a good idea of
// where the program is going to spend most of its time, however, so we can
// manually unroll hotspots.
#if defined(__clang__)
#define MT21_UNROLL_FULL _Pragma("clang loop unroll(full)")
#else
#define MT21_UNROLL_FULL _Pragma("GCC unroll 16")
#endif
#define LOOPN(inner_block, N)                          \
  {                                                    \
    MT21_UNROLL_FULL for (size_t i = 0; i < (N); i++) { \
      inner_block                                      \
    }                                                  \
  }

// We take two completely separate approaches to optimizing MT21 decompression:
// a scalar approach, and a vector approach. The vector approach is
// substantially faster than the scalar approach, but the vector approach
// requires us to have at least 16 compressed subblocks to process
// simultaneously. Any remainder subblocks need to go through the scalar
// algorithm.

//////////////////////
// Scalar Algorithm //
//////////////////////

// Efficient scalar class for reading MT21 bitstreams. We buffer the bitstream
// into a 64 bit accumulator and load into it 4 bytes at a time. Note that this
// means we cannot read more than 32 bits at a time.
typedef struct MT21BitstreamReader {
  const uint8_t* buf_;
  size_t consumed_bits_;

  uint64_t accumulator_;
  size_t byte_idx_;
  uint8_t outstanding_reads_;
} MT21BitstreamReader;

MT21_ALWAYS_INLINE void MT21BitstreamReaderInit(MT21BitstreamReader* r,
                                                const uint8_t* buf) {
  r->buf_ = buf;
  memcpy(&r->accumulator_, buf + 8, sizeof(r->accumulator_));
  r->byte_idx_ = 4;
  r->outstanding_reads_ = 0;
  r->consumed_bits_ = 0;
}

// Responsible for keeping the accumulator full.
MT21_ALWAYS_INLINE void MT21BitstreamReaderMaybeRefillAccumulator(
    MT21BitstreamReader* r) {
  if (r->outstanding_reads_ >= 32) {
    uint32_t next_dword;
    memcpy(&next_dword, r->buf_ + r->byte_idx_, sizeof(next_dword));
    r->outstanding_reads_ -= 32;
    r->accumulator_ |= ((uint64_t)next_dword) << r->outstanding_reads_;

    // Advance to the next row if we've exhausted the current one.
    // I experimented with eliminating this branch, but it doesn't seem to make
    // much of a difference for efficiency.
    if ((r->byte_idx_ & 0xF) == 0) {
      r->byte_idx_ += 32;
    }
    // Rows are read right to left.
    r->byte_idx_ -= 4;
  }
}

// Look ahead N bits, but do not discard. Note that N cannot be 0.
MT21_ALWAYS_INLINE int MT21BitstreamReaderPeekNBits(MT21BitstreamReader* r,
                                                    int n) {
  // N cannot be 0, because shifting right by 64 bits is technically undefined
  // behavior. One some platforms, this will return unexpected results.
  return (int)(r->accumulator_ >> (64 - n));
}

// Discard N bits and possibly load more into the accumulator.
MT21_ALWAYS_INLINE void MT21BitstreamReaderDiscardNBits(MT21BitstreamReader* r,
                                                        int n) {
  r->accumulator_ <<= n;
  r->outstanding_reads_ += n;
  r->consumed_bits_ += n;
  MT21BitstreamReaderMaybeRefillAccumulator(r);
}

// Combined peek and discard.
MT21_ALWAYS_INLINE int MT21BitstreamReaderReadNBits(MT21BitstreamReader* r,
                                                    int n) {
  if (!n) {
    return 0;
  }

  int ret = MT21BitstreamReaderPeekNBits(r, n);
  MT21BitstreamReaderDiscardNBits(r, n);

  return ret;
}

// Returns total number of consumed bits. Useful for filling in Golomb-Rice
// lookup tables.
MT21_ALWAYS_INLINE size_t
MT21BitstreamReaderGetConsumedBits(const MT21BitstreamReader* r) {
  return r->consumed_bits_;
}

// "Slow" method of reading a Golomb-Rice symbol. Needed for miscellaneous
// functions like populating the lookup table and fallback logic if the symbol
// isn't in the table.
static inline int ReadGolombRiceSymbol(MT21BitstreamReader* reader, int k) {
  const int escape_sequence_num = 7 + k;
  int num_ones = 0;
  int ret = 0;

  // Read the unary component.
  while (1) {
    const int curr_bit = MT21BitstreamReaderReadNBits(reader, 1);
    if (curr_bit) {
      num_ones++;

      if (num_ones == escape_sequence_num) {
        break;
      }
    } else {
      break;
    }
  }

  if (num_ones == escape_sequence_num) {
    // We've hit the escape sequence, so we switch to limited length mode.
    ret = MT21BitstreamReaderReadNBits(reader, 8 - (k >= 4));

    ret += num_ones * (1 << k);
  } else if (num_ones) {
    ret = (num_ones * (1 << k)) + MT21BitstreamReaderReadNBits(reader, k);
  } else {
    // Special case unary components of 0, because 0 symbols don't have a sign
    // bit.
    ret = MT21BitstreamReaderReadNBits(reader, k - 1);
    if (ret) {
      ret <<= 1;
      ret += MT21BitstreamReaderReadNBits(reader, 1);
    }
  }

  // Map unsigned symbol to signed symbol.
  if (ret & 1) {
    return -1 * (ret >> 1);
  } else {
    return ret >> 1;
  }
}

// "Fast" method of reading Golomb-Rice symbols that uses a lookahead window and
// a lookup table. This will fall back to the slow method if the symbol exceeds
// kGolombRiceTableLookaheadLen, because we need to keep the size of the lookup
// table small enough to fit in L1.
typedef struct GolombRiceTableEntry {
  // Size of the compressed symbol.
  int8_t in_size;
  // Value of the symbol.
  int8_t symbol;
} GolombRiceTableEntry;

enum {
  kMaxKValue = 8,
  // Lookahead len chosen experimentally. We want it to be big enough that we
  // maximize how often we hit the lookup table, but small enough to fit in the
  // A72's L1 cache. Some testing indicated that 10 bits was the magic number.
  kGolombRiceTableLookaheadLen = 10,
  kGolombRiceTableSize = (1 << kGolombRiceTableLookaheadLen),
  kGolombRiceCacheSize = kGolombRiceTableSize * (kMaxKValue - 1),
  kBitsInByte = 8,
};

// Initializes the lookup tables for all possible k values
static inline void PopulateGolombRiceCache(GolombRiceTableEntry* cache) {
  // Port: zero-filled (upstream leaves the bytes the reader looks at past the
  // 10-bit window uninitialised; entries that depend on them are discarded).
  uint8_t tmp_buf[kMT21SubblockSize] = {0};
  for (size_t k = 1; k < kMaxKValue; k++) {
    GolombRiceTableEntry* table = cache + (k - 1) * kGolombRiceTableSize;
    for (size_t lookahead_val = 0;
         lookahead_val < (1 << kGolombRiceTableLookaheadLen); lookahead_val++) {
      GolombRiceTableEntry* entry = table + lookahead_val;

      // Compressed symbol size 0 indicates a cache miss.
      entry->in_size = 0;

      // Create a fake Subblock that just contains our target value in the first
      // 2 bytes.
      tmp_buf[kMT21SubblockWidth - 1] =
          lookahead_val >> (kGolombRiceTableLookaheadLen - kBitsInByte);
      tmp_buf[kMT21SubblockWidth - 2] =
          (lookahead_val << (kBitsInByte -
                             (kGolombRiceTableLookaheadLen - kBitsInByte))) &
          0xFF;

      MT21BitstreamReader reader;
      MT21BitstreamReaderInit(&reader, tmp_buf);

      // Try to read a symbol. If it was small enough, put it in the lookup
      // table.
      int symbol = ReadGolombRiceSymbol(&reader, (int)k);
      if (MT21BitstreamReaderGetConsumedBits(&reader) <=
          kGolombRiceTableLookaheadLen) {
        entry->in_size = (int8_t)MT21BitstreamReaderGetConsumedBits(&reader);
        entry->symbol = (int8_t)symbol;
      }
    }
  }
}

MT21_ALWAYS_INLINE int FastReadGolombRiceSymbol(
    MT21BitstreamReader* reader,
    int k,
    const GolombRiceTableEntry* table) {
  const int lookahead_window =
      MT21BitstreamReaderPeekNBits(reader, kGolombRiceTableLookaheadLen);
  const GolombRiceTableEntry* entry = &table[lookahead_window];
  if (entry->in_size) {
    MT21BitstreamReaderDiscardNBits(reader, entry->in_size);
    return entry->symbol;
  } else {
    // Cache miss, fall back to slow method.
    return ReadGolombRiceSymbol(reader, k);
  }
}

// Prediction functions for all 4 subblock regions. We split this logic up into
// separate functions rather than using "if" statements because the "if"
// statements were causing high rates of branch misprediction.
MT21_ALWAYS_INLINE uint8_t FirstRowPrediction(uint8_t right) {
  return right;
}

MT21_ALWAYS_INLINE uint8_t LastColPrediction(uint8_t up) {
  return up;
}

// We use a lookup table approach because, again, we want to avoid if statements
// to avoid branch mispredictions. It's cheaper to just compute all 3 possible
// prediction values and select which one we want to use later.
MT21_ALWAYS_INLINE uint8_t FirstColPrediction(uint8_t up,
                                              uint8_t up_right,
                                              uint8_t right) {
  int max_up_right = up > right ? up : right;
  int min_up_right = up > right ? right : up;
  int horiz_grad_prediction = right + (up - up_right);
  uint8_t ret[3];
  int idx = ((up_right > max_up_right) << 1) | (up_right < min_up_right);
  ret[0b00] = (uint8_t)horiz_grad_prediction;
  ret[0b01] = (uint8_t)min_up_right;
  ret[0b10] = (uint8_t)max_up_right;
  return ret[idx];
}

// Same deal as with first column prediction, but with 4 possible prediction
// values.
MT21_ALWAYS_INLINE uint8_t BodyPrediction(uint8_t up_left,
                                          uint8_t up,
                                          uint8_t up_right,
                                          uint8_t right) {
  int max_up_right = up > right ? up : right;
  int min_up_right = up > right ? right : up;
  int right_grad = right + (up - up_right);
  int left_grad = right + (up - up_left);
  int use_right_grad = up_right <= max_up_right && up_right >= min_up_right;
  int idx = (use_right_grad << 1 | use_right_grad) |
            (up_left > max_up_right) << 1 | (up_left < min_up_right);
  uint8_t ret[4];
  ret[0b00] = (uint8_t)left_grad;
  ret[0b01] = (uint8_t)min_up_right;
  ret[0b10] = (uint8_t)max_up_right;
  ret[0b11] = (uint8_t)right_grad;
  return ret[idx];
}

// Core (scalar) decompression functions.
//
// Upstream uses templates rather than taking subblock dims as a parameter so
// that the compiler evaluates as many expressions as possible at compile time;
// the port gets the same effect from always_inline functions that are only
// ever called with constant widths.
typedef struct MT21Subblock {
  const uint8_t* src;
  uint8_t* dest;
  size_t len;
} MT21Subblock;
// Upstream distinguishes MT21YSubblock and MT21UVSubblock by type; the port
// uses separate function names (...Y / ...UV) instead.
typedef MT21Subblock MT21YSubblock;
typedef MT21Subblock MT21UVSubblock;

MT21_ALWAYS_INLINE void DecompressSubblock(
    MT21BitstreamReader* reader,
    uint8_t* dest,
    const GolombRiceTableEntry* symbol_cache,
    const int width) {
  int k = MT21BitstreamReaderReadNBits(reader, 3) + 1;
  dest[width - 1] = (uint8_t)MT21BitstreamReaderReadNBits(reader, 8);

  if (k == 8) {
    // This is a solid color block, set everything equal to the top right corner
    // value.
    memset(dest, dest[width - 1], width * kMT21SubblockHeight);
    return;
  }

  if (k == 7 && width == kMT21SubblockWidth / 2) {
    // FIX(k7-raw): raw chroma half, 31 more 8-bit values in decoding order
    // (right to left, top to bottom).
    for (int x = width - 2; x >= 0; x--)
      dest[x] = (uint8_t)MT21BitstreamReaderReadNBits(reader, 8);
    for (int y = 1; y < kMT21SubblockHeight; y++)
      for (int x = width - 1; x >= 0; x--)
        dest[y * width + x] = (uint8_t)MT21BitstreamReaderReadNBits(reader, 8);
    return;
  }

  // Find which table in the cache we should be using. Sometimes the compiler
  // doesn't bother factoring this calculation out of the loop, so we do it
  // manually.
  const GolombRiceTableEntry* symbol_table =
      symbol_cache + (k - 1) * kGolombRiceTableSize;

  // Pixels get processed right to left, top to bottom.
  uint8_t curr;
  uint8_t up_left;
  uint8_t up = dest[width - 1];
  uint8_t up_right;
  uint8_t right = up;
  for (int x = width - 2; x >= 0; x--) {
    curr = FirstRowPrediction(right) +
           FastReadGolombRiceSymbol(reader, k, symbol_table);
    right = curr;
    dest[x] = curr;
  }
  for (size_t y = 1; y < kMT21SubblockHeight; y++) {
    up = dest[y * width - 1];
    curr = LastColPrediction(up) +
           FastReadGolombRiceSymbol(reader, k, symbol_table);
    dest[y * width + width - 1] = curr;
    right = curr;
    up_right = up;
    up = dest[y * width - 2];
    for (size_t x = width - 2; x >= 1; x--) {
      up_left = dest[y * width - width + x - 1];
      curr = BodyPrediction(up_left, up, up_right, right) +
             FastReadGolombRiceSymbol(reader, k, symbol_table);
      dest[y * width + x] = curr;
      right = curr;
      up_right = up;
      up = up_left;
    }
    dest[y * width] = FirstColPrediction(up, up_right, right) +
                      FastReadGolombRiceSymbol(reader, k, symbol_table);
  }
}

static inline void DecompressSubblockHelperY(
    MT21YSubblock subblock,
    const GolombRiceTableEntry* symbol_cache) {
  MT21BitstreamReader reader;
  MT21BitstreamReaderInit(&reader, subblock.src);
  DecompressSubblock(&reader, subblock.dest, symbol_cache, kMT21SubblockWidth);
}

// UV subblocks are half the size of normal subblocks and are written one after
// another with no padding.
// Interleaves a U and V subblock into a combined UV subblock.
MT21_ALWAYS_INLINE void InterleaveUVSubblock(const uint8_t* src_u,
                                             const uint8_t* src_v,
                                             uint8_t* dest_uv) {
#if MT21C_HAVE_NEON
  uint8x16_t tmp_u, tmp_v;
  uint8x16x2_t store_tmp;
  LOOPN(
      {
        tmp_u = vld1q_u8(src_u);
        src_u += 16;
        tmp_v = vld1q_u8(src_v);
        src_v += 16;
        store_tmp.val[0] = tmp_u;
        store_tmp.val[1] = tmp_v;
        vst2q_u8(dest_uv, store_tmp);
        dest_uv += 32;
      },
      2)
#else
  // Port: scalar equivalent for non-Arm host builds.
  for (size_t i = 0; i < kMT21SubblockSize / 2; i++) {
    dest_uv[2 * i] = src_u[i];
    dest_uv[2 * i + 1] = src_v[i];
  }
#endif
}

static inline void DecompressSubblockHelperUV(
    MT21UVSubblock subblock,
    const GolombRiceTableEntry* symbol_cache) {
  MT21BitstreamReader reader;
  MT21BitstreamReaderInit(&reader, subblock.src);
  uint8_t scratch_u[kMT21SubblockSize / 2] __attribute__((aligned(16)));
  uint8_t scratch_v[kMT21SubblockSize / 2] __attribute__((aligned(16)));
  DecompressSubblock(&reader, scratch_v, symbol_cache, kMT21SubblockWidth / 2);
  DecompressSubblock(&reader, scratch_u, symbol_cache, kMT21SubblockWidth / 2);
  InterleaveUVSubblock(scratch_u, scratch_v, subblock.dest);
}

// Scratch memory used by the vector path (see SubblockGather()).
enum {
  kMT21ScratchMemorySize = 4096,
  kMT21RedZoneSize = 1024,
};

#if MT21C_HAVE_NEON

/////////////////////////
// SIMD Implementation //
/////////////////////////

// This SIMD implementation operates on 16 subblocks at a time, even though we
// only have 4 lanes to work with since the accumulator needs to be 32-bit. This
// algorithm was originally developed to only operate on 4 subblocks at a time
// to match the number of lanes, but we had a lot of trouble keeping the
// Cortex A72's 2 Neon pipelines full. So, we manually unroll the loop a little
// and interleave operations from each iteration.
//
// Generally the compiler and the CPU itself are good enough at instructions
// scheduling, but in this case, manually scheduling our instructions
// dramatically increases our throughput. There may be more optimizations to do
// yet in this regard; our current throughput is about 1.3 IPC, when it should
// actually be closer to 1.5 IPC.

static const uint8x16_t byte_literal_1 = {1, 1, 1, 1, 1, 1, 1, 1,
                                          1, 1, 1, 1, 1, 1, 1, 1};
static const uint32x4_t dword_literal_1 = {1, 1, 1, 1};
static const uint32x4_t dword_literal_4 = {4, 4, 4, 4};
static const uint32x4_t dword_literal_7 = {7, 7, 7, 7};
static const uint32x4_t dword_literal_8 = {8, 8, 8, 8};
static const uint32x4_t dword_literal_32 = {32, 32, 32, 32};
// (upstream also defines dword_literal_11 and dword_literal_31; the former is
// used by VectorReadCompressedHeader() below, the latter nowhere.)
static const uint32x4_t dword_literal_11 = {11, 11, 11, 11};

// Helpful utility for taking 4 vectors with uint32_t elements and combining
// them into 1 vector with uint8_t elements. Note that this necessarily discards
// the upper 24 bits of each element. Our accumulators need to be 32-bit because
// our longest Golomb-Rice code is 20 bits, but we can narrow for other parts of
// the algorithm.
MT21_ALWAYS_INLINE uint8x16_t NarrowToU8(uint32x4_t vec1,
                                         uint32x4_t vec2,
                                         uint32x4_t vec3,
                                         uint32x4_t vec4) {
  return vcombine_u8(vmovn_u16(vcombine_u16(vmovn_u32(vec1), vmovn_u32(vec2))),
                     vmovn_u16(vcombine_u16(vmovn_u32(vec3), vmovn_u32(vec4))));
}

// Upstream: 32-bit ARM machines don't support unaligned memory access, so the
// dword loads go through memcpy.
MT21_ALWAYS_INLINE uint32_t LoadUnalignedDword(const uint8_t* ptr) {
  uint32_t ret;
  memcpy(&ret, ptr, sizeof(uint32_t));
  return ret;
}

// Helpful utility for managing the accumulator. This function effectively
// discards |discard_size| bits and loads in more bytes from the bitstream as
// needed.
MT21_ALWAYS_INLINE void VectorManageAccumulator(uint32x4_t* accumulator,
                                                uint32x4_t* outstanding_reads,
                                                const uint32x4_t discard_size,
                                                int i,
                                                uint8_t** compressed_ptr) {
  // We always load in a fresh dword. Often it will be from the same offsets.
  // This is inefficient, but it's offset by the speedup of vectorization.
  outstanding_reads[i] = vaddq_u32(outstanding_reads[i], discard_size);
  uint32x4_t offsets = vshrq_n_u32(outstanding_reads[i], 3);
  compressed_ptr[i * 4] -= offsets[0];
  compressed_ptr[i * 4 + 1] -= offsets[1];
  compressed_ptr[i * 4 + 2] -= offsets[2];
  compressed_ptr[i * 4 + 3] -= offsets[3];
  outstanding_reads[i] = vandq_u32(outstanding_reads[i], dword_literal_7);
  accumulator[i][0] = LoadUnalignedDword(compressed_ptr[i * 4]);
  accumulator[i][1] = LoadUnalignedDword(compressed_ptr[i * 4 + 1]);
  accumulator[i][2] = LoadUnalignedDword(compressed_ptr[i * 4 + 2]);
  accumulator[i][3] = LoadUnalignedDword(compressed_ptr[i * 4 + 3]);
  accumulator[i] = vshlq_u32(accumulator[i],
                             vreinterpretq_s32_u32(outstanding_reads[i]));
}

// Golomb-Rice decompression. The core algorithm looks like this:
// 1. escape_seq = k + 7
// 2. unary_component = min(count_leading_zero(~accumulator), escape_seq)
// 3. unary_len = unary_component + (unary_component == escape_seq)
// 5. binary_len = (unary_component == escape_seq) ? 8 : k
// 6. binary_component = (accumulator << unary_len) >> (32 - binary_len)
// 7. symbol = (k == 8) ? 0 : (unary_component << k) + binary_component
// 8. symbol = symbol / 2 * (symbol % 2 ? -1 : 1)
//
// Port: with |raw_capable| (a constant), lanes set in |raw_mask| (FIX(k7-raw))
// read a plain 8-bit value instead: unary_len = 0, binary_len = 8, no sign
// mapping. Callers add no prediction to those lanes.
MT21_ALWAYS_INLINE uint8x16_t
VectorReadGolombRiceSymbolEx(uint32x4_t* accumulator,
                             uint32x4_t* outstanding_reads,
                             uint32x4_t* escape_codes,
                             uint32x4_t* escape_binary_len_diff,
                             uint32x4_t* k_vals,
                             uint32x4_t* dword_solid_color_mask,
                             uint8_t** compressed_ptr,
                             const uint32x4_t* raw_mask,
                             const uint8x16_t raw_mask8,
                             const int raw_capable) {
  // leading_ones = min(count_leading_zero(~accumulator), escape_codes)
  // escape_lanes = leading_ones == escape_codes
  uint32x4_t leading_ones[4];
  uint32x4_t escape_lanes[4];
  LOOPN(
      {
        leading_ones[i] = vminq_u32(vclzq_u32(vmvnq_u32(accumulator[i])),
                                    escape_codes[i]);
        escape_lanes[i] = vceqq_u32(leading_ones[i], escape_codes[i]);
      },
      4)
  if (raw_capable) {
    LOOPN(
        {
          leading_ones[i] = vbicq_u32(leading_ones[i], raw_mask[i]);
          escape_lanes[i] = vbicq_u32(escape_lanes[i], raw_mask[i]);
        },
        4)
  }

  // binary_len = k + (escape_lanes * (8 - k))
  // unary_len = leading_ones + !escape_lanes
  uint32x4_t binary_len[4];
  uint32x4_t unary_len[4];
  LOOPN(
      {
        binary_len[i] = vaddq_u32(
            k_vals[i], vandq_u32(escape_lanes[i], escape_binary_len_diff[i]));
        unary_len[i] =
            vaddq_u32(leading_ones[i],
                      vandq_u32(dword_literal_1, vmvnq_u32(escape_lanes[i])));
      },
      4)
  if (raw_capable) {
    LOOPN(
        {
          binary_len[i] = vbslq_u32(raw_mask[i], dword_literal_8, binary_len[i]);
          unary_len[i] = vbicq_u32(unary_len[i], raw_mask[i]);
        },
        4)
  }

  // output = (leading_ones << k)
  // output += ((accumulator << unary_len) >> (32 - binary_len)
  uint32x4_t dword_output[4];
  LOOPN(
      {
        dword_output[i] =
            vshlq_u32(leading_ones[i], vreinterpretq_s32_u32(k_vals[i]));
        dword_output[i] = vaddq_u32(
            dword_output[i],
            vshlq_u32(vshlq_u32(accumulator[i],
                                vreinterpretq_s32_u32(unary_len[i])),
                      vsubq_s32(vreinterpretq_s32_u32(binary_len[i]),
                                vreinterpretq_s32_u32(dword_literal_32))));
      },
      4)

  // total_len = unary_len + binary_len - (output <= 1)
  // total_len = solid_color_mask ? total_len : 0
  uint32x4_t total_len[4];
  LOOPN(
      {
        uint32x4_t short_zero = vandq_u32(
            dword_literal_1, vcleq_u32(dword_output[i], dword_literal_1));
        if (raw_capable)
          short_zero = vbicq_u32(short_zero, raw_mask[i]);
        total_len[i] =
            vsubq_u32(vaddq_u32(unary_len[i], binary_len[i]), short_zero);
        total_len[i] = vandq_u32(total_len[i], dword_solid_color_mask[i]);
      },
      4)

  // Handle accumulator.
  LOOPN(
      {
        VectorManageAccumulator(accumulator, outstanding_reads, total_len[i],
                                (int)i, compressed_ptr);
      },
      4)

  // output = (output / 2) * (output % 2 ? -1 : 1)
  // This is a hack that relies on how two's complement arithmetic works.
  // FIX(sym256): take output / 2 before narrowing to 8 bits (the value fits
  // in 16 bits: at most (14 << 7) + 255).
  const uint16x8_t output16_lo =
      vcombine_u16(vmovn_u32(dword_output[0]), vmovn_u32(dword_output[1]));
  const uint16x8_t output16_hi =
      vcombine_u16(vmovn_u32(dword_output[2]), vmovn_u32(dword_output[3]));
  const uint8x16_t low_byte =
      vcombine_u8(vmovn_u16(output16_lo), vmovn_u16(output16_hi));
  const uint8x16_t half = vcombine_u8(vshrn_n_u16(output16_lo, 1),
                                      vshrn_n_u16(output16_hi, 1));
  uint8x16_t negative_lanes = vandq_u8(low_byte, byte_literal_1);
  uint8x16_t output = vaddq_u8(
      veorq_u8(half, vtstq_u8(negative_lanes, negative_lanes)), negative_lanes);
  if (raw_capable)
    output = vbslq_u8(raw_mask8, low_byte, output);

  return output;
}

// Upstream signature (no raw lanes).
MT21_ALWAYS_INLINE uint8x16_t
VectorReadGolombRiceSymbol(uint32x4_t* accumulator,
                           uint32x4_t* outstanding_reads,
                           uint32x4_t* escape_codes,
                           uint32x4_t* escape_binary_len_diff,
                           uint32x4_t* k_vals,
                           uint32x4_t* dword_solid_color_mask,
                           uint8_t** compressed_ptr) {
  return VectorReadGolombRiceSymbolEx(
      accumulator, outstanding_reads, escape_codes, escape_binary_len_diff,
      k_vals, dword_solid_color_mask, compressed_ptr, NULL, vdupq_n_u8(0), 0);
}

// Initializes the accumulator with the first 4 bytes of compressed data.
MT21_ALWAYS_INLINE void VectorInitializeAccumulator(uint32x4_t* accumulator,
                                                    uint8_t** compressed_ptr) {
  LOOPN(
      {
        accumulator[i][0] = LoadUnalignedDword(compressed_ptr[i * 4]);
        accumulator[i][1] = LoadUnalignedDword(compressed_ptr[i * 4 + 1]);
        accumulator[i][2] = LoadUnalignedDword(compressed_ptr[i * 4 + 2]);
        accumulator[i][3] = LoadUnalignedDword(compressed_ptr[i * 4 + 3]);
      },
      4);
}

// Reads the 11 bit header on the compressed data and initializes some important
// vectors.
MT21_ALWAYS_INLINE uint8x16_t
VectorReadCompressedHeader(uint32x4_t* accumulator,
                           uint32x4_t* outstanding_reads,
                           uint32x4_t* escape_codes,
                           uint32x4_t* escape_binary_len_diff,
                           uint32x4_t* k_vals,
                           uint32x4_t* dword_solid_color_mask,
                           uint8x16_t* solid_color_mask,
                           uint8_t** compressed_ptr) {
  // Parse out our K value.
  // k = (accumulator >> 29) + 1
  // 29 comes from 32 - 3, since 32 is the size of the accumulator and 3 is the
  // size of k.
  LOOPN(
      {
        k_vals[i] =
            vaddq_u32(vshrq_n_u32(accumulator[i], 32 - 3), dword_literal_1);
      },
      4)

  // Calculate what our escape code should be for each lane based on the K
  // values.
  // escape_codes = k + 7
  LOOPN({ escape_codes[i] = vaddq_u32(k_vals[i], dword_literal_7); }, 4)

  // Compute the length of the binary components of "escaped" symbols.
  // Note that we abuse the fact that 0xFFFFFFFF == -1
  // escaped_binary_len_diff = 8 - k - (k >= 4)
  LOOPN(
      {
        escape_binary_len_diff[i] =
            vaddq_u32(vsubq_u32(dword_literal_8, k_vals[i]),
                      vcgeq_u32(k_vals[i], dword_literal_4));
      },
      4)

  // Figure out which lanes are actually operating in solid color mode. Yes, we
  // do a lot of wasted computation and then throw away the results for solid
  // color blocks. Unfortunately this is also the price we pay for
  // vectorization.
  // solid_color_mask = 0xFF * (k < 8)
  LOOPN({ dword_solid_color_mask[i] = vcltq_u32(k_vals[i], dword_literal_8); },
        4)
  *solid_color_mask =
      NarrowToU8(dword_solid_color_mask[0], dword_solid_color_mask[1],
                 dword_solid_color_mask[2], dword_solid_color_mask[3]);

  // Parse the top right pixel value
  // accumulator <<= 3
  // top_right = accumulator >> 24
  // accumulator <<= 8
  uint32x4_t top_right[4];
  LOOPN(
      {
        accumulator[i] = vshlq_n_u32(accumulator[i], 3);
        top_right[i] = vshrq_n_u32(accumulator[i], 24);
        accumulator[i] = vshlq_n_u32(accumulator[i], 8);
      },
      4)

  // Manage the accumulator (shift in new bits if possible). For Y subblocks,
  // this isn't strictly necessary because the longest prefix code is 20 bits,
  // and we've only consumed 11 bits, so we should technically have enough to
  // read the first Golomb-Rice symbol. But U subblocks are appended directly to
  // the end of V subblocks with no padding, so it's possible that the subblock
  // we are currently decompressing does not start at a byte boundary, so we can
  // no longer make this assumption.
  LOOPN(
      {
        VectorManageAccumulator(accumulator, outstanding_reads,
                                dword_literal_11, (int)i, compressed_ptr);
      },
      4)

  return NarrowToU8(top_right[0], top_right[1], top_right[2], top_right[3]);
}

// Straightforward vector implementations of the prediction methods. The only
// hangup is that we don't use a lookup table exactly. Neon actually has a
// lookup table instruction, and the first iteration of the code used that, but
// it turns out that using a series of ternary instructions (vbslq_u8) is
// slightly faster.

MT21_ALWAYS_INLINE uint8x16_t VectorFirstRowPrediction(const uint8x16_t right) {
  return right;
}

MT21_ALWAYS_INLINE uint8x16_t VectorLastColPrediction(const uint8x16_t up) {
  return up;
}

MT21_ALWAYS_INLINE uint8x16_t
VectorFirstColPrediction(const uint8x16_t up,
                         const uint8x16_t up_right,
                         const uint8x16_t right) {
  const uint8x16_t min_pred = vminq_u8(up, right);
  const uint8x16_t max_pred = vmaxq_u8(up, right);
  const uint8x16_t right_grad = vreinterpretq_u8_s8(
      vaddq_s8(vreinterpretq_s8_u8(right),
               vsubq_s8(vreinterpretq_s8_u8(up), vreinterpretq_s8_u8(up_right))));
  const uint8x16_t up_right_above_max = vcgtq_u8(up_right, max_pred);
  const uint8x16_t up_right_below_min = vcltq_u8(up_right, min_pred);
  uint8x16_t pred = vbslq_u8(up_right_above_max, max_pred, min_pred);
  pred = vbslq_u8(vorrq_u8(up_right_above_max, up_right_below_min), pred,
                  right_grad);
  return pred;
}

MT21_ALWAYS_INLINE uint8x16_t VectorBodyPrediction(const uint8x16_t up_left,
                                                   const uint8x16_t up,
                                                   const uint8x16_t up_right,
                                                   const uint8x16_t right) {
  uint8x16_t min_pred = vminq_u8(up, right);
  uint8x16_t max_pred = vmaxq_u8(up, right);
  uint8x16_t right_grad = vreinterpretq_u8_s8(
      vaddq_s8(vreinterpretq_s8_u8(right),
               vsubq_s8(vreinterpretq_s8_u8(up), vreinterpretq_s8_u8(up_right))));
  uint8x16_t left_grad = vreinterpretq_u8_s8(
      vaddq_s8(vreinterpretq_s8_u8(right),
               vsubq_s8(vreinterpretq_s8_u8(up), vreinterpretq_s8_u8(up_left))));
  uint8x16_t up_left_above_max = vcgtq_u8(up_left, max_pred);
  uint8x16_t up_left_below_min = vcltq_u8(up_left, min_pred);
  uint8x16_t use_right_grad =
      vandq_u8(vcleq_u8(up_right, max_pred), vcgeq_u8(up_right, min_pred));
  uint8x16_t pred = vbslq_u8(up_left_above_max, max_pred, min_pred);
  pred =
      vbslq_u8(vorrq_u8(up_left_above_max, up_left_below_min), pred, left_grad);
  pred = vbslq_u8(use_right_grad, right_grad, pred);
  return pred;
}

// In order for our vectorized accumulator management to work, we have to
// flip our subblocks vertically. Our decompression routine always decrements
// the compressed data pointer to avoid having to deal with moving to the next
// row. This is a routine for taking all 16 target subblocks, flipping them, and
// copying them into scratch memory.
MT21_ALWAYS_INLINE void SubblockGather(const MT21Subblock* subblock_list,
                                       int start_idx,
                                       uint8_t* aligned_scratch_memory,
                                       uint8_t** compressed_ptr) {
  // Our scratch memory is 4096 bytes. We use the first and last 1KB as a "red
  // zone" to catch any overread from malformed bitstreams. This is much more
  // performant than bounds checking. Our longest Golomb-Rice code is 20-bits,
  // so really our red zone only needs to be
  // 20/8*kMT21SubblockHeight*kMT21SubblockWidth = 160 bytes. We can consider
  // relaxing the red zone size if memory becomes more of an issue.
  aligned_scratch_memory += kMT21RedZoneSize;

  for (size_t i = 0; i < kNumOutputLanes; i++) {
    compressed_ptr[i] = aligned_scratch_memory;
    aligned_scratch_memory += kMT21SubblockSize;
    for (size_t j = 0; j < subblock_list[i + start_idx].len;
         j += kMT21SubblockWidth) {
      memcpy(compressed_ptr[i] + 3 * kMT21SubblockWidth - j,
             subblock_list[i + start_idx].src + j, kMT21SubblockWidth);
    }
    compressed_ptr[i] += kMT21SubblockSize - sizeof(uint32_t);
  }
}

// We compute 1 output per lane with the SIMD decompression algorithm. We could
// store lane individually, but instead we batch the output of all 16
// subblocks, and then do 4 16x16 transposes and write out the results of our
// decompression row by row. This is substantially faster because it's fewer
// instructions and it takes advantage of the write combiner.
//
// The transpose algorithm we use is to break the data into 4x4 blocks, where
// each block is stored in its own register. We then perform 4x4 transposes on
// all 16 of the 4x4 blocks. Then, we rearrange the blocks to complete the
// transpose.
//
// We actually have to transpose the 4x4 blocks in 2 64-bit registers because
// 32-bit ARM lacks a vqtbl1q_u8 instruction.
static const uint8x8_t kTableTranspose4x4UpperIndices = {
    0, 4, 8, 12, 1, 5, 9, 13,
};
static const uint8x8_t kTableTranspose4x4LowerIndices = {
    2, 6, 10, 14, 3, 7, 11, 15,
};
MT21_ALWAYS_INLINE void SubblockTransposeScatter(uint8_t** src_ref,
                                                 uint8_t** decompressed_ptr) {
  uint8_t* src = *src_ref;
  uint32x4x4_t load_regs[4];
  uint32x4x4_t store_regs[4];

  // Load 4x4 blocks
  LOOPN(
      {
        load_regs[i] = vld4q_u32((uint32_t*)src);
        src += 64;
      },
      4)

  // Move the source pointer to the next row.
  src -= 2 * kMT21SubblockWidth * kNumOutputLanes;

  // 4x4 transposes using lookup table
  LOOPN(
      {
        uint8x8x2_t table;
        table.val[0] =
            vget_low_u8(vreinterpretq_u8_u32(load_regs[i / 4].val[i % 4]));
        table.val[1] =
            vget_high_u8(vreinterpretq_u8_u32(load_regs[i / 4].val[i % 4]));
        load_regs[i / 4].val[i % 4] = vcombine_u32(
            vreinterpret_u32_u8(vtbl2_u8(table, kTableTranspose4x4UpperIndices)),
            vreinterpret_u32_u8(
                vtbl2_u8(table, kTableTranspose4x4LowerIndices)));
      },
      16)

  // Rearrange 4x4 blocks. This probably won't generate any instructions since
  // we're basically just renaming some registers?
  LOOPN({ store_regs[i / 4].val[i % 4] = load_regs[i % 4].val[i / 4]; }, 16)

  // Store the rows.
  // vst4q_lane_u32 requires a constant lane argument, so each store is
  // written out.
  vst4q_lane_u32((uint32_t*)decompressed_ptr[0], store_regs[0], 0);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[1], store_regs[0], 1);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[2], store_regs[0], 2);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[3], store_regs[0], 3);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[4], store_regs[1], 0);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[5], store_regs[1], 1);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[6], store_regs[1], 2);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[7], store_regs[1], 3);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[8], store_regs[2], 0);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[9], store_regs[2], 1);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[10], store_regs[2], 2);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[11], store_regs[2], 3);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[12], store_regs[3], 0);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[13], store_regs[3], 1);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[14], store_regs[3], 2);
  vst4q_lane_u32((uint32_t*)decompressed_ptr[15], store_regs[3], 3);

  *src_ref = src;
}

// Decompresses a sublock. We take width and stride parameters to let us recycle
// code between Y subblock and UV subblock decompression routines. UV subblocks
// just halve the width, but skip every other pixel.
//
// Port: split into the header read (VectorDecompressSubblock) and the pixel
// loop (VectorDecompressSubblockPixels), so that chroma batches that contain a
// raw (k = 7) half run a raw-capable copy of the loop and all other batches the
// upstream loop.
MT21_ALWAYS_INLINE void VectorDecompressSubblockPixels(
    uint8_t** compressed_ptr,
    uint8_t* output_buf,
    uint32x4_t* outstanding_reads,
    uint32x4_t* accumulator,
    uint32x4_t* escape_codes,
    uint32x4_t* escape_binary_len_diff,
    uint32x4_t* k_vals,
    uint32x4_t* dword_solid_color_mask,
    const uint8x16_t solid_color_mask,
    uint8x16_t right,
    const int width,
    const int stride,
    const uint32x4_t* raw_mask,
    const uint8x16_t raw_mask8,
    const int raw_capable) {
  const int pixel_distance = stride / width;
  uint8x16_t output, up_left, up, up_right;

// Prediction is not added to raw lanes.
#define MT21_ADD_PREDICTION(out, pred) \
  vaddq_u8((out), raw_capable ? vbicq_u8((pred), raw_mask8) : (pred))
#define MT21_READ_SYMBOL()                                                    \
  VectorReadGolombRiceSymbolEx(accumulator, outstanding_reads, escape_codes, \
                               escape_binary_len_diff, k_vals,               \
                               dword_solid_color_mask, compressed_ptr,       \
                               raw_mask, raw_mask8, raw_capable)

  for (int i = 0; i < width - 1; i++) {
    // Handle first row
    output = MT21_READ_SYMBOL();

    output = vandq_u8(output, solid_color_mask);
    output = MT21_ADD_PREDICTION(output, VectorFirstRowPrediction(right));

    right = output;

    vst1q_u8(output_buf, output);
    output_buf -= pixel_distance * kNumOutputLanes;
  }
  for (size_t y = 1; y < kMT21SubblockHeight; y++) {
    // Handle last col
    up = vld1q_u8(output_buf + stride * kNumOutputLanes);

    output = MT21_READ_SYMBOL();

    output = vandq_u8(output, solid_color_mask);
    output = MT21_ADD_PREDICTION(output, VectorLastColPrediction(up));

    up_right = up;
    right = output;

    vst1q_u8(output_buf, output);
    output_buf -= pixel_distance * kNumOutputLanes;

    up = vld1q_u8(output_buf + stride * kNumOutputLanes);

    for (int x = width - 2; x >= 1; x--) {
      // Handle body
      up_left =
          vld1q_u8(output_buf + (stride - pixel_distance) * kNumOutputLanes);

      output = MT21_READ_SYMBOL();

      output = vandq_u8(output, solid_color_mask);
      output = MT21_ADD_PREDICTION(
          output, VectorBodyPrediction(up_left, up, up_right, right));

      right = output;
      up_right = up;
      up = up_left;

      vst1q_u8(output_buf, output);
      output_buf -= pixel_distance * kNumOutputLanes;
    }
    // Handle first col
    output = MT21_READ_SYMBOL();

    output = vandq_u8(output, solid_color_mask);
    output = MT21_ADD_PREDICTION(output,
                                 VectorFirstColPrediction(up, up_right, right));
    vst1q_u8(output_buf, output);
    output_buf -= pixel_distance * kNumOutputLanes;
  }
#undef MT21_READ_SYMBOL
#undef MT21_ADD_PREDICTION
}

MT21_ALWAYS_INLINE int VectorAnyLane(const uint32x4_t* v) {
  const uint32x4_t any = vorrq_u32(vorrq_u32(v[0], v[1]), vorrq_u32(v[2], v[3]));
#if defined(__aarch64__)
  return vmaxvq_u32(any) != 0;
#else
  const uint32x2_t m = vpmax_u32(vget_low_u32(any), vget_high_u32(any));
  return (vget_lane_u32(m, 0) | vget_lane_u32(m, 1)) != 0;
#endif
}

MT21_ALWAYS_INLINE void VectorDecompressSubblock(uint8_t** compressed_ptr,
                                                 uint8_t* output_buf,
                                                 uint32x4_t* outstanding_reads,
                                                 uint32x4_t* accumulator,
                                                 const int width,
                                                 const int stride) {
  const int pixel_distance = stride / width;

  uint32x4_t escape_codes[4];
  uint32x4_t escape_binary_len_diff[4];
  uint32x4_t k_vals[4];
  uint32x4_t dword_solid_color_mask[4];
  uint8x16_t solid_color_mask;
  uint8x16_t output;

  output = VectorReadCompressedHeader(
      accumulator, outstanding_reads, escape_codes, escape_binary_len_diff,
      k_vals, dword_solid_color_mask, &solid_color_mask, compressed_ptr);
  vst1q_u8(output_buf, output);

  if (width == kMT21SubblockWidth / 2) {
    // FIX(k7-raw): chroma lanes with k = 7 are raw.
    static const uint32x4_t dword_literal_7_k = {7, 7, 7, 7};
    uint32x4_t raw_mask[4];
    LOOPN({ raw_mask[i] = vceqq_u32(k_vals[i], dword_literal_7_k); }, 4)
    if (VectorAnyLane(raw_mask)) {
      const uint8x16_t raw_mask8 =
          NarrowToU8(raw_mask[0], raw_mask[1], raw_mask[2], raw_mask[3]);
      VectorDecompressSubblockPixels(
          compressed_ptr, output_buf - pixel_distance * kNumOutputLanes,
          outstanding_reads, accumulator, escape_codes, escape_binary_len_diff,
          k_vals, dword_solid_color_mask, solid_color_mask, output, width,
          stride, raw_mask, raw_mask8, 1);
      return;
    }
  }
  VectorDecompressSubblockPixels(
      compressed_ptr, output_buf - pixel_distance * kNumOutputLanes,
      outstanding_reads, accumulator, escape_codes, escape_binary_len_diff,
      k_vals, dword_solid_color_mask, solid_color_mask, output, width, stride,
      NULL, vdupq_n_u8(0), 0);
}

// Main entrypoints for vector decompression (upstream:
// VectorDecompressSubblockHelper<MT21YSubblock / MT21UVSubblock>).
static inline void VectorDecompressSubblockHelperY(
    const MT21YSubblock* subblock_list,
    int start_idx,
    uint8_t* aligned_scratch) {
  uint8_t* compressed_ptr[kNumOutputLanes];
  uint8_t* decompressed_ptr[kNumOutputLanes];
  uint8_t* output_buf = aligned_scratch + 2 * kMT21RedZoneSize +
                        kNumOutputLanes * kMT21SubblockSize - kNumOutputLanes;
  uint32x4_t outstanding_reads[4] = {{0}};
  uint32x4_t accumulator[4];

  SubblockGather(subblock_list, start_idx, aligned_scratch, compressed_ptr);
  for (size_t i = 0; i < kNumOutputLanes; i++) {
    decompressed_ptr[i] = subblock_list[start_idx + i].dest;
  }

  VectorInitializeAccumulator(accumulator, compressed_ptr);

  VectorDecompressSubblock(compressed_ptr, output_buf, outstanding_reads,
                           accumulator, kMT21SubblockWidth, kMT21SubblockWidth);

  output_buf -= kNumOutputLanes * kMT21SubblockWidth - kNumOutputLanes;
  for (int i = 0; i < 4; i++) {
    SubblockTransposeScatter(&output_buf, decompressed_ptr);
    for (int j = 0; j < 16; j++) {
      decompressed_ptr[j] += kMT21SubblockWidth;
    }
  }
}

static inline void VectorDecompressSubblockHelperUV(
    const MT21UVSubblock* subblock_list,
    int start_idx,
    uint8_t* aligned_scratch) {
  uint8_t* compressed_ptr[16];
  uint8_t* decompressed_ptr[16];
  uint8_t* output_buf = aligned_scratch + 2 * kMT21RedZoneSize +
                        kNumOutputLanes * kMT21SubblockSize - kNumOutputLanes;
  uint32x4_t outstanding_reads[4] = {{0}};
  uint32x4_t accumulator[4];

  SubblockGather(subblock_list, start_idx, aligned_scratch, compressed_ptr);
  for (int i = 0; i < 16; i++) {
    decompressed_ptr[i] = subblock_list[start_idx + i].dest;
  }

  VectorInitializeAccumulator(accumulator, compressed_ptr);

  VectorDecompressSubblock(compressed_ptr, output_buf, outstanding_reads,
                           accumulator, kMT21SubblockWidth / 2,
                           kMT21SubblockWidth);
  VectorDecompressSubblock(compressed_ptr, output_buf - 16, outstanding_reads,
                           accumulator, kMT21SubblockWidth / 2,
                           kMT21SubblockWidth);

  output_buf -= 16 * 16 - 16;
  for (int i = 0; i < 4; i++) {
    SubblockTransposeScatter(&output_buf, decompressed_ptr);
    for (int j = 0; j < 16; j++) {
      decompressed_ptr[j] += kMT21SubblockWidth;
    }
  }
}

#endif  // MT21C_HAVE_NEON

////////////////////
// Footer Parsing //
////////////////////

#define kMT21YFooterAlignment ((uint64_t)4096)
#define kMT21UVFooterAlignment ((uint64_t)2048)

// MT21 always puts the footer for the Y plane at the beginning of the last page
// in the buffer. For some reason, it puts the UV plane at the beginning of the
// last half-page, meaning the UV footer buffer is 2048 bytes aligned.
static inline size_t ComputeFooterOffset(size_t plane_size,
                                         size_t buf_size,
                                         size_t alignment) {
  size_t footer_size = plane_size / kMT21BlockSize / 2;
  return ((buf_size - footer_size) & (~(alignment - 1)));
}

// The footer consists of packed 2-bit fields indicating the size of every
// subblock in 16 byte rows.
MT21_ALWAYS_INLINE void ParseBlockMetadata(const uint8_t* footer,
                                           size_t block_idx,
                                           size_t* subblock1_len,
                                           size_t* subblock2_len) {
  // Footer metadata is packed in 2-bit pairs from LSB to MSB. This means we can
  // pack 4 subblocks, or 2 blocks into every byte of footer.
  const uint8_t footer_byte = footer[block_idx / 2];
  *subblock1_len =
      kMT21BlockWidth * (((footer_byte >> ((block_idx % 2) * 4)) & 0x3) + 1);
  *subblock2_len = kMT21BlockWidth *
                   (((footer_byte >> ((block_idx % 2) * 4 + 2)) & 0x3) + 1);
}

// Subblocks with a compressed size of 64 bytes are actually passthrough
// subblocks. This is a handy function for sorting subblocks into passthrough
// and non-passthrough bins. We can just use a memcpy for passthrough, which is
// cheaper than somehow incorporating passthrough logic into our decompression
// routines.
//
// Port: the two bins share one array: compressed subblocks grow up from index
// 0 (bins->n_compressed), passthrough subblocks grow down from the end
// (bins->n_passthrough). |src| and |dest| point at this block.
typedef struct MT21SubblockBins {
  MT21Subblock* list;
  size_t capacity;
  size_t n_compressed;
  size_t n_passthrough;
} MT21SubblockBins;

MT21_ALWAYS_INLINE void BinSubblocks(const uint8_t* src,
                                     const uint8_t* footer,
                                     uint8_t* dest,
                                     size_t block_idx,
                                     MT21SubblockBins* bins) {
  size_t subblock1_len, subblock2_len;
  ParseBlockMetadata(footer, block_idx, &subblock1_len, &subblock2_len);
  MT21Subblock subblock1 = {src, dest, subblock1_len};
  MT21Subblock subblock2 = {src + subblock1_len, dest + kMT21SubblockSize,
                            subblock2_len};

  if (subblock1_len == kMT21SubblockSize)
    bins->list[bins->capacity - 1 - bins->n_passthrough++] = subblock1;
  else
    bins->list[bins->n_compressed++] = subblock1;
  if (subblock2_len == kMT21SubblockSize)
    bins->list[bins->capacity - 1 - bins->n_passthrough++] = subblock2;
  else
    bins->list[bins->n_compressed++] = subblock2;
}

#endif  // MT21C_UTIL_H_
