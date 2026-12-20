// mt21c-tool: convert dumped MT21C frames and benchmark the converter.
//
//   mt21c-tool convert -s STRIDE -H CODED_H -w W -h H -y Y.bin -u UV.bin
//                      [-o out.nv12] [-i out.i420] [-t THREADS] [-S STRIP]
//                      [--y-len N] [--uv-len N] [--y-footer OFF] [--uv-footer OFF]
//   mt21c-tool bench   (same source options) [-n ITERS] [-t THREADS] [-S STRIP]
//                      [--scalar] [--src-nc] [--dst-nc] [--dri /dev/dri/cardN]
//   mt21c-tool synth   -w W -h H [-n ITERS] [-t THREADS] [-S STRIP] [--upstream]
//                      [--src-nc] [--dst-nc] [--dri /dev/dri/cardN] [--dump PFX]
//   mt21c-tool sustain (same source options) [--fps F] [--seconds S]
//                      [--report SEC] [-t THREADS] [-S STRIP] [--src-nc] [--dst-nc]
//
// sustain converts the frame F times per second (absolute deadlines, sleeping
// in between, like a player) for S seconds and prints, every --report
// seconds, the conversion time (mean/p50/p95/max), late frames (conversion
// finished after the frame's slot ended), the achieved rate, the cpufreq of
// cpu0 (A53) and cpu2 (A72) and the thermal zones. Pin it with taskset.
//
// synth --dump PFX also writes the frame in vdec-test's dump format
// (PFX-f000.{y,c}.mt21, PFX-f000.txt) plus the golden PFX-f000.ref.nv12.
//
// --src-nc / --dst-nc place the source / destination in DRM dumb buffers
// (default /dev/dri/card1 = mediatek-drm on cappu), whose CPU mapping is
// write-combined (Normal-NC). That is the memory type of gralloc buffers on
// this device, and also what a V4L2 MMAP buffer without
// V4L2_MEMORY_FLAG_NON_COHERENT gets (pgprot_dmacoherent == writecombine on
// arm64). Without them both sides are ordinary cached memory.
//
// Y.bin / UV.bin are the raw capture planes (the whole buffer, footer
// included). -y/-u accept "FILE@OFFSET" to read a plane from a frame file
// that holds both planes. The plane length defaults to the file size (or to
// the bytes after OFFSET up to --y-len/--uv-len).
//
// Copyright (C) 2026 The LineageOS Project
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file.

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <drm/drm.h>
#include <drm/drm_mode.h>

#include "mt21c.h"
#include "../test/mt21c_synth.h"

// Memory for sources and destinations: anonymous (cached) or DRM dumb (WC).
static const char* g_dri = "/dev/dri/card1";
static int g_dri_fd = -1;

struct mem {
  uint8_t* p;
  size_t len, map_len;
  uint32_t handle;  // dumb buffer handle, 0 for anonymous memory
};

