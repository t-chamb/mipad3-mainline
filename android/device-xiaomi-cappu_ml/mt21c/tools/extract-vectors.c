// Copyright (C) 2026 The LineageOS Project
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.
//
// Debug helper: cuts the test/mt21c_real_vectors.h subblocks out of the real dumps.
// Build: gcc -O2 -Isrc -o extract-vectors tools/extract-vectors.c
// Usage: extract-vectors DIR, where DIR holds the decoder's raw capture planes
// vp9-720p-f001.y.mt21 and edge-k7-raw/vp8-720p-arf-f096.c.mt21 (dumped on the tablet).

// Print C test vectors: one luma subblock containing an unsigned symbol >= 256,
// one chroma subblock with a raw (k=7) half and one ordinary chroma subblock.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "mt21c_util.h"
static unsigned char* rd(const char* p, size_t* n) {
  FILE* f = fopen(p, "rb"); fseek(f, 0, SEEK_END); *n = ftell(f); rewind(f);
  unsigned char* b = malloc(*n); fread(b, 1, *n, f); fclose(f); return b; }
static GolombRiceTableEntry cache[kGolombRiceCacheSize];
static void arr(const char* name, const unsigned char* p, int n) {
  printf("static const uint8_t %s[%d] = {", name, n);
  for (int i = 0; i < n; i++) printf("%s0x%02X,", i % 12 ? " " : "\n    ", p[i]); printf("\n};\n"); }
static int maxret(const unsigned char* src, int k_out[2], int chroma) {
  MT21BitstreamReader r; MT21BitstreamReaderInit(&r, src); int m = 0;
  for (int h = 0; h < (chroma ? 2 : 1); h++) {
    int w = chroma ? 8 : 16, k = MT21BitstreamReaderReadNBits(&r, 3) + 1; MT21BitstreamReaderReadNBits(&r, 8); k_out[h] = k;
    if (k == 8) continue;
    for (int i = 0; i < w * 4 - 1; i++) {
      if (k == 7 && chroma) { MT21BitstreamReaderReadNBits(&r, 8); continue; }
      int esc = 7 + k, ones = 0, ret;
      while (MT21BitstreamReaderReadNBits(&r, 1)) if (++ones == esc) break;
      if (ones == esc) ret = MT21BitstreamReaderReadNBits(&r, 8 - (k >= 4)) + ones * (1 << k);
      else if (ones) ret = ones * (1 << k) + MT21BitstreamReaderReadNBits(&r, k);
      else { ret = MT21BitstreamReaderReadNBits(&r, k - 1); if (ret) { ret <<= 1; ret += MT21BitstreamReaderReadNBits(&r, 1); } }
      if (ret > m) m = ret; } }
  return m; }
int main(int argc, char** argv) {
  PopulateGolombRiceCache(cache);
  if (argc != 2) { fprintf(stderr, "usage: %s DIR\n", argv[0]); return 2; }
  const char* M = argv[1];
  char p1[512], p2[512]; size_t n;
  snprintf(p1, sizeof p1, "%s/vp9-720p-f001.y.mt21", M);
  unsigned char* y = rd(p1, &n); size_t fy = ComputeFooterOffset(1280 * 768, n, 4096);
  for (size_t off = 0; off < 1280 * 768; off += 128) { size_t l1, l2; ParseBlockMetadata(y + fy, off / 128, &l1, &l2);
    for (int s = 0; s < 2; s++) { size_t len = s ? l2 : l1; if (len == 64) continue; const unsigned char* src = y + off + (s ? l1 : 0);
      int k[2]; if (maxret(src, k, 0) >= 256) { unsigned char in[64] = {0}, out[64]; memcpy(in, src, len);
        MT21Subblock sb = {in, out, len}; DecompressSubblockHelperY(sb, cache);
        printf("// vp9-720p f001 luma block %zu subblock %d: k=%d, len %zu, unsigned symbol >= 256\n", off / 128, s, k[0], len);
        arr("kRealSym256Y", in, 64); arr("kRealSym256YExpected", out, 64); goto chroma; } } }
chroma:
  snprintf(p2, sizeof p2, "%s/edge-k7-raw/vp8-720p-arf-f096.c.mt21", M);
  unsigned char* c = rd(p2, &n); size_t fc = ComputeFooterOffset(1280 * 736 / 2, n, 2048);
  int got_raw = 0, got_plain = 0;
  for (size_t off = 0; off < 1280 * 736 / 2 && !(got_raw && got_plain); off += 128) { size_t l1, l2; ParseBlockMetadata(c + fc, off / 128, &l1, &l2);
    for (int s = 0; s < 2; s++) { size_t len = s ? l2 : l1; if (len == 64) continue; const unsigned char* src = c + off + (s ? l1 : 0);
      int k[2]; maxret(src, k, 1); int raw = k[0] == 7 || k[1] == 7;
      if ((raw && !got_raw) || (!raw && !got_plain && k[0] < 7 && k[1] < 7 && k[0] > 1 && k[1] > 1)) {
        unsigned char in[64] = {0}, out[64]; memcpy(in, src, len); MT21Subblock sb = {in, out, len}; DecompressSubblockHelperUV(sb, cache);
        printf("// vp8-720p-arf f096 chroma block %zu (tile %zu,%zu) subblock %d: k V=%d U=%d, len %zu\n", off / 128, (off / 256) % 80, (off / 256) / 80, s, k[0], k[1], len);
        if (raw) { arr("kRealRawUV", in, 64); arr("kRealRawUVExpected", out, 64); got_raw = 1; }
        else { arr("kRealPlainUV", in, 64); arr("kRealPlainUVExpected", out, 64); got_plain = 1; } } } }
  return 0; }
