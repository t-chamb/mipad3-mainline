// Copyright 2023 The Chromium Authors
// Copyright (C) 2026 The LineageOS Project (RealVectors.* and Frame.* tests)
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MODIFIED FILE: MT21UtilTest.* and MT21DecompressorTest.* are ported from
// Chromium's mt21_util_unittest.cc and mt21_decompressor_unittest.cc (see
// ../UPSTREAM, unmodified copies in ../upstream/); the rest is new.
//
// Tests for the standalone MT21C converter.
//  * MT21UtilTest.*: port of Chromium's mt21_util_unittest.cc, same vectors
//    (Neon tests only where the Neon path is built).
//  * MT21DecompressorTest.TestMT21DecompressorPerfTest: port of
//    mt21_decompressor_unittest.cc (1920x1088 synthetic frame, k = 1).
//  * RealVectors.*: subblocks from real decoder output that upstream decodes
//    wrongly (k=7 raw chroma half; unsigned symbol >= 256 on the Neon path).
//  * Frame.*: extra coverage of this port: all k values, solid and passthrough
//    subblocks, crops, padded strides, threads, strip sizes, scalar vs Neon,
//    the ChromiumOS drm-tests reference converter, and malformed input.

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../src/mt21c_util.h"
#include "mt21c.h"
#include "mt21c_real_vectors.h"
#include "mt21c_synth.h"
// drm-tests reference converter with the k=7 raw fix (test/ref/).
#include "pixel_formats/mt21_converter.h"

static int g_failures;
static int g_checks;