static int mem_alloc(struct mem* m, size_t len, int nc) {
  memset(m, 0, sizeof(*m));
  m->len = len;
  m->map_len = (len + 4095) / 4096 * 4096;
  if (!nc) {
    void* p = mmap(NULL, m->map_len, PROT_READ | PROT_WRITE,
                   MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (p == MAP_FAILED)
      return -1;
    m->p = p;
    memset(m->p, 0, m->map_len);
    return 0;
  }
  if (g_dri_fd < 0) {
    g_dri_fd = open(g_dri, O_RDWR | O_CLOEXEC);
    if (g_dri_fd < 0) {
      perror(g_dri);
      return -1;
    }
  }
  struct drm_mode_create_dumb c = {0};
  c.width = 4096;
  c.height = (uint32_t)((m->map_len + 4095) / 4096);
  c.bpp = 8;
  if (ioctl(g_dri_fd, DRM_IOCTL_MODE_CREATE_DUMB, &c)) {
    perror("DRM_IOCTL_MODE_CREATE_DUMB");
    return -1;
  }
  struct drm_mode_map_dumb md = {0};
  md.handle = c.handle;
  if (ioctl(g_dri_fd, DRM_IOCTL_MODE_MAP_DUMB, &md)) {
    perror("DRM_IOCTL_MODE_MAP_DUMB");
    return -1;
  }
  void* p = mmap(NULL, m->map_len, PROT_READ | PROT_WRITE, MAP_SHARED,
                 g_dri_fd, (off_t)md.offset);
  if (p == MAP_FAILED) {
    perror("mmap dumb");
    return -1;
  }
  m->p = p;
  m->handle = c.handle;
  memset(m->p, 0, m->map_len);
  return 0;
}

static void mem_free(struct mem* m) {
  if (m->p)
    munmap(m->p, m->map_len);
  if (m->handle) {
    struct drm_mode_destroy_dumb d = {m->handle};
    ioctl(g_dri_fd, DRM_IOCTL_MODE_DESTROY_DUMB, &d);
  }
  memset(m, 0, sizeof(*m));
}

static double now_ms(void) {
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return ts.tv_sec * 1e3 + ts.tv_nsec / 1e6;
}

static uint8_t* load(const char* spec, size_t want_len, size_t* len_out) {
  char path[4096];
  size_t off = 0;
  const char* at = strrchr(spec, '@');
  if (at) {
    snprintf(path, sizeof(path), "%.*s", (int)(at - spec), spec);
    off = strtoull(at + 1, NULL, 0);
  } else {
    snprintf(path, sizeof(path), "%s", spec);
  }
  int fd = open(path, O_RDONLY);
  if (fd < 0) {
    perror(path);
    return NULL;
  }
  struct stat st;
  fstat(fd, &st);
  if ((size_t)st.st_size < off) {
    fprintf(stderr, "%s: offset past end\n", path);
    close(fd);
    return NULL;
  }
  size_t len = want_len ? want_len : (size_t)st.st_size - off;
  if (off + len > (size_t)st.st_size) {
    fprintf(stderr, "%s: %zu bytes at %zu past end (%lld)\n", path, len, off,
            (long long)st.st_size);
    close(fd);
    return NULL;
  }
  // Cache-line aligned, like a dma-buf mapping.
  uint8_t* buf = aligned_alloc(4096, (len + 4095) / 4096 * 4096);
  if (pread(fd, buf, len, (off_t)off) != (ssize_t)len) {
    perror("pread");
    close(fd);
    free(buf);
    return NULL;
  }
  close(fd);
  *len_out = len;
  return buf;
}

static int write_file(const char* path, const uint8_t* a, size_t na,
                      const uint8_t* b, size_t nb, const uint8_t* c,
                      size_t nc) {
  FILE* f = fopen(path, "wb");
  if (!f) {
    perror(path);
    return -1;
  }
  fwrite(a, 1, na, f);
  if (b)
    fwrite(b, 1, nb, f);
  if (c)
    fwrite(c, 1, nc, f);
  fclose(f);
  return 0;
}

struct opts {
  unsigned stride, coded_h, w, h, threads, strip, iters;
  const char *y, *uv, *out_nv12, *out_i420, *dump;
  size_t y_len, uv_len, y_footer, uv_footer;
  int scalar, upstream, src_nc, dst_nc;
  double fps, seconds, report;
};

static void usage(void) {
  fprintf(stderr,
          "usage: mt21c-tool convert|bench|synth [options], see the source\n");
  exit(2);
}

static void parse(int argc, char** argv, struct opts* o) {
  memset(o, 0, sizeof(*o));
  o->threads = 1;
  o->strip = 2;
  o->iters = 50;
  o->y_footer = o->uv_footer = MT21C_FOOTER_AUTO;
  o->fps = 30;
  o->seconds = 300;
  o->report = 10;
  for (int i = 2; i < argc; i++) {
    const char* a = argv[i];
#define NEXT() (i + 1 < argc ? argv[++i] : (usage(), ""))
    if (!strcmp(a, "-s")) o->stride = atoi(NEXT());
    else if (!strcmp(a, "-H")) o->coded_h = atoi(NEXT());
    else if (!strcmp(a, "-w")) o->w = atoi(NEXT());
    else if (!strcmp(a, "-h")) o->h = atoi(NEXT());
    else if (!strcmp(a, "-y")) o->y = NEXT();
    else if (!strcmp(a, "-u")) o->uv = NEXT();
    else if (!strcmp(a, "-o")) o->out_nv12 = NEXT();
    else if (!strcmp(a, "-i")) o->out_i420 = NEXT();
    else if (!strcmp(a, "-t")) o->threads = atoi(NEXT());
    else if (!strcmp(a, "-S")) o->strip = atoi(NEXT());
    else if (!strcmp(a, "-n")) o->iters = atoi(NEXT());
    else if (!strcmp(a, "--y-len")) o->y_len = strtoull(NEXT(), NULL, 0);
    else if (!strcmp(a, "--uv-len")) o->uv_len = strtoull(NEXT(), NULL, 0);
    else if (!strcmp(a, "--y-footer")) o->y_footer = strtoull(NEXT(), NULL, 0);
    else if (!strcmp(a, "--uv-footer")) o->uv_footer = strtoull(NEXT(), NULL, 0);
    else if (!strcmp(a, "--scalar")) o->scalar = 1;
    else if (!strcmp(a, "--upstream")) o->upstream = 1;
    else if (!strcmp(a, "--dump")) o->dump = NEXT();
    else if (!strcmp(a, "--src-nc")) o->src_nc = 1;
    else if (!strcmp(a, "--dst-nc")) o->dst_nc = 1;
    else if (!strcmp(a, "--dri")) g_dri = NEXT();
    else if (!strcmp(a, "--fps")) o->fps = atof(NEXT());
    else if (!strcmp(a, "--seconds")) o->seconds = atof(NEXT());
    else if (!strcmp(a, "--report")) o->report = atof(NEXT());
    else usage();
#undef NEXT
  }
}

static long read_long(const char* path) {
  FILE* f = fopen(path, "r");
  long v = -1;
  if (f) {
    if (fscanf(f, "%ld", &v) != 1)
      v = -1;
    fclose(f);
  }
  return v;
}

static void print_sys(void) {
  printf(" | MHz cpu0 %ld cpu2 %ld (max %ld) | temp",
         read_long("/sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq") / 1000,
         read_long("/sys/devices/system/cpu/cpu2/cpufreq/scaling_cur_freq") / 1000,
         read_long("/sys/devices/system/cpu/cpu2/cpufreq/scaling_max_freq") / 1000);
  for (int z = 0; z < 8; z++) {
    char p[96];
    snprintf(p, sizeof(p), "/sys/class/thermal/thermal_zone%d/temp", z);
    long t = read_long(p);
    if (t < 0)
      break;
    printf(" z%d=%.1f", z, t / 1000.0);
  }
}

static int cmp_double(const void* a, const void* b) {
  double x = *(const double*)a, y = *(const double*)b;
  return x < y ? -1 : x > y;
}

struct window {
  double* t;
  size_t n, cap, late;
};

static void window_add(struct window* w, double dt, int late) {
  if (w->n == w->cap) {
    w->cap = w->cap ? w->cap * 2 : 1024;
    w->t = realloc(w->t, w->cap * sizeof(double));
  }
  w->t[w->n++] = dt;
  w->late += late;
}

static void window_print(const char* tag, struct window* w, double span_s) {
  if (!w->n)
    return;
  double sum = 0;
  for (size_t i = 0; i < w->n; i++)
    sum += w->t[i];
  qsort(w->t, w->n, sizeof(double), cmp_double);
  printf("%s frames %zu fps %.1f ms mean %.2f p50 %.2f p95 %.2f max %.2f late %zu",
         tag, w->n, w->n / span_s, sum / w->n, w->t[w->n / 2],
         w->t[(size_t)(w->n * 0.95)], w->t[w->n - 1], w->late);
}

// Paced conversion: one frame every 1/fps s on absolute deadlines.
static void sustain(const struct opts* o, mt21c_converter* c,
                    const struct mt21c_src* src, const struct mt21c_dst* dst) {
  const double period = 1000.0 / o->fps;
  const double t_start = now_ms();
  double next = t_start, win_start = t_start;
  struct window win = {0}, all = {0};
  printf("sustain %ux%u threads=%u fps=%.1f seconds=%.0f src=%s dst=%s\n",
         o->w, o->h, o->threads, o->fps, o->seconds, o->src_nc ? "wc" : "cached",
         o->dst_nc ? "wc" : "cached");
  printf("t=0");
  print_sys();
  printf("\n");
  fflush(stdout);
  for (;;) {
    const double t0 = now_ms();
    if (t0 - t_start >= o->seconds * 1000)
      break;
    mt21c_convert(c, src, dst, o->w, o->h);
    const double t1 = now_ms();
    next += period;
    const int late = t1 > next;
    window_add(&win, t1 - t0, late);
    window_add(&all, t1 - t0, late);
    if (late) {
      // Behind schedule: start the next frame now (a player would drop or
      // delay; either way the slot is lost). Do not try to catch up.
      next = t1;
    } else {
      const long long rem_ns = (long long)((next - t1) * 1e6);
      struct timespec ts = {(time_t)(rem_ns / 1000000000LL),
                            (long)(rem_ns % 1000000000LL)};
      nanosleep(&ts, NULL);
    }
    if (t1 - win_start >= o->report * 1000) {
      printf("t=%.0f", (t1 - t_start) / 1000);
      window_print("", &win, (t1 - win_start) / 1000);
      print_sys();
      printf("\n");
      fflush(stdout);
      win.n = win.late = 0;
      win_start = t1;
    }
  }
  const double span = (now_ms() - t_start) / 1000;
  double busy = 0;
  for (size_t i = 0; i < all.n; i++)
    busy += all.t[i];
  window_print("TOTAL", &all, span);
  // Wall-clock share of the run spent converting (with N threads, up to N
  // cores are busy during that share).
  printf(" duty %.0f%%", busy / (span * 10));
  print_sys();
  printf("\n");
  free(win.t);
  free(all.t);
}

static int run(const struct opts* o, const struct mt21c_src* src_in, int bench) {
  const unsigned w = o->w, h = o->h, uvw = (w + 1) & ~1u, uvh = (h + 1) / 2;
  // Source: copy into the requested memory type.
  struct mem sy, suv, dy, duv;
  if (mem_alloc(&sy, src_in->y_len, o->src_nc) ||
      mem_alloc(&suv, src_in->uv_len, o->src_nc) ||
      mem_alloc(&dy, (size_t)w * h, o->dst_nc) ||
      mem_alloc(&duv, (size_t)uvw * uvh, o->dst_nc))
    return 1;
  memcpy(sy.p, src_in->y, src_in->y_len);
  memcpy(suv.p, src_in->uv, src_in->uv_len);
  struct mt21c_src src = *src_in;
  src.y = sy.p;
  src.uv = suv.p;
  struct mt21c_dst dst = {dy.p, w, duv.p, uvw, NULL, 0, NULL, 0};
  mt21c_converter* c = mt21c_create(o->threads);
  mt21c_set_strip_rows(c, o->strip);
  mt21c_set_flags(c, o->scalar ? MT21C_FLAG_SCALAR_ONLY : 0);
  int ret = mt21c_convert(c, &src, &dst, w, h);
  if (ret) {
    fprintf(stderr, "mt21c_convert: %s\n", strerror(-ret));
    return 1;
  }
  if (bench == 2) {
    sustain(o, c, &src, &dst);
  } else if (bench) {
    // Warm-up done above; time |iters| frames, report mean and best.
    double best = 1e9, total = 0;
    for (unsigned i = 0; i < o->iters; i++) {
      double t0 = now_ms();
      mt21c_convert(c, &src, &dst, w, h);
      double dt = now_ms() - t0;
      total += dt;
      if (dt < best)
        best = dt;
    }
    double mean = total / o->iters;
    printf("%ux%u threads=%u strip=%u %s src=%s dst=%s: mean %.3f ms, best %.3f "
           "ms, %.1f Mpx/s; 30 fps = %.0f%%, 60 fps = %.0f%% of one core\n",
           w, h, o->threads, o->strip,
           o->scalar || !mt21c_have_neon() ? "scalar" : "neon",
           o->src_nc ? "wc" : "cached", o->dst_nc ? "wc" : "cached", mean, best,
           (double)w * h / mean / 1e3, mean * 30 / 10, mean * 60 / 10);
  }
  if (o->out_nv12)
    write_file(o->out_nv12, dy.p, (size_t)w * h, duv.p, (size_t)uvw * uvh,
               NULL, 0);
  if (o->out_i420) {
    // NV12 -> I420 (exact repack, for comparison with ffmpeg yuv420p).
    const unsigned cw = (w + 1) / 2;
    uint8_t* u = malloc((size_t)cw * uvh);
    uint8_t* v = malloc((size_t)cw * uvh);
    for (unsigned y = 0; y < uvh; y++)
      for (unsigned x = 0; x < cw; x++) {
        u[y * cw + x] = duv.p[(size_t)y * uvw + 2 * x];
        v[y * cw + x] = duv.p[(size_t)y * uvw + 2 * x + 1];
      }
    write_file(o->out_i420, dy.p, (size_t)w * h, u, (size_t)cw * uvh, v,
               (size_t)cw * uvh);
    free(u);
    free(v);
  }
  mt21c_destroy(c);
  mem_free(&sy);
  mem_free(&suv);
  mem_free(&dy);
  mem_free(&duv);
  return 0;
}

int main(int argc, char** argv) {
  if (argc < 2)
    usage();
  struct opts o;
  parse(argc, argv, &o);
  if (!strcmp(argv[1], "synth")) {
    if (!o.w || !o.h)
      usage();
    struct synth_frame f;
    struct synth_stats st;
    unsigned stride = (o.w + 15) / 16 * 16, ch = (o.h + 31) / 32 * 32;
    synth_seed(1);
    if (synth_make(&f, stride, ch, o.upstream ? SYNTH_UPSTREAM : SYNTH_MIXED,
                   &st))
      return 1;
    printf("synthetic %ux%u (%s): %zu compressed, %zu passthrough, %zu solid\n",
           stride, ch, o.upstream ? "upstream k=1" : "mixed", st.compressed,
           st.passthrough, st.solid);
    struct mt21c_src src = {.y = f.y, .y_len = f.y_len, .uv = f.uv,
                            .uv_len = f.uv_len, .stride = stride,
                            .coded_height = ch,
                            .y_footer = MT21C_FOOTER_AUTO,
                            .uv_footer = MT21C_FOOTER_AUTO};
    if (o.dump) {
      char path[4096];
      snprintf(path, sizeof(path), "%s-f000.y.mt21", o.dump);
      write_file(path, f.y, f.y_len, NULL, 0, NULL, 0);
      snprintf(path, sizeof(path), "%s-f000.c.mt21", o.dump);
      write_file(path, f.uv, f.uv_len, NULL, 0, NULL, 0);
      // Golden NV12 at the visible size.
      const unsigned uvw = (o.w + 1) & ~1u, uvh = (o.h + 1) / 2;
      uint8_t* g = malloc((size_t)o.w * o.h + (size_t)uvw * uvh);
      for (unsigned r = 0; r < o.h; r++)
        memcpy(g + (size_t)r * o.w, f.gold_y + (size_t)r * stride, o.w);
      for (unsigned r = 0; r < uvh; r++)
        memcpy(g + (size_t)o.w * o.h + (size_t)r * uvw,
               f.gold_uv + (size_t)r * stride, uvw);
      snprintf(path, sizeof(path), "%s-f000.ref.nv12", o.dump);
      write_file(path, g, (size_t)o.w * o.h + (size_t)uvw * uvh, NULL, 0, NULL, 0);
      free(g);
      snprintf(path, sizeof(path), "%s-f000.txt", o.dump);
      FILE* t = fopen(path, "w");
      fprintf(t, "frame 0 (synthetic)\ncoded %ux%u (G_FMT width/height) visible "
              "%ux%u@0,0 (G_SELECTION COMPOSE)\n", stride, ch, o.w, o.h);
      fprintf(t, "plane 0 (luma): bytesperline %u sizeimage %zu bytesused %zu "
              "buffer_length %zu data_offset 0\n", stride, f.y_len, f.y_len, f.y_len);
      fprintf(t, "plane 1 (chroma): bytesperline %u sizeimage %zu bytesused %zu "
              "buffer_length %zu data_offset 0\n", stride, f.uv_len, f.uv_len, f.uv_len);
      fclose(t);
    }
    int r = run(&o, &src, 1);
    synth_free(&f);
    return r;
  }
  int bench = !strcmp(argv[1], "bench") ? 1 : !strcmp(argv[1], "sustain") ? 2 : 0;
  if (!bench && strcmp(argv[1], "convert"))
    usage();
  if (!o.stride || !o.coded_h || !o.y || !o.uv)
    usage();
  if (!o.w)
    o.w = o.stride;
  if (!o.h)
    o.h = o.coded_h;
  size_t yl = 0, uvl = 0;
  uint8_t* y = load(o.y, o.y_len, &yl);
  uint8_t* uv = load(o.uv, o.uv_len, &uvl);
  if (!y || !uv)
    return 1;
  // The dump files hold whole MMAP buffers, whose length is the format's
  // sizeimage (the footer basis); --y-len/--uv-len override it.
  struct mt21c_src src = {.y = y, .y_len = yl, .uv = uv, .uv_len = uvl,
                          .stride = o.stride, .coded_height = o.coded_h,
                          .y_footer = o.y_footer, .uv_footer = o.uv_footer};
  if (!bench)
    fprintf(stderr, "Y len %zu footer@%zu, UV len %zu footer@%zu\n", yl,
            o.y_footer == MT21C_FOOTER_AUTO
                ? mt21c_footer_offset(o.stride, o.coded_h, yl, 0)
                : o.y_footer,
            uvl,
            o.uv_footer == MT21C_FOOTER_AUTO
                ? mt21c_footer_offset(o.stride, o.coded_h, uvl, 1)
                : o.uv_footer);
  return run(&o, &src, bench);
}
