// Copyright 2023 The Chromium Authors
// Copyright (C) 2026 The LineageOS Project (modifications)
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// MODIFIED FILE: port of the encoder helpers of mt21_decompressor_unittest.cc, generalised
// (see ../UPSTREAM; unmodified copy in ../upstream/).
//
// Synthetic MT21C frame generator for tests and benchmarks. Port of the
// encoder helpers in Chromium's mt21_decompressor_unittest.cc (MT21BlockWriter,
// GolombRiceEncode, PredictPixelValue, GenerateRandom*), generalised from
// k = 1 only to every k, solid-colour (k = 8) and passthrough subblocks.

#ifndef MT21C_SYNTH_H_
#define MT21C_SYNTH_H_

#include <stddef.h>
#include <stdint.h>

struct synth_frame {
  unsigned stride, coded_height;
  uint8_t* y;      // MT21C plane 0, y_len bytes (footer included)
  size_t y_len;
  uint8_t* uv;     // MT21C plane 1
  size_t uv_len;
  uint8_t* gold_y;   // expected NV12 luma, stride x coded_height
  uint8_t* gold_uv;  // expected NV12 CbCr, stride x coded_height / 2
};

enum synth_mode {
  SYNTH_UPSTREAM = 0,  // exactly the Chromium perf-test frame: k = 1 only
  SYNTH_MIXED = 1,     // all k, ~6% solid, natural + forced passthrough
};

struct synth_stats {
  size_t compressed, passthrough, solid;
};

void synth_seed(uint64_t seed);
uint32_t synth_rand(void);
int synth_make(struct synth_frame* f, unsigned stride, unsigned coded_height,
               enum synth_mode mode, struct synth_stats* st);
void synth_free(struct synth_frame* f);

// Independent, unoptimised MM21 -> NV12 detile used to build the golden frame.
void synth_detile(const uint8_t* mm21, unsigned stride, unsigned rows,
                  unsigned tile_h, uint8_t* out);

#endif