#define ASSERT_TRUE(cond)                                                   \
  do {                                                                      \
    g_checks++;                                                             \
    if (!(cond)) {                                                          \
      fprintf(stderr, "%s:%d: %s: ASSERT_TRUE(%s) failed\n", __FILE__,      \
              __LINE__, __func__, #cond);                                   \
      g_failures++;                                                         \
      return;                                                               \
    }                                                                       \
  } while (0)

#define RUN(t)                                \
  do {                                        \
    int before = g_failures;                  \
    t();                                      \
    printf("[%s] %s\n",                       \
           g_failures == before ? "  OK  " : " FAIL ", #t); \
    fflush(stdout);                           \
  } while (0)

static double now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

/////////////////////////////////////////
// MT21UtilTest (mt21_util_unittest.cc) //
/////////////////////////////////////////

static void MT21UtilTest_TestBitstreamReader(void) {
  uint8_t buf[64] = {
      0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55, 0x55,
      0x55, 0x55, 0x55, 0x55, 0x55, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xFF, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
      0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  };
  MT21BitstreamReader reader;
  MT21BitstreamReaderInit(&reader, buf);

  ASSERT_TRUE(MT21BitstreamReaderReadNBits(&reader, 0) == 0x00);
  ASSERT_TRUE(MT21BitstreamReaderPeekNBits(&reader, 8) == 0x55);
  MT21BitstreamReaderDiscardNBits(&reader, 1);
  ASSERT_TRUE(MT21BitstreamReaderReadNBits(&reader, 7) == 0x55);
  MT21BitstreamReaderDiscardNBits(&reader, 24);
  MT21BitstreamReaderDiscardNBits(&reader, 32);
  MT21BitstreamReaderDiscardNBits(&reader, 32);
  MT21BitstreamReaderDiscardNBits(&reader, 32);
  ASSERT_TRUE(MT21BitstreamReaderReadNBits(&reader, 8) == 0xFF);
}

static void MT21UtilTest_TestReadGolombRiceSymbol(void) {
  const int k = 2;
  uint8_t buf[64] = {0};
  // 00=0  010=1  011=-1 1000=2  11111111100000001=-18
  buf[15] = 0x13;  // 0b00010011
  buf[14] = 0x8F;  // 0b10001111
  buf[13] = 0xF8;  // 0b11111000
  buf[12] = 0x08;  // 0b00001000
  MT21BitstreamReader reader;
  MT21BitstreamReaderInit(&reader, buf);

  ASSERT_TRUE(ReadGolombRiceSymbol(&reader, k) == 0);
  ASSERT_TRUE(ReadGolombRiceSymbol(&reader, k) == 1);
  ASSERT_TRUE(ReadGolombRiceSymbol(&reader, k) == -1);
  ASSERT_TRUE(ReadGolombRiceSymbol(&reader, k) == 2);
  ASSERT_TRUE(ReadGolombRiceSymbol(&reader, k) == -18);
}

static GolombRiceTableEntry g_cache[kGolombRiceCacheSize];

static void MT21UtilTest_TestFastReadGolombRiceSymbol(void) {
  PopulateGolombRiceCache(g_cache);
  const int k = 2;
  uint8_t buf[64] = {0};
  buf[15] = 0x13;
  buf[14] = 0x8F;
  buf[13] = 0xF8;
  buf[12] = 0x08;
  MT21BitstreamReader reader;
  MT21BitstreamReaderInit(&reader, buf);
  const GolombRiceTableEntry* t = g_cache + (k - 1) * kGolombRiceTableSize;

  ASSERT_TRUE(g_cache[0].in_size);
  ASSERT_TRUE(FastReadGolombRiceSymbol(&reader, k, t) == 0);
  ASSERT_TRUE(FastReadGolombRiceSymbol(&reader, k, t) == 1);
  ASSERT_TRUE(FastReadGolombRiceSymbol(&reader, k, t) == -1);
  ASSERT_TRUE(FastReadGolombRiceSymbol(&reader, k, t) == 2);
  ASSERT_TRUE(FastReadGolombRiceSymbol(&reader, k, t) == -18);
}

static void MT21UtilTest_TestPredictionMethods(void) {
  ASSERT_TRUE(FirstRowPrediction(0x80) == 0x80);

  ASSERT_TRUE(LastColPrediction(0x80) == 0x80);

  ASSERT_TRUE(FirstColPrediction(0x80, 0x7E, 0x70) == 0x72);
  ASSERT_TRUE(FirstColPrediction(0x80, 0x83, 0x70) == 0x80);
  ASSERT_TRUE(FirstColPrediction(0x80, 0x6F, 0x70) == 0x70);

  ASSERT_TRUE(BodyPrediction(0x81, 0x80, 0x7E, 0x70) == 0x72);
  ASSERT_TRUE(BodyPrediction(0x7F, 0x80, 0x83, 0x70) == 0x71);
  ASSERT_TRUE(BodyPrediction(0x82, 0x80, 0x83, 0x70) == 0x80);
  ASSERT_TRUE(BodyPrediction(0x6F, 0x80, 0x83, 0x70) == 0x70);
}

static void MT21UtilTest_TestSolidColorBlocks(void) {
  PopulateGolombRiceCache(g_cache);
  uint8_t buf[64] = {0};
  uint8_t dest_buf[64] = {0};

  buf[15] = 0xF0;
  buf[14] = 0x1D;
  buf[13] = 0xFC;
  MT21YSubblock y_subblock = {buf, dest_buf, 0};
  DecompressSubblockHelperY(y_subblock, g_cache);
  for (size_t i = 0; i < 64; i++) {
    ASSERT_TRUE(dest_buf[i] == 0x80);
  }

  MT21UVSubblock uv_subblock = {buf, dest_buf, 0};
  DecompressSubblockHelperUV(uv_subblock, g_cache);
  for (size_t i = 0; i < 64; i++) {
    if (i % 2) {
      ASSERT_TRUE(dest_buf[i] == 0x80);
    } else {
      ASSERT_TRUE(dest_buf[i] == 0x7F);
    }
  }
}

static const uint8_t kCompressedBlock[64] = {
    0x00, 0x00, 0x40, 0x49, 0x01, 0x22, 0x29, 0x02, 0x08, 0x43, 0x41,
    0x20, 0x02, 0x08, 0x48, 0x1A, 0x00, 0x00, 0x00, 0x00, 0x20, 0x08,
    0x20, 0x10, 0x80, 0x10, 0x00, 0x84, 0x45, 0x01, 0x08, 0x1B, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};
static const uint8_t kExpectedBlock[64] = {
    0xD4, 0xD4, 0xD4, 0xD4, 0xD4, 0xD4, 0xD4, 0xD4, 0xD3, 0xD3, 0xD3,
    0xD3, 0xD3, 0xD3, 0xD2, 0xD2, 0xD4, 0xD4, 0xD4, 0xD4, 0xD4, 0xD5,
    0xD5, 0xD5, 0xD5, 0xD4, 0xD4, 0xD4, 0xD4, 0xD4, 0xD3, 0xD3, 0xD5,
    0xD5, 0xD5, 0xD6, 0xD6, 0xD6, 0xD6, 0xD6, 0xD6, 0xD6, 0xD6, 0xD6,
    0xD6, 0xD5, 0xD5, 0xD5, 0xD6, 0xD6, 0xD7, 0xD7, 0xD7, 0xD7, 0xD8,
    0xD8, 0xD8, 0xD8, 0xD8, 0xD8, 0xD8, 0xD7, 0xD7, 0xD6,
};

static void MT21UtilTest_TestCompressedBlocks(void) {
  PopulateGolombRiceCache(g_cache);
  uint8_t buf[64];
  memcpy(buf, kCompressedBlock, 64);
  uint8_t dest_buf[64] = {0};

  MT21YSubblock y_subblock = {buf, dest_buf, 0};
  DecompressSubblockHelperY(y_subblock, g_cache);
  for (size_t i = 0; i < 64; i++) {
    ASSERT_TRUE(dest_buf[i] == kExpectedBlock[i]);
  }
}

#if MT21C_HAVE_NEON
static void MT21UtilTest_TestVectorReadGolombRiceSymbol(void) {
  uint32x4_t accumulator[4];
  uint32x4_t outstanding_reads[4] = {{0}};
  uint32x4_t escape_codes[4];
  uint32x4_t escape_binary_len_diff[4];
  uint32x4_t k_vals[4];
  uint32x4_t dword_solid_color_mask[4];
  uint8x16_t solid_color_mask;
  uint8_t buf[64] = {0};
  // 001=(k=2)  10000000=(top_right=0x80)
  buf[63] = 0x30;  // 0b00110000
  // 00=0  010=1
  buf[62] = 0x02;  // 0b00000010
  // 011=-1  1000=2  11111111100000001=-18
  buf[61] = 0x71;  // 0b01110001
  buf[60] = 0xFF;
  buf[59] = 0x01;
  uint8_t* compressed_ptr[16];
  for (int i = 0; i < 16; i++)
    compressed_ptr[i] = buf + 60;

  VectorInitializeAccumulator(accumulator, compressed_ptr);

  uint8x16_t top_right = VectorReadCompressedHeader(
      accumulator, outstanding_reads, escape_codes, escape_binary_len_diff,
      k_vals, dword_solid_color_mask, &solid_color_mask, compressed_ptr);
  for (int i = 0; i < 16; i++) {
    ASSERT_TRUE(top_right[i] == 0x80);
    ASSERT_TRUE(k_vals[i / 4][i % 4] == 2);
  }

  static const int expected[] = {0, 1, -1, 2, -18};
  for (int n = 0; n < 5; n++) {
    uint8x16_t symbol = VectorReadGolombRiceSymbol(
        accumulator, outstanding_reads, escape_codes, escape_binary_len_diff,
        k_vals, dword_solid_color_mask, compressed_ptr);
    for (int i = 0; i < 16; i++) {
      ASSERT_TRUE(vreinterpretq_s8_u8(symbol)[i] == expected[n]);
    }
  }
}

static void MT21UtilTest_TestVectorPredictionMethods(void) {
  uint8x16_t pred;
#define ALL16(v, x)                    \
  for (int i = 0; i < 16; i++) {       \
    ASSERT_TRUE((v)[i] == (x));        \
  }
  pred = VectorFirstRowPrediction(vdupq_n_u8(0x80));
  ALL16(pred, 0x80)
  pred = VectorLastColPrediction(vdupq_n_u8(0x80));
  ALL16(pred, 0x80)
  pred = VectorFirstColPrediction(vdupq_n_u8(0x80), vdupq_n_u8(0x7E),
                                  vdupq_n_u8(0x70));
  ALL16(pred, 0x72)
  pred = VectorFirstColPrediction(vdupq_n_u8(0x80), vdupq_n_u8(0x83),
                                  vdupq_n_u8(0x70));
  ALL16(pred, 0x80)
  pred = VectorFirstColPrediction(vdupq_n_u8(0x80), vdupq_n_u8(0x6F),
                                  vdupq_n_u8(0x70));
  ALL16(pred, 0x70)
  pred = VectorBodyPrediction(vdupq_n_u8(0x81), vdupq_n_u8(0x80),
                              vdupq_n_u8(0x7E), vdupq_n_u8(0x70));
  ALL16(pred, 0x72)
  pred = VectorBodyPrediction(vdupq_n_u8(0x7F), vdupq_n_u8(0x80),
                              vdupq_n_u8(0x83), vdupq_n_u8(0x70));
  ALL16(pred, 0x71)
  pred = VectorBodyPrediction(vdupq_n_u8(0x82), vdupq_n_u8(0x80),
                              vdupq_n_u8(0x83), vdupq_n_u8(0x70));
  ALL16(pred, 0x80)
  pred = VectorBodyPrediction(vdupq_n_u8(0x6F), vdupq_n_u8(0x80),
                              vdupq_n_u8(0x83), vdupq_n_u8(0x70));
  ALL16(pred, 0x70)
#undef ALL16
}

static void MT21UtilTest_TestSubblockGather(void) {
  uint8_t buf[64] = {
      48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63,
      32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, 43, 44, 45, 46, 47,
      16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31,
      0,  1,  2,  3,  4,  5,  6,  7,  8,  9,  10, 11, 12, 13, 14, 15,
  };
  static uint8_t scratch[kMT21ScratchMemorySize] __attribute__((aligned(16)));
  MT21Subblock subblock_list[16];
  uint8_t* compressed_ptr[16];

  for (int i = 0; i < 16; i++) {
    subblock_list[i] = (MT21Subblock){buf, NULL, 64};
  }

  SubblockGather(subblock_list, 0, scratch, compressed_ptr);

  for (int i = 0; i < 16; i++) {
    for (int j = 0; j < 64; j++) {
      ASSERT_TRUE(scratch[1024 + 64 * i + j] == j);
    }
  }
}

static void MT21UtilTest_TestSubblockTransposeScatter(void) {
  uint8_t buf[256] __attribute__((aligned(16)));
  uint8_t* src = buf;
  uint8_t dest_buf[256];
  uint8_t* decompressed_ptr[16];

  for (int i = 0; i < 16; i++) {
    decompressed_ptr[i] = dest_buf + 16 * i;
  }

  for (int i = 0; i < 16; i++) {
    for (int j = 0; j < 16; j++) {
      buf[j * 16 + i] = (uint8_t)(i * 16 + j);
    }
  }

  SubblockTransposeScatter(&src, decompressed_ptr);

  for (int i = 0; i < 16; i++) {
    for (int j = 0; j < 16; j++) {
      ASSERT_TRUE(dest_buf[i * 16 + j] == i * 16 + j);
    }
  }
}

static void MT21UtilTest_TestVectorSolidColorBlocks(void) {
  uint8_t buf[64] = {0};
  static uint8_t dest_buf[64 * 16];
  MT21YSubblock y_subblocks[16];
  MT21UVSubblock uv_subblocks[16];
  static uint8_t scratch[kMT21ScratchMemorySize] __attribute__((aligned(16)));

  memset(dest_buf, 0, sizeof(dest_buf));
  buf[15] = 0xF0;
  buf[14] = 0x1D;
  buf[13] = 0xFC;
  for (int i = 0; i < 16; i++) {
    y_subblocks[i] = (MT21Subblock){buf, dest_buf + 64 * i, 16};
    uv_subblocks[i] = (MT21Subblock){buf, dest_buf + 64 * i, 16};
  }

  VectorDecompressSubblockHelperY(y_subblocks, 0, scratch);
  for (int i = 0; i < 64 * 16; i++) {
    ASSERT_TRUE(dest_buf[i] == 0x80);
  }

  memset(dest_buf, 0, 64 * 16);
  VectorDecompressSubblockHelperUV(uv_subblocks, 0, scratch);
  for (int i = 0; i < 64 * 16; i++) {
    if (i % 2) {
      ASSERT_TRUE(dest_buf[i] == 0x80);
    } else {
      ASSERT_TRUE(dest_buf[i] == 0x7F);
    }
  }
}

static void MT21UtilTest_TestVectorCompressedBlocks(void) {
  uint8_t buf[64];
  memcpy(buf, kCompressedBlock, 64);
  static uint8_t dest_buf[64 * 16];
  MT21YSubblock y_subblocks[16];
  static uint8_t scratch[kMT21ScratchMemorySize] __attribute__((aligned(16)));

  memset(dest_buf, 0, sizeof(dest_buf));
  for (int i = 0; i < 16; i++) {
    y_subblocks[i] = (MT21Subblock){buf, dest_buf + 64 * i, 16};
  }

  VectorDecompressSubblockHelperY(y_subblocks, 0, scratch);
  for (int i = 0; i < 64 * 16; i++) {
    ASSERT_TRUE(dest_buf[i] == kExpectedBlock[i % 64]);
  }
}
#endif  // MT21C_HAVE_NEON

static void MT21UtilTest_TestSubblockBinning(void) {
  static uint8_t footer[kMT21ScratchMemorySize]
      __attribute__((aligned(kMT21YFooterAlignment)));
  memset(footer, 0, sizeof(footer));
  footer[0] = 0x07;  // 0b00000111
  MT21Subblock list[4];
  MT21SubblockBins bins = {list, 4, 0, 0};

  ASSERT_TRUE(ComputeFooterOffset(512, sizeof(footer), kMT21YFooterAlignment) ==
              0);

  BinSubblocks((const uint8_t*)0xDEADBEEF, footer, (uint8_t*)0xC0FFEE, 0,
               &bins);

  ASSERT_TRUE(bins.n_compressed == 1);
  ASSERT_TRUE(bins.n_passthrough == 1);

  const MT21Subblock* compressed = &bins.list[0];
  const MT21Subblock* passthrough = &bins.list[bins.capacity - 1];
  ASSERT_TRUE((uint64_t)(uintptr_t)compressed->src == 0xDEADBEEF + 64);
  ASSERT_TRUE((uint64_t)(uintptr_t)compressed->dest == 0xC0FFEE + 64);
  ASSERT_TRUE(compressed->len == 32);

  ASSERT_TRUE((uint64_t)(uintptr_t)passthrough->src == 0xDEADBEEF);
  ASSERT_TRUE((uint64_t)(uintptr_t)passthrough->dest == 0xC0FFEE);
  ASSERT_TRUE(passthrough->len == 64);
}

///////////////////////////////////////////////
// RealVectors: regressions from decoder output //
///////////////////////////////////////////////

static void RealVectors_ScalarSym256Y(void) {
  PopulateGolombRiceCache(g_cache);
  uint8_t out[64];
  DecompressSubblockHelperY((MT21Subblock){kRealSym256Y, out, 48}, g_cache);
  ASSERT_TRUE(memcmp(out, kRealSym256YExpected, 64) == 0);
}

static void RealVectors_ScalarRawUV(void) {
  PopulateGolombRiceCache(g_cache);
  uint8_t out[64];
  DecompressSubblockHelperUV((MT21Subblock){kRealRawUV, out, 48}, g_cache);
  ASSERT_TRUE(memcmp(out, kRealRawUVExpected, 64) == 0);
  DecompressSubblockHelperUV((MT21Subblock){kRealPlainUV, out, 48}, g_cache);
  ASSERT_TRUE(memcmp(out, kRealPlainUVExpected, 64) == 0);
}

#if MT21C_HAVE_NEON
static void RealVectors_VectorSym256Y(void) {
  static uint8_t scratch[kMT21ScratchMemorySize] __attribute__((aligned(16)));
  static uint8_t dest[64 * 16];
  MT21Subblock list[16];
  // Mix the real subblock with upstream's compressed test block.
  for (int i = 0; i < 16; i++) {
    list[i] = (i % 3) ? (MT21Subblock){kRealSym256Y, dest + 64 * i, 48}
                      : (MT21Subblock){kCompressedBlock, dest + 64 * i, 32};
  }
  VectorDecompressSubblockHelperY(list, 0, scratch);
  for (int i = 0; i < 16; i++) {
    ASSERT_TRUE(memcmp(dest + 64 * i,
                       (i % 3) ? kRealSym256YExpected : kExpectedBlock, 64) == 0);
  }
}

static void RealVectors_VectorRawUV(void) {
  static uint8_t scratch[kMT21ScratchMemorySize] __attribute__((aligned(16)));
  static uint8_t dest[64 * 16];
  MT21Subblock list[16];
  // Lanes with and without a raw half in the same batch.
  for (int i = 0; i < 16; i++) {
    list[i] = (i % 4 == 1) ? (MT21Subblock){kRealRawUV, dest + 64 * i, 48}
                           : (MT21Subblock){kRealPlainUV, dest + 64 * i, 48};
  }
  VectorDecompressSubblockHelperUV(list, 0, scratch);
  for (int i = 0; i < 16; i++) {
    ASSERT_TRUE(memcmp(dest + 64 * i,
                       (i % 4 == 1) ? kRealRawUVExpected : kRealPlainUVExpected,
                       64) == 0);
  }
  // All lanes raw.
  for (int i = 0; i < 16; i++)
    list[i] = (MT21Subblock){kRealRawUV, dest + 64 * i, 48};
  VectorDecompressSubblockHelperUV(list, 0, scratch);
  for (int i = 0; i < 16; i++) {
    ASSERT_TRUE(memcmp(dest + 64 * i, kRealRawUVExpected, 64) == 0);
  }
}
#endif  // MT21C_HAVE_NEON

///////////////////////////////////////////////////////
// MT21DecompressorTest (mt21_decompressor_unittest.cc) //
///////////////////////////////////////////////////////

static int g_perf_iters = 20;

static void MT21DecompressorTest_TestMT21DecompressorPerfTest(void) {
  const unsigned w = 1920, h = 1088;
  struct synth_frame f;
  synth_seed(1);
  ASSERT_TRUE(synth_make(&f, w, h, SYNTH_UPSTREAM, NULL) == 0);
  uint8_t* dy = aligned_alloc(16, (size_t)w * h);
  uint8_t* duv = aligned_alloc(16, (size_t)w * h / 2);
  memset(dy, 0, (size_t)w * h);
  memset(duv, 0, (size_t)w * h / 2);

  // Upstream uses its fixed 4-thread split; the port's default is 1 thread.
  mt21c_converter* c = mt21c_create(1);
  ASSERT_TRUE(c != NULL);
  double t0 = now_ms();
  for (int i = 0; i < g_perf_iters; i++) {
    ASSERT_TRUE(mt21c_to_nv12(c, f.y, f.y_len, f.uv, f.uv_len, w, h, dy, w,
                              duv, w, w, h) == 0);
  }
  double dt = (now_ms() - t0) / g_perf_iters;
  printf("  decompress_latency %.0f us/frame (1 thread, %s, %.1f Mpx/s)\n",
         dt * 1e3, mt21c_have_neon() ? "neon" : "scalar",
         (double)w * h / dt / 1e3);
  mt21c_destroy(c);

  for (size_t i = 0; i < (size_t)w * h; i++) {
    ASSERT_TRUE(dy[i] == f.gold_y[i]);
  }
  for (size_t i = 0; i < (size_t)w * h / 2; i++) {
    ASSERT_TRUE(duv[i] == f.gold_uv[i]);
  }
  free(dy);
  free(duv);
  synth_free(&f);
}

///////////////////////////////
// Frame.*: tests of this port //
///////////////////////////////

// Converts |f| (cropped to w x h, into padded strides) and compares with the
// golden frame; also checks that the padding was not touched.
static int check_frame(const struct synth_frame* f, unsigned w, unsigned h,
                       unsigned threads, unsigned strip, unsigned flags) {
  const size_t pad = 40;
  const size_t ys = w + pad, uvs = ((w + 1) & ~1u) + pad;
  const unsigned uvh = (h + 1) / 2;
  uint8_t* dy = malloc(ys * h);
  uint8_t* duv = malloc(uvs * uvh);
  memset(dy, 0xA5, ys * h);
  memset(duv, 0xA5, uvs * uvh);
  mt21c_converter* c = mt21c_create(threads);
  mt21c_set_strip_rows(c, strip);
  mt21c_set_flags(c, flags);
  int bad = 0;
  for (int rep = 0; rep < 2 && !bad; rep++) {  // second run reuses buffers
    if (mt21c_to_nv12(c, f->y, f->y_len, f->uv, f->uv_len, f->stride,
                      f->coded_height, dy, ys, duv, uvs, w, h) != 0) {
      bad = 1;
      break;
    }
    for (unsigned y = 0; y < h && !bad; y++) {
      if (memcmp(dy + y * ys, f->gold_y + (size_t)y * f->stride, w))
        bad = 2;
      for (size_t x = w; x < ys; x++)
        if (dy[y * ys + x] != 0xA5)
          bad = 3;
    }
    for (unsigned y = 0; y < uvh && !bad; y++) {
      unsigned rb = (w + 1) & ~1u;
      if (memcmp(duv + y * uvs, f->gold_uv + (size_t)y * f->stride, rb))
        bad = 4;
      for (size_t x = rb; x < uvs; x++)
        if (duv[y * uvs + x] != 0xA5)
          bad = 5;
    }
  }
  if (bad)
    fprintf(stderr, "  check_frame %ux%u (coded %ux%u) threads=%u strip=%u "
            "flags=%u: failure %d\n", w, h, f->stride, f->coded_height,
            threads, strip, flags, bad);
  mt21c_destroy(c);
  free(dy);
  free(duv);
  return bad;
}

static void Frame_MixedContentAllConfigs(void) {
  static const unsigned sizes[][2] = {
      {64, 64}, {176, 160}, {1280, 736}, {1920, 1088}, {4096, 2304},
  };
  for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
    struct synth_frame f;
    struct synth_stats st;
    synth_seed(100 + s);
    ASSERT_TRUE(synth_make(&f, sizes[s][0], sizes[s][1], SYNTH_MIXED, &st) == 0);
    if (s == 3)
      printf("  1920x1088 mixed: %zu compressed, %zu passthrough, %zu solid "
             "subblocks\n", st.compressed, st.passthrough, st.solid);
    ASSERT_TRUE(st.compressed && st.passthrough && st.solid);
    ASSERT_TRUE(check_frame(&f, f.stride, f.coded_height, 1, 2, 0) == 0);
    ASSERT_TRUE(check_frame(&f, f.stride, f.coded_height, 1, 1,
                            MT21C_FLAG_SCALAR_ONLY) == 0);
    ASSERT_TRUE(check_frame(&f, f.stride, f.coded_height, 3, 1, 0) == 0);
    ASSERT_TRUE(check_frame(&f, f.stride, f.coded_height, 6, 3, 0) == 0);
    ASSERT_TRUE(check_frame(&f, f.stride, f.coded_height, 2, 1000, 0) == 0);
    synth_free(&f);
  }
}

static void Frame_CropsAndOddSizes(void) {
  struct synth_frame f;
  synth_seed(7);
  ASSERT_TRUE(synth_make(&f, 1920, 1088, SYNTH_MIXED, NULL) == 0);
  static const unsigned crops[][2] = {
      {1920, 1080}, {1919, 1079}, {1, 1}, {17, 33}, {1904, 1057}, {640, 360},
  };
  for (size_t i = 0; i < sizeof(crops) / sizeof(crops[0]); i++) {
    ASSERT_TRUE(check_frame(&f, crops[i][0], crops[i][1], 1, 2, 0) == 0);
    ASSERT_TRUE(check_frame(&f, crops[i][0], crops[i][1], 4, 1, 0) == 0);
  }
  synth_free(&f);
}

// Planar chroma (struct mt21c_dst with uv == NULL) must be the NV12 chroma
// split into Cb and Cr, for crops of every parity and with threads.
static void Frame_PlanarChromaMatchesNV12(void) {
  struct synth_frame f;
  synth_seed(11);
  ASSERT_TRUE(synth_make(&f, 1920, 1088, SYNTH_MIXED, NULL) == 0);
  static const unsigned crops[][2] = {
      {1920, 1080}, {1919, 1079}, {1, 1}, {17, 33}, {641, 361}, {1280, 720},
  };
  const size_t ys = 1984, cs = 1000;  // strides above the width, as gralloc's
  uint8_t* y1 = malloc(ys * 1088);
  uint8_t* y2 = malloc(ys * 1088);
  uint8_t* uv = malloc(ys * 544);
  uint8_t* u = malloc(cs * 544);
  uint8_t* v = malloc(cs * 544);
  for (unsigned threads = 1; threads <= 4; threads += 3) {
    mt21c_converter* c = mt21c_create(threads);
    for (size_t i = 0; i < sizeof(crops) / sizeof(crops[0]); i++) {
      const unsigned w = crops[i][0], h = crops[i][1];
      struct mt21c_src src = {f.y, f.y_len, f.uv, f.uv_len, f.stride, f.coded_height,
                              MT21C_FOOTER_AUTO, MT21C_FOOTER_AUTO, 0, 0};
      struct mt21c_dst nv12 = {y1, ys, uv, ys, NULL, 0, NULL, 0};
      struct mt21c_dst planar = {y2, ys, NULL, 0, u, cs, v, cs};
      memset(u, 0xa5, cs * 544);
      memset(v, 0x5a, cs * 544);
      ASSERT_TRUE(mt21c_convert(c, &src, &nv12, w, h) == 0);
      ASSERT_TRUE(mt21c_convert(c, &src, &planar, w, h) == 0);
      for (unsigned r = 0; r < h; r++)
        ASSERT_TRUE(memcmp(y1 + r * ys, y2 + r * ys, w) == 0);
      for (unsigned r = 0; r < (h + 1) / 2; r++) {
        for (unsigned k = 0; k < (w + 1) / 2; k++) {
          ASSERT_TRUE(u[r * cs + k] == uv[r * ys + 2 * k]);
          ASSERT_TRUE(v[r * cs + k] == uv[r * ys + 2 * k + 1]);
        }
        // nothing written past the plane width
        ASSERT_TRUE(u[r * cs + (w + 1) / 2] == 0xa5);
        ASSERT_TRUE(v[r * cs + (w + 1) / 2] == 0x5a);
      }
      // nothing written below the plane height
      ASSERT_TRUE(u[((h + 1) / 2) * cs] == 0xa5);
    }
    // planar needs both planes and wide enough strides
    struct mt21c_src src = {f.y, f.y_len, f.uv, f.uv_len, f.stride, f.coded_height,
                            MT21C_FOOTER_AUTO, MT21C_FOOTER_AUTO, 0, 0};
    struct mt21c_dst bad1 = {y2, ys, NULL, 0, u, cs, NULL, cs};
    struct mt21c_dst bad2 = {y2, ys, NULL, 0, u, 959, v, cs};
    ASSERT_TRUE(mt21c_convert(c, &src, &bad1, 1920, 1080) == -EINVAL);
    ASSERT_TRUE(mt21c_convert(c, &src, &bad2, 1920, 1080) == -EINVAL);
    mt21c_destroy(c);
  }
  free(y1);
  free(y2);
  free(uv);
  free(u);
  free(v);
  synth_free(&f);
}

static void Frame_MatchesDrmTestsReference(void) {
  // The unoptimised ChromiumOS converter (bit-by-bit reader, plus the k=7 raw
  // fix) on the same input must give the same frame as the generator's golden
  // one.
  static const unsigned sizes[][2] = {{1920, 1088}, {1280, 736}, {4096, 2304}};
  for (size_t s = 0; s < sizeof(sizes) / sizeof(sizes[0]); s++) {
    struct synth_frame f;
    synth_seed(200 + s);
    ASSERT_TRUE(synth_make(&f, sizes[s][0], sizes[s][1], SYNTH_MIXED, NULL) == 0);
    size_t n = (size_t)f.stride * f.coded_height;
    uint8_t* ry = malloc(n);
    uint8_t* ruv = malloc(n / 2);
    convert_mt21_to_nv12(ry, ruv, f.y, f.uv, f.stride, f.coded_height, f.y_len,
                         f.uv_len);
    ASSERT_TRUE(memcmp(ry, f.gold_y, n) == 0);
    ASSERT_TRUE(memcmp(ruv, f.gold_uv, n / 2) == 0);
    free(ry);
    free(ruv);
    synth_free(&f);
  }
}

static void Frame_FooterHelpersMatchReference(void) {
  // Same rules as drm-tests' compute_mt21_min_{y,uv}_size().
  ASSERT_TRUE(mt21c_min_y_len(1920, 1088) == compute_mt21_min_y_size(1920, 1088));
  ASSERT_TRUE(mt21c_min_uv_len(1920, 1088) ==
              compute_mt21_min_uv_size(1920, 1088));
  ASSERT_TRUE(mt21c_min_y_len(1280, 736) == compute_mt21_min_y_size(1280, 736));
  ASSERT_TRUE(mt21c_min_uv_len(1280, 736) == compute_mt21_min_uv_size(1280, 736));
  ASSERT_TRUE(mt21c_footer_offset(1920, 1088, mt21c_min_y_len(1920, 1088), 0) ==
              1920 * 1088);
}

static void Frame_RejectsBadGeometry(void) {
  struct synth_frame f;
  synth_seed(9);
  ASSERT_TRUE(synth_make(&f, 256, 64, SYNTH_MIXED, NULL) == 0);
  static uint8_t dy[256 * 64], duv[256 * 32];
  mt21c_converter* c = mt21c_create(1);
  // Stride not a multiple of 16, height not a multiple of 32, crop too big,
  // destination stride too small, plane buffer too short.
  ASSERT_TRUE(mt21c_to_nv12(c, f.y, f.y_len, f.uv, f.uv_len, 250, 64, dy, 256,
                            duv, 256, 240, 64) == -EINVAL);
  ASSERT_TRUE(mt21c_to_nv12(c, f.y, f.y_len, f.uv, f.uv_len, 256, 60, dy, 256,
                            duv, 256, 256, 60) == -EINVAL);
  ASSERT_TRUE(mt21c_to_nv12(c, f.y, f.y_len, f.uv, f.uv_len, 256, 64, dy, 256,
                            duv, 256, 257, 64) == -EINVAL);
  ASSERT_TRUE(mt21c_to_nv12(c, f.y, f.y_len, f.uv, f.uv_len, 256, 64, dy, 255,
                            duv, 256, 256, 64) == -EINVAL);
  ASSERT_TRUE(mt21c_to_nv12(c, f.y, 256 * 64, f.uv, f.uv_len, 256, 64, dy, 256,
                            duv, 256, 256, 64) == -EINVAL);
  ASSERT_TRUE(mt21c_to_nv12(c, f.y, f.y_len, f.uv, f.uv_len, 256, 64, dy, 256,
                            duv, 256, 256, 64) == 0);
  mt21c_destroy(c);
  synth_free(&f);
}

static void Frame_FooterBasisIsSizeimage(void) {
  // The hardware places the footer against the format's sizeimage (the
  // firmware's fb_sz). A buffer can be longer (CREATE_BUFS, DMABUF): the
  // caller passes sizeimage as y_len/uv_len and the mapped length as
  // y_buf_len/uv_buf_len.
  struct synth_frame f;
  synth_seed(31);
  ASSERT_TRUE(synth_make(&f, 256, 64, SYNTH_MIXED, NULL) == 0);
  const size_t extra = 3 * 4096;
  uint8_t* by = malloc(f.y_len + extra);
  uint8_t* buv = malloc(f.uv_len + extra);
  memset(by, 0xA5, f.y_len + extra);
  memset(buv, 0x5A, f.uv_len + extra);
  memcpy(by, f.y, f.y_len);
  memcpy(buv, f.uv, f.uv_len);
  static uint8_t dy[256 * 64], duv[256 * 32];
  mt21c_converter* c = mt21c_create(1);

  struct mt21c_src src = {
      .y = by, .y_len = f.y_len, .uv = buv, .uv_len = f.uv_len,
      .stride = 256, .coded_height = 64,
      .y_footer = MT21C_FOOTER_AUTO, .uv_footer = MT21C_FOOTER_AUTO,
      .y_buf_len = f.y_len + extra, .uv_buf_len = f.uv_len + extra,
  };
  struct mt21c_dst dst = {dy, 256, duv, 256, NULL, 0, NULL, 0};
  ASSERT_TRUE(mt21c_convert(c, &src, &dst, 256, 64) == 0);
  ASSERT_TRUE(memcmp(dy, f.gold_y, sizeof(dy)) == 0);
  ASSERT_TRUE(memcmp(duv, f.gold_uv, sizeof(duv)) == 0);

  // The old basis (the plane length) reads the footer from the wrong page:
  // the call "succeeds" with wrong pixels. This is what the API now avoids.
  struct mt21c_src wrong = src;
  wrong.y_len = f.y_len + extra;
  wrong.uv_len = f.uv_len + extra;
  wrong.y_buf_len = wrong.uv_buf_len = 0;
  ASSERT_TRUE(mt21c_convert(c, &wrong, &dst, 256, 64) == 0);
  ASSERT_TRUE(memcmp(dy, f.gold_y, sizeof(dy)) != 0);

  // A buffer shorter than sizeimage (e.g. allocated before a resolution
  // change) is refused.
  struct mt21c_src short_buf = src;
  short_buf.y_buf_len = f.y_len - 1;
  ASSERT_TRUE(mt21c_convert(c, &short_buf, &dst, 256, 64) == -EINVAL);
  short_buf = src;
  short_buf.uv_buf_len = f.uv_len - 1;
  ASSERT_TRUE(mt21c_convert(c, &short_buf, &dst, 256, 64) == -EINVAL);

  // Explicit footer offsets near SIZE_MAX used to wrap the bounds check.
  struct mt21c_src big = src;
  big.y_footer = (size_t)-2;
  ASSERT_TRUE(mt21c_convert(c, &big, &dst, 256, 64) == -EINVAL);
  big.y_footer = (size_t)-1 - 64;
  ASSERT_TRUE(mt21c_convert(c, &big, &dst, 256, 64) == -EINVAL);
  big = src;
  big.uv_footer = (size_t)-2;
  ASSERT_TRUE(mt21c_convert(c, &big, &dst, 256, 64) == -EINVAL);
  // Footer inside the tiles, or with its used part past the end.
  big = src;
  big.y_footer = 100;
  ASSERT_TRUE(mt21c_convert(c, &big, &dst, 256, 64) == -EINVAL);
  big.y_footer = f.y_len - 1;
  ASSERT_TRUE(mt21c_convert(c, &big, &dst, 256, 64) == -EINVAL);
  // Explicit offset equal to the automatic one works.
  big.y_footer = mt21c_footer_offset(256, 64, f.y_len, 0);
  big.uv_footer = mt21c_footer_offset(256, 64, f.uv_len, 1);
  ASSERT_TRUE(mt21c_convert(c, &big, &dst, 256, 64) == 0);
  ASSERT_TRUE(memcmp(dy, f.gold_y, sizeof(dy)) == 0);
  // Too-small sizeimage: no footer offset, and the conversion is refused.
  ASSERT_TRUE(mt21c_footer_offset(256, 64, 256 * 64, 0) == MT21C_FOOTER_AUTO);
  ASSERT_TRUE(mt21c_footer_offset(256, 64, 256 * 32, 1) == MT21C_FOOTER_AUTO);
  // Absurd geometry is refused before any size arithmetic.
  big = src;
  big.stride = 1u << 20;
  ASSERT_TRUE(mt21c_convert(c, &big, &dst, 256, 64) == -EINVAL);
  big = src;
  big.coded_height = 1u << 20;
  ASSERT_TRUE(mt21c_convert(c, &big, &dst, 256, 64) == -EINVAL);

  mt21c_destroy(c);
  free(by);
  free(buv);
  synth_free(&f);
}

static void Frame_MalformedInputIsMemorySafe(void) {
  // Random bytes and footers: the output is garbage but nothing may read or
  // write outside the buffers (run under ASan on the host build). The plane
  // buffers are exactly the minimum size, so the last blocks sit right at the
  // end of the allocation.
  const unsigned w = 128, h = 64;
  for (int iter = 0; iter < 200; iter++) {
    synth_seed(1000 + iter);
    size_t yl = mt21c_min_y_len(w, h), uvl = mt21c_min_uv_len(w, h);
    uint8_t* y = malloc(yl);
    uint8_t* uv = malloc(uvl);
    for (size_t i = 0; i < yl; i++)
      y[i] = (uint8_t)synth_rand();
    for (size_t i = 0; i < uvl; i++)
      uv[i] = (uint8_t)synth_rand();
    if (iter & 1) {  // all-ones bitstreams: longest escape codes everywhere
      memset(y, 0xFF, (size_t)w * h);
      memset(uv, 0xFF, (size_t)w * h / 2);
    }
    uint8_t* dy = malloc((size_t)w * h);
    uint8_t* duv = malloc((size_t)w * h / 2);
    mt21c_converter* c = mt21c_create(iter % 3 + 1);
    mt21c_set_flags(c, (iter & 2) ? MT21C_FLAG_SCALAR_ONLY : 0);
    ASSERT_TRUE(mt21c_to_nv12(c, y, yl, uv, uvl, w, h, dy, w, duv, w, w, h) ==
                0);
    mt21c_destroy(c);
    free(y);
    free(uv);
    free(dy);
    free(duv);
  }
}

int main(int argc, char** argv) {
  if (argc > 1)
    g_perf_iters = atoi(argv[1]);
  printf("mt21c %s tests, %s path\n", MT21C_VERSION,
         mt21c_have_neon() ? "Neon" : "scalar");
  RUN(MT21UtilTest_TestBitstreamReader);
  RUN(MT21UtilTest_TestReadGolombRiceSymbol);
  RUN(MT21UtilTest_TestFastReadGolombRiceSymbol);
  RUN(MT21UtilTest_TestPredictionMethods);
  RUN(MT21UtilTest_TestSolidColorBlocks);
  RUN(MT21UtilTest_TestCompressedBlocks);
#if MT21C_HAVE_NEON
  RUN(MT21UtilTest_TestVectorReadGolombRiceSymbol);
  RUN(MT21UtilTest_TestVectorPredictionMethods);
  RUN(MT21UtilTest_TestSubblockGather);
  RUN(MT21UtilTest_TestSubblockTransposeScatter);
  RUN(MT21UtilTest_TestVectorSolidColorBlocks);
  RUN(MT21UtilTest_TestVectorCompressedBlocks);
#endif
  RUN(MT21UtilTest_TestSubblockBinning);
  RUN(RealVectors_ScalarSym256Y);
  RUN(RealVectors_ScalarRawUV);
#if MT21C_HAVE_NEON
  RUN(RealVectors_VectorSym256Y);
  RUN(RealVectors_VectorRawUV);
#endif
  RUN(MT21DecompressorTest_TestMT21DecompressorPerfTest);
  RUN(Frame_FooterHelpersMatchReference);
  RUN(Frame_MatchesDrmTestsReference);
  RUN(Frame_MixedContentAllConfigs);
  RUN(Frame_CropsAndOddSizes);
  RUN(Frame_PlanarChromaMatchesNV12);
  RUN(Frame_RejectsBadGeometry);
  RUN(Frame_FooterBasisIsSizeimage);
  RUN(Frame_MalformedInputIsMemorySafe);
  printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures ? 1 : 0;
}
