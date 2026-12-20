/*
 * vdec-test: MT8173 stateful decoder (mtk-vcodec-dec) + MDP (mtk-mdp) test for cappu.
 *
 * Feeds an H.264 Annex-B or IVF (VP8/VP9) clip to the decoder (MMAP OUTPUT and CAPTURE,
 * MT21C capture), converts every displayed frame to I420 on the MDP (decoder buffers
 * exported with EXPBUF, imported by the MDP as DMABUF) and/or on the CPU (ChromiumOS
 * drm-tests MT21 converter), and prints the MD5 of each visible I420 frame (the same
 * hash as 'ffmpeg -f framemd5 -pix_fmt yuv420p'), timing and CPU use.
 *
 * usage: vdec-test [options] clip.{h264,264,ivf}
 *   -d DEV   decoder node            (default /dev/video5)
 *   -p DEV   MDP node                (default /dev/video2)
 *   -c MODE  conversion: cpu | mdp | both | none   (default cpu; none = pure decode speed)
 *            lib | libcpu (only in a build with -DWITH_LIBMT21C, see ../README.md): libmt21c
 *            (the Neon converter v4l2_codec2 uses) into a minigbm-shaped NV12 buffer
 *            (stride ALIGN(w, 64), CbCr at stride * h), footer basis = G_FMT sizeimage;
 *            libcpu also runs the drm-tests converter and compares the two
 *            MDP WARNING (kernel #107, ee58a1b573a9, before the mtk-mdp and mtk-vpu fixes
 *            that follow it in cappu-mainline): the MDP writes nothing and each job takes
 *            ~1.3 s; a job over the 2 s VPU IPI timeout makes the next MDP use panic the
 *            kernel. mdp/both are refused above 1280x736 coded unless -M is given.
 *   -M       allow MDP conversion above 1280x736 (dangerous on #107)
 *   -f FMT   MDP CAPTURE format: YM12 (YUV420M) | NM12 (NV12M) | YV12 (single plane)
 *   -r FILE  reference MD5 list (one per line, display order); prints match counts
 *   -o FILE  write the MD5 list (first conversion: MDP if used, else CPU)
 *   -D PFX   dump raw MT21C planes (+ MDP/CPU I420) of the frames given by -F to PFX-fNNN.*
 *   -F LIST  frames to dump, e.g. 0,1,59 (default 0,1)
 *   -n N     stop after N displayed frames
 *   -s nal|au  H.264 feeding: one NAL per buffer (default) or one access unit per buffer
 *   -k       nal mode: keep SEI/AUD/filler NALs (default: drop them)
 *   -x N     CAPTURE buffers beyond MIN_BUFFERS_FOR_CAPTURE (default 3)
 *   -C       cached (V4L2_MEMORY_FLAG_NON_COHERENT) MMAP CAPTURE buffers on the decoder
 *   -L N     decode the clip N times back to back (speed runs; MD5 check only for N=1)
 *   -T N     libmt21c threads (default 1)
 *   -q       no per-frame lines
 *   -u       only parse the clip and list the bitstream units (host-testable)
 *
 * Tests for the decoder driver fixes:
 *   -Z N     au mode: put 0..N (pseudo-random, fixed seed) zero bytes in front of every NAL
 *            unit of an access unit, so that NAL units start at varying offsets
 *   -Y A     au mode: put zero bytes in front of every NAL unit so that each start code
 *            begins at a multiple of A bytes into the buffer
 *   -S K     drain test: DECODER_CMD STOP right after queuing unit K (K=g: just before the
 *            second keyframe), and keep queuing; counts frames of units queued after STOP
 *            that come before the LAST buffer, then waits 0.5 s and counts OUTPUT buffers
 *            queued after STOP that are returned while stopped (both must be 0)
 *   -A       with -S: DECODER_CMD START after that and decode the rest (MD5 checked);
 *            without -A the tool tears down with the post-STOP buffers still queued
 *   Mid-stream resolution changes are handled (CAPTURE re-allocated). Buffer sequence
 *   numbers are checked on both queues (seq_err_cap/out).
 *
 * More feeding, seek and drain tests:
 *   -z N     au mode: exactly N zero bytes in front of every start code (-z 1: four byte
 *            start codes everywhere, the first one at offset 0, as Android feeds them)
 *   -I       MD5 check in order with gaps: every frame must match a reference frame later
 *            than the previous match (frames skipped after a flush are allowed)
 *   -P N     OUTPUT data at byte N of the buffer (data_offset N, 0xa5 in front of it)
 *   -O heap  DMABUF OUTPUT buffers from /dev/dma_heap/system (cached), written through mmap
 *            between DMA_BUF_IOCTL_SYNC START and END, as v4l2_codec2's input buffers
 *   -A s     with -S: restart by STREAMOFF/STREAMON of OUTPUT (a seek) instead of START,
 *            then queue again from the unit after the STOP
 *   -Q       queue the first OUTPUT buffers before STREAMON of OUTPUT
 *   -e       drain before the stream header: CAPTURE set up with the default format and
 *            streaming, STOP, wait for the LAST buffer, queue OUTPUT, check that nothing is
 *            parsed or returned while stopped, then START and decode
 *   -2 K     put units K and K+1 into one OUTPUT buffer (two access units in a buffer)
 *
 * Format guard:
 *   -X WxH   refuse a CAPTURE format larger than WxH: exit before allocating it (a VP8
 *            stream started mid-GOP on kernels without the key frame skip: 7168x7840)
 */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <linux/dma-buf.h>
#include <linux/dma-heap.h>
#include <linux/videodev2.h>

#include "md5.h"
#include "pixel_formats/mt21_converter.h"
#ifdef WITH_LIBMT21C
#include "mt21c.h"
#endif

#define MAXB 32
#define ALIGN(x, a) (((x) + (a) - 1) & ~((size_t)(a) - 1))

static const char *dec_dev = "/dev/video5", *mdp_dev = "/dev/video2";
static const char *ref_path, *md5_out_path, *dump_pfx, *dump_list = "0,1";
static int zpad, zalign, drain_restart, drain_phase; /* 1 STOP sent, 2 stopped, 3 restarted */
static int zfixed = -1, subseq, data_off, heap_out, seek_restart, prequeue, early_stop;
static long merge_at = -1;
static unsigned ref_pos, refs_skipped, early_last, early_parsed, early_returned;
static int heap_fd = -1, ofd[32];
static long drain_at = -1;
static unsigned post_stop_frames, out_while_stopped, seq_err_cap, seq_err_out, drc_count;
static unsigned cap_seq_next, out_seq_next;
static double t_stopped, teardown_ms;
static unsigned max_cw, max_ch; /* -X: refuse larger CAPTURE formats */
static int conv_mdp, conv_cpu = 1, conv_lib, lib_threads = 1, mdp_force, quiet, list_units, keep_sei, h264_au, extra_bufs = 3, cached, loops = 1;
static unsigned max_frames = ~0u;
static uint32_t mdp_fmt = V4L2_PIX_FMT_YUV420M;

static double now(void)
{
	struct timespec t;

	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec / 1e9;
}

static void die(const char *fmt, ...)
{
	va_list ap;

	va_start(ap, fmt);
	fprintf(stdout, "FATAL: ");
	vfprintf(stdout, fmt, ap);
	fprintf(stdout, "\n");
	va_end(ap);
	fflush(stdout);
	exit(2);
}

static const char *fcc(uint32_t f)
{
	static char b[4][5];
	static int i;
	char *p = b[i++ & 3];

	snprintf(p, 5, "%c%c%c%c", f & 0xff, (f >> 8) & 0xff, (f >> 16) & 0xff, f >> 24);
	return p;
}

static int xioctl(int fd, unsigned long req, void *arg)
{
	int r;

	do
		r = ioctl(fd, req, arg);
	while (r < 0 && errno == EINTR);
	return r;
}

/* ---------------- bitstream ---------------- */

struct unit {
	const uint8_t *p;
	size_t n;
	int type; /* first NAL type (H.264) or IVF frame number */
};

static uint8_t *file_buf;
static size_t file_len;
static struct unit *units;
static size_t nunits, max_unit;
static uint32_t codec;
static unsigned ivf_w, ivf_h;

static void add_unit(const uint8_t *p, size_t n, int type)
{
	static size_t cap;

	if (nunits == cap) {
		cap = cap ? cap * 2 : 1024;
		units = realloc(units, cap * sizeof(*units));
	}
	units[nunits++] = (struct unit){ p, n, type };
	if (n > max_unit)
		max_unit = n;
}

static void load(const char *path)
{
	FILE *f = fopen(path, "rb");
	struct stat st;

	if (!f || fstat(fileno(f), &st))
		die("open %s: %s", path, strerror(errno));
	file_len = st.st_size;
	file_buf = malloc(file_len + 16);
	if (fread(file_buf, 1, file_len, f) != file_len)
		die("read %s", path);
	fclose(f);
}

static void parse_ivf(void)
{
	size_t off = file_buf[6] | file_buf[7] << 8;
	int i = 0;

	codec = file_buf[8] | file_buf[9] << 8 | file_buf[10] << 16 | (uint32_t)file_buf[11] << 24;
	if (codec == v4l2_fourcc('V', 'P', '8', '0'))
		codec = V4L2_PIX_FMT_VP8;
	else if (codec == v4l2_fourcc('V', 'P', '9', '0'))
		codec = V4L2_PIX_FMT_VP9;
	else
		die("IVF fourcc %s unsupported", fcc(codec));
	ivf_w = file_buf[12] | file_buf[13] << 8;
	ivf_h = file_buf[14] | file_buf[15] << 8;
	while (off + 12 <= file_len) {
		uint32_t sz = file_buf[off] | file_buf[off + 1] << 8 | file_buf[off + 2] << 16 |
			      (uint32_t)file_buf[off + 3] << 24;

		if (off + 12 + sz > file_len)
			break;
		add_unit(file_buf + off + 12, sz, i++);
		off += 12 + sz;
	}
}

/* next 00 00 01 at or after 'from' */
static size_t next_sc(size_t from)
{
	size_t i;

	for (i = from; i + 3 <= file_len; i++)
		if (!file_buf[i] && !file_buf[i + 1] && file_buf[i + 2] == 1)
			return i;
	return file_len;
}

static void parse_h264(void)
{
	size_t sc = next_sc(0), au_start = 0, au_end = 0;
	int au_type = -1;
	bool au_vcl = false;

	codec = V4L2_PIX_FMT_H264;
	while (sc < file_len) {
		size_t nxt = next_sc(sc + 3), end = nxt;
		int t = file_buf[sc + 3] & 0x1f;
		bool vcl = t >= 1 && t <= 5;
		bool first_mb0 = vcl && (file_buf[sc + 4] & 0x80);

		while (end > sc + 3 && !file_buf[end - 1])
			end--;
		if (!h264_au) {
			/* one NAL (with its 3-byte start code) per buffer */
			if (keep_sei || !(t == 6 || t == 9 || t == 10 || t == 11 || t == 12))
				add_unit(file_buf + sc, end - sc, t);
		} else {
			bool new_au = au_vcl && (t == 6 || t == 7 || t == 8 || t == 9 ||
						 (t >= 15 && t <= 18) || first_mb0);

			if (new_au) {
				add_unit(file_buf + au_start, au_end - au_start, au_type);
				au_type = -1;
				au_vcl = false;
			}
			if (au_type < 0) {
				au_start = sc;
				au_type = t;
			}
			au_end = end;
			au_vcl |= vcl;
		}
		sc = nxt;
	}
	if (h264_au && au_type >= 0)
		add_unit(file_buf + au_start, au_end - au_start, au_type);
}

/* is unit u a keyframe / IDR access unit? */
static bool unit_is_key(const struct unit *u)
{
	size_t i;

	if (codec == V4L2_PIX_FMT_H264) {
		for (i = 0; i + 3 < u->n; i++)
			if (!u->p[i] && !u->p[i + 1] && u->p[i + 2] == 1 && (u->p[i + 3] & 0x1f) == 5)
				return true;
		return false;
	}
	if (codec == V4L2_PIX_FMT_VP8)
		return u->n && !(u->p[0] & 1);
	/* VP9: frame_marker(2) profile_low profile_high [reserved_zero] show_existing frame_type */
	if (u->n) {
		unsigned b = u->p[0], prof = ((b >> 5) & 1) | (((b >> 4) & 1) << 1), bit = prof == 3 ? 2 : 3;

		if ((b >> bit) & 1)
			return false;
		return !((b >> (bit - 1)) & 1);
	}
	return false;
}

/* -S g: the unit to stop after, the last one before the second keyframe (and its headers) */
static long second_key_boundary(void)
{
	size_t k, keys = 0;

	for (k = 0; k < nunits; k++) {
		if (!unit_is_key(&units[k]))
			continue;
		if (++keys == 2) {
			/* nal mode: back over the SPS/PPS/SEI/AUD units of this IDR */
			while (k > 0 && codec == V4L2_PIX_FMT_H264 && !h264_au &&
			       (units[k - 1].type == 7 || units[k - 1].type == 8 || units[k - 1].type == 6 ||
				units[k - 1].type == 9))
				k--;
			return (long)k - 1;
		}
	}
	die("-S g: no second keyframe");
	return -1;
}

/* -Z: rebuild every H.264 access unit with 0..zpad zero bytes in front of each NAL unit */
static void pad_units(void)
{
	uint32_t seed = 12345;
	size_t k;

	for (k = 0; k < nunits; k++) {
		const uint8_t *p = units[k].p;
		size_t n = units[k].n, i = 0, o = 0;
		uint8_t *q = malloc(n + (size_t)(zpad + zalign + (zfixed > 0 ? zfixed : 0) + 3) * (n / 3 + 2));

		while (i < n) {
			if (i + 3 <= n && !p[i] && !p[i + 1] && p[i + 2] == 1) {
				unsigned z;

				seed = seed * 1103515245 + 12345;
				z = zfixed >= 0 ? (unsigned)zfixed :
				    zalign ? (zalign - o % zalign) % zalign : (seed >> 16) % (zpad + 1);
				for (; z; z--)
					q[o++] = 0;
				q[o++] = 0;
				q[o++] = 0;
				q[o++] = 1;
				i += 3;
				continue;
			}
			q[o++] = p[i++];
		}
		units[k].p = q;
		units[k].n = o;
		if (o > max_unit)
			max_unit = o;
	}
}

/* -2: units K and K+1 in one buffer */
static void merge_units(void)
{
	size_t k = merge_at;
	uint8_t *q;

	if (merge_at < 0 || k + 1 >= nunits)
		die("-2 %ld: only %zu units", merge_at, nunits);
	q = malloc(units[k].n + units[k + 1].n);
	memcpy(q, units[k].p, units[k].n);
	memcpy(q + units[k].n, units[k + 1].p, units[k + 1].n);
	units[k].p = q;
	units[k].n += units[k + 1].n;
	if (units[k].n > max_unit)
		max_unit = units[k].n;
	memmove(&units[k + 1], &units[k + 2], (nunits - k - 2) * sizeof(*units));
	nunits--;
}

/* ---------------- V4L2 helpers ---------------- */

struct buf {
	void *p[3];
	size_t len[3];
	int fd[3]; /* EXPBUF fds (decoder CAPTURE only) */
};

static void reqbufs(int fd, uint32_t type, uint32_t mem, unsigned *count, uint32_t flags,
		    uint32_t *caps)
{
	struct v4l2_requestbuffers rb = { .count = *count, .type = type, .memory = mem,
					  .flags = flags };

	if (xioctl(fd, VIDIOC_REQBUFS, &rb))
		die("REQBUFS type %u mem %u count %u: %s", type, mem, *count, strerror(errno));
	*count = rb.count;
	if (caps)
		*caps = rb.capabilities;
}

static void map_bufs(int fd, uint32_t type, struct buf *b, unsigned n, unsigned planes, int prot,
		     bool expbuf)
{
	unsigned i, j;

	for (i = 0; i < n; i++) {
		struct v4l2_plane pl[VIDEO_MAX_PLANES] = { 0 };
		struct v4l2_buffer vb = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i,
					  .length = planes, .m.planes = pl };

		if (xioctl(fd, VIDIOC_QUERYBUF, &vb))
			die("QUERYBUF %u: %s", i, strerror(errno));
		for (j = 0; j < planes; j++) {
			b[i].len[j] = pl[j].length;
			b[i].p[j] = mmap(NULL, pl[j].length, prot, MAP_SHARED, fd, pl[j].m.mem_offset);
			if (b[i].p[j] == MAP_FAILED)
				die("mmap buf %u plane %u len %u: %s", i, j, pl[j].length, strerror(errno));
			b[i].fd[j] = -1;
			if (expbuf) {
				struct v4l2_exportbuffer e = { .type = type, .index = i, .plane = j,
							       .flags = O_RDWR | O_CLOEXEC };

				if (xioctl(fd, VIDIOC_EXPBUF, &e))
					die("EXPBUF %u/%u: %s", i, j, strerror(errno));
				b[i].fd[j] = e.fd;
			}
		}
	}
}

static void streamon(int fd, uint32_t type)
{
	if (xioctl(fd, VIDIOC_STREAMON, &type))
		die("STREAMON type %u: %s", type, strerror(errno));
}

static void streamoff(int fd, uint32_t type)
{
	if (xioctl(fd, VIDIOC_STREAMOFF, &type))
		printf("STREAMOFF type %u: %s\n", type, strerror(errno));
}

/* ---------------- state ---------------- */

static int dec = -1, mdp = -1;
static struct buf obuf[MAXB], cbuf[MAXB], mbuf[4];
static unsigned on = 8, cn, mn = 2, cplanes = 2, mplanes;
static bool obusy[MAXB];
static size_t osize;
static unsigned coded_w, coded_h, cbpl[2], csize[2], mbpl[3], msize[3];
static struct v4l2_rect vis;
static size_t next_unit;
static int loop_no;
static bool cap_on, stop_sent, got_last;
static unsigned frames, cap_errors, out_errors, empty_bufs, src_changes, dpb;
static double t_start, t_first, t_last, mdp_sum, mdp_max, cpu_sum, cpu_max;
static char **refs;
static unsigned nrefs, ok_mdp, bad_mdp, ok_cpu, bad_cpu, ok_mdpcpu, bad_mdpcpu;
static unsigned ok_lib, bad_lib, ok_libcpu, bad_libcpu, lib_errors;
static double lib_sum, lib_max;
static FILE *md5_out;
static int dump_frames[64], ndump;
static uint8_t *i420, *nv12tmp;
static size_t i420_size;

static void queue_output(unsigned idx)
{
	struct v4l2_plane pl = { 0 };
	struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_MMAP,
				  .index = idx, .length = 1, .m.planes = &pl };
	struct unit *u;

	if (next_unit >= nunits) {
		if (++loop_no >= loops)
			return;
		next_unit = 0;
	}
	u = &units[next_unit];
	if (heap_out) {
		struct dma_buf_sync sy = { .flags = DMA_BUF_SYNC_START | DMA_BUF_SYNC_WRITE };

		if (xioctl(ofd[idx], DMA_BUF_IOCTL_SYNC, &sy))
			die("DMA_BUF_IOCTL_SYNC START: %s", strerror(errno));
	}
	memset(obuf[idx].p[0], 0xa5, data_off);
	memcpy((uint8_t *)obuf[idx].p[0] + data_off, u->p, u->n);
	if (heap_out) {
		struct dma_buf_sync sy = { .flags = DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE };

		if (xioctl(ofd[idx], DMA_BUF_IOCTL_SYNC, &sy))
			die("DMA_BUF_IOCTL_SYNC END: %s", strerror(errno));
		vb.memory = V4L2_MEMORY_DMABUF;
		pl.m.fd = ofd[idx];
		pl.length = osize;
	}
	pl.data_offset = data_off;
	pl.bytesused = data_off + u->n;
	vb.timestamp.tv_sec = loop_no;
	vb.timestamp.tv_usec = next_unit;
	if (xioctl(dec, VIDIOC_QBUF, &vb))
		die("OUTPUT QBUF unit %zu (%zu bytes): %s", next_unit, u->n, strerror(errno));
	obusy[idx] = true;
	next_unit++;
	if (!t_start)
		t_start = now();
	if (drain_at >= 0 && !drain_phase && loop_no == 0 && (long)next_unit == drain_at + 1) {
		struct v4l2_decoder_cmd c = { .cmd = V4L2_DEC_CMD_STOP };

		if (xioctl(dec, VIDIOC_DECODER_CMD, &c))
			die("DECODER_CMD STOP (drain test): %s", strerror(errno));
		drain_phase = 1;
		printf("DRAIN: STOP after unit %ld, queuing on\n", drain_at);
	}
}

static bool all_units_queued(void)
{
	return loop_no >= loops || (loop_no == loops - 1 && next_unit >= nunits);
}

static void send_stop(void)
{
	struct v4l2_decoder_cmd c = { .cmd = V4L2_DEC_CMD_STOP };

	if (xioctl(dec, VIDIOC_DECODER_CMD, &c))
		die("DECODER_CMD STOP: %s", strerror(errno));
	stop_sent = true;
}

static void dequeue_outputs(void)
{
	for (;;) {
		struct v4l2_plane pl = { 0 };
		struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
					  .memory = heap_out ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP,
					  .length = 1, .m.planes = &pl };

		if (xioctl(dec, VIDIOC_DQBUF, &vb)) {
			if (errno != EAGAIN && errno != EPIPE)
				die("OUTPUT DQBUF: %s", strerror(errno));
			return;
		}
		obusy[vb.index] = false;
		if (early_stop == 1)
			early_returned++;
		if (vb.sequence != out_seq_next)
			seq_err_out++;
		out_seq_next = vb.sequence + 1;
		if (drain_phase == 2 && vb.timestamp.tv_sec == 0 && vb.timestamp.tv_usec > drain_at) {
			out_while_stopped++;
			printf("DRAIN: OUTPUT buffer of unit %ld returned while stopped\n",
			       (long)vb.timestamp.tv_usec);
		}
		if (vb.flags & V4L2_BUF_FLAG_ERROR) {
			out_errors++;
			printf("OUTPUT error: buf %u unit %ld.%ld\n", vb.index, (long)vb.timestamp.tv_sec,
			       (long)vb.timestamp.tv_usec);
		}
		/* nothing new after DEC_CMD_STOP: it would only run after a START */
		if (!all_units_queued() && !stop_sent)
			queue_output(vb.index);
	}
}

static void queue_capture(unsigned idx)
{
	struct v4l2_plane pl[2] = { 0 };
	struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_MMAP,
				  .index = idx, .length = cplanes, .m.planes = pl };

	if (cached)
		vb.flags = V4L2_BUF_FLAG_NO_CACHE_CLEAN;
	if (xioctl(dec, VIDIOC_QBUF, &vb))
		die("CAPTURE QBUF %u: %s", idx, strerror(errno));
}

static void setup_mdp(void)
{
	struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };
	struct v4l2_selection s = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT, .target = V4L2_SEL_TGT_CROP };
	unsigned i;

	mdp = open(mdp_dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (mdp < 0)
		die("open %s: %s", mdp_dev, strerror(errno));
	f.fmt.pix_mp.width = coded_w;
	f.fmt.pix_mp.height = coded_h;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_MT21C;
	f.fmt.pix_mp.num_planes = 2;
	for (i = 0; i < 2; i++) {
		f.fmt.pix_mp.plane_fmt[i].bytesperline = cbpl[i];
		f.fmt.pix_mp.plane_fmt[i].sizeimage = csize[i];
	}
	if (xioctl(mdp, VIDIOC_S_FMT, &f))
		die("MDP S_FMT OUTPUT MT21C %ux%u: %s", coded_w, coded_h, strerror(errno));
	printf("MDP OUTPUT  %s %ux%u planes %u bpl %u/%u size %u/%u\n", fcc(f.fmt.pix_mp.pixelformat),
	       f.fmt.pix_mp.width, f.fmt.pix_mp.height, f.fmt.pix_mp.num_planes,
	       f.fmt.pix_mp.plane_fmt[0].bytesperline, f.fmt.pix_mp.plane_fmt[1].bytesperline,
	       f.fmt.pix_mp.plane_fmt[0].sizeimage, f.fmt.pix_mp.plane_fmt[1].sizeimage);

	memset(&f, 0, sizeof(f));
	f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	f.fmt.pix_mp.width = vis.width;
	f.fmt.pix_mp.height = vis.height;
	f.fmt.pix_mp.pixelformat = mdp_fmt;
	if (xioctl(mdp, VIDIOC_S_FMT, &f))
		die("MDP S_FMT CAPTURE %s: %s", fcc(mdp_fmt), strerror(errno));
	if (f.fmt.pix_mp.pixelformat != mdp_fmt)
		die("MDP CAPTURE format %s not taken (got %s)", fcc(mdp_fmt), fcc(f.fmt.pix_mp.pixelformat));
	mplanes = f.fmt.pix_mp.num_planes;
	for (i = 0; i < mplanes; i++) {
		mbpl[i] = f.fmt.pix_mp.plane_fmt[i].bytesperline;
		msize[i] = f.fmt.pix_mp.plane_fmt[i].sizeimage;
	}
	printf("MDP CAPTURE %s %ux%u planes %u bpl %u/%u/%u size %u/%u/%u\n", fcc(mdp_fmt),
	       f.fmt.pix_mp.width, f.fmt.pix_mp.height, mplanes, mbpl[0], mbpl[1], mbpl[2], msize[0],
	       msize[1], msize[2]);

	s.r = vis;
	if (xioctl(mdp, VIDIOC_S_SELECTION, &s))
		die("MDP S_SELECTION OUTPUT CROP: %s", strerror(errno));
	printf("MDP crop %ux%u@%d,%d\n", s.r.width, s.r.height, s.r.left, s.r.top);

	i = cn;
	reqbufs(mdp, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, V4L2_MEMORY_DMABUF, &i, 0, NULL);
	reqbufs(mdp, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, V4L2_MEMORY_MMAP, &mn, 0, NULL);
	map_bufs(mdp, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, mbuf, mn, mplanes, PROT_READ, false);
	streamon(mdp, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
	streamon(mdp, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
}

static void setup_capture(void)
{
	struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
	struct v4l2_selection s = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE, .target = V4L2_SEL_TGT_COMPOSE };
	struct v4l2_control c = { .id = V4L2_CID_MIN_BUFFERS_FOR_CAPTURE };
	uint32_t caps = 0;
	unsigned i;

	if (xioctl(dec, VIDIOC_G_FMT, &f))
		die("CAPTURE G_FMT: %s", strerror(errno));
	coded_w = f.fmt.pix_mp.width;
	coded_h = f.fmt.pix_mp.height;
	cplanes = f.fmt.pix_mp.num_planes;
	for (i = 0; i < cplanes && i < 2; i++) {
		cbpl[i] = f.fmt.pix_mp.plane_fmt[i].bytesperline;
		csize[i] = f.fmt.pix_mp.plane_fmt[i].sizeimage;
	}
	if (xioctl(dec, VIDIOC_G_SELECTION, &s))
		die("CAPTURE G_SELECTION COMPOSE: %s", strerror(errno));
	vis = s.r;
	if (xioctl(dec, VIDIOC_G_CTRL, &c))
		die("G_CTRL MIN_BUFFERS_FOR_CAPTURE: %s", strerror(errno));
	dpb = c.value;
	printf("CAPTURE %s coded %ux%u visible %ux%u@%d,%d planes %u bpl %u/%u sizeimage %u/%u "
	       "min_buffers %u colorspace %u\n", fcc(f.fmt.pix_mp.pixelformat), coded_w, coded_h,
	       vis.width, vis.height, vis.left, vis.top, cplanes, cbpl[0], cbpl[1], csize[0], csize[1],
	       dpb, f.fmt.pix_mp.colorspace);
	if (f.fmt.pix_mp.pixelformat != V4L2_PIX_FMT_MT21C || cplanes != 2)
		die("expected 2-plane MT21C");
	if (max_cw && (coded_w > max_cw || coded_h > max_ch))
		die("CAPTURE format %ux%u larger than -X %ux%u: not allocated", coded_w, coded_h,
		    max_cw, max_ch);
	cap_seq_next = 0;

	cn = dpb + extra_bufs;
	if (cn > MAXB)
		cn = MAXB;
	reqbufs(dec, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, V4L2_MEMORY_MMAP, &cn,
		cached ? V4L2_MEMORY_FLAG_NON_COHERENT : 0, &caps);
	printf("CAPTURE %u buffers%s (caps 0x%x%s)\n", cn, cached ? " non-coherent" : "", caps,
	       caps & V4L2_BUF_CAP_SUPPORTS_MMAP_CACHE_HINTS ? " cache-hints" : "");
	map_bufs(dec, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, cbuf, cn, 2, PROT_READ, conv_mdp);
	printf("CAPTURE plane lengths %zu/%zu\n", cbuf[0].len[0], cbuf[0].len[1]);
	for (i = 0; i < cn; i++)
		queue_capture(i);
	streamon(dec, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
	cap_on = true;

	i420_size = (size_t)vis.width * vis.height + 2 * (size_t)((vis.width + 1) / 2) * ((vis.height + 1) / 2);
	free(i420);
	free(nv12tmp);
	i420 = malloc(i420_size);
	nv12tmp = malloc(ALIGN(coded_w, 16) * ALIGN(coded_h, 32) * 3 / 2);
	if (conv_mdp && (size_t)coded_w * coded_h > 1280 * 736 && !mdp_force)
		die("MDP conversion refused at %ux%u: jobs this large can exceed the VPU IPI timeout "
		    "and panic the kernel on #107 (use -c cpu, or -M to force)", coded_w, coded_h);
	if (conv_mdp && mdp < 0)
		setup_mdp();
}

static void dequeue_captures(void);

static void handle_events(void)
{
	struct v4l2_event ev;

	while (!xioctl(dec, VIDIOC_DQEVENT, &ev)) {
		if (ev.type == V4L2_EVENT_SOURCE_CHANGE) {
			src_changes++;
			printf("EVENT source change (changes 0x%x) at %.3f s\n", ev.u.src_change.changes,
			       now() - t_start);
			if (!cap_on) {
				setup_capture();
			} else {
				unsigned j, k, old_dpb = dpb;
				struct v4l2_buffer vb;

				/* frames from before the change are done already: take them first */
				dequeue_captures();
				if (conv_mdp || conv_lib)
					die("mid-stream resolution change: only -c cpu/none handle it");
				streamoff(dec, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
				for (j = 0; j < cn; j++)
					for (k = 0; k < 2; k++)
						munmap(cbuf[j].p[k], cbuf[j].len[k]);
				k = 0;
				reqbufs(dec, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, V4L2_MEMORY_MMAP, &k, 0, NULL);
				(void)vb;
				drc_count++;
				setup_capture();
				printf("DRC %u: min_buffers %u -> %u\n", drc_count, old_dpb, dpb);
			}
		} else if (ev.type == V4L2_EVENT_EOS) {
			printf("EVENT eos\n");
		}
	}
}

/* visible I420 from packed planes with given strides */
static void pack_i420(const uint8_t *y, unsigned ys, const uint8_t *u, unsigned us, int ustep,
		      const uint8_t *v, unsigned vs)
{
	unsigned w = vis.width, h = vis.height, cw = (w + 1) / 2, ch = (h + 1) / 2, r, x;
	uint8_t *o = i420;

	for (r = 0; r < h; r++, o += w)
		memcpy(o, y + r * ys, w);
	for (r = 0; r < ch; r++) {
		const uint8_t *s = u + r * us;

		if (ustep == 1)
			memcpy(o, s, cw);
		else
			for (x = 0; x < cw; x++)
				o[x] = s[x * ustep];
		o += cw;
	}
	for (r = 0; r < ch; r++) {
		const uint8_t *s = v + r * vs;

		if (ustep == 1)
			memcpy(o, s, cw);
		else
			for (x = 0; x < cw; x++)
				o[x] = s[x * ustep];
		o += cw;
	}
}

static void hash(char out[33])
{
	struct md5 m;

	md5_init(&m);
	md5_update(&m, i420, i420_size);
	md5_final(&m, out);
}

static bool want_dump(unsigned n)
{
	int i;

	if (!dump_pfx)
		return false;
	for (i = 0; i < ndump; i++)
		if (dump_frames[i] == (int)n)
			return true;
	return false;
}

static void write_file(const char *path, const void *p, size_t n)
{
	FILE *f = fopen(path, "wb");

	if (!f || fwrite(p, 1, n, f) != n)
		die("write %s: %s", path, strerror(errno));
	fclose(f);
}

static void mdp_convert(unsigned di, const struct v4l2_plane *dpl, char md5[33], bool dump)
{
	struct v4l2_plane in[2] = { 0 }, out[3] = { 0 };
	struct v4l2_buffer ib = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = V4L2_MEMORY_DMABUF,
				  .index = di, .length = 2, .m.planes = in };
	struct v4l2_buffer ob = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_MMAP,
				  .index = 0, .length = mplanes, .m.planes = out };
	struct pollfd pfd = { .fd = mdp, .events = POLLIN };
	double t0 = now(), dt;
	unsigned j;
	int r;

	for (j = 0; j < 2; j++) {
		in[j].m.fd = cbuf[di].fd[j];
		in[j].length = cbuf[di].len[j];
		in[j].bytesused = dpl[j].bytesused;
	}
	if (xioctl(mdp, VIDIOC_QBUF, &ib))
		die("MDP OUTPUT QBUF (dmabuf) %u: %s", di, strerror(errno));
	if (xioctl(mdp, VIDIOC_QBUF, &ob))
		die("MDP CAPTURE QBUF: %s", strerror(errno));
	r = poll(&pfd, 1, 2000);
	if (r <= 0)
		die("MDP timeout (poll %d, revents 0x%x)", r, pfd.revents);
	memset(out, 0, sizeof(out));
	ob.m.planes = out;
	if (xioctl(mdp, VIDIOC_DQBUF, &ob))
		die("MDP CAPTURE DQBUF: %s", strerror(errno));
	memset(in, 0, sizeof(in));
	ib.m.planes = in;
	ib.memory = V4L2_MEMORY_DMABUF;
	while (xioctl(mdp, VIDIOC_DQBUF, &ib)) {
		if (errno != EAGAIN)
			die("MDP OUTPUT DQBUF: %s", strerror(errno));
		poll(&(struct pollfd){ .fd = mdp, .events = POLLOUT }, 1, 100);
	}
	dt = now() - t0;
	mdp_sum += dt;
	if (dt > mdp_max)
		mdp_max = dt;
	if ((ob.flags | ib.flags) & V4L2_BUF_FLAG_ERROR)
		printf("MDP buffer error flag (cap 0x%x out 0x%x)\n", ob.flags, ib.flags);

	if (mdp_fmt == V4L2_PIX_FMT_YUV420M)
		pack_i420(mbuf[0].p[0], mbpl[0], mbuf[0].p[1], mbpl[1], 1, mbuf[0].p[2], mbpl[2]);
	else if (mdp_fmt == V4L2_PIX_FMT_NV12M)
		pack_i420(mbuf[0].p[0], mbpl[0], mbuf[0].p[1], mbpl[1], 2,
			  (uint8_t *)mbuf[0].p[1] + 1, mbpl[1]);
	else { /* YVU420 single plane: Y, V, U, chroma stride bpl/2 */
		const uint8_t *y = mbuf[0].p[0];
		size_t ys = (size_t)mbpl[0] * vis.height;

		pack_i420(y, mbpl[0], y + ys + ys / 4, mbpl[0] / 2, 1, y + ys, mbpl[0] / 2);
	}
	hash(md5);
	if (dump) {
		char path[512];

		snprintf(path, sizeof(path), "%s-f%03u.mdp.i420", dump_pfx, frames);
		write_file(path, i420, i420_size);
	}
}

static void cpu_convert(unsigned di, char md5[33], bool dump)
{
	unsigned aw = ALIGN(coded_w, 16), ah = ALIGN(coded_h, 32), r;
	double t0 = now(), dt;
	const uint8_t *y = nv12tmp, *uv = nv12tmp + (size_t)aw * ah;

	convert_mt21_to_nv12(nv12tmp, nv12tmp + (size_t)aw * ah, cbuf[di].p[0], cbuf[di].p[1],
			     coded_w, coded_h, csize[0], csize[1]);
	dt = now() - t0;
	cpu_sum += dt;
	if (dt > cpu_max)
		cpu_max = dt;
	y += (size_t)vis.top * aw + vis.left;
	uv += (size_t)(vis.top / 2) * aw + (vis.left & ~1u);
	pack_i420(y, aw, uv, aw, 2, uv + 1, aw);
	hash(md5);
	(void)r;
	if (dump) {
		char path[512];

		snprintf(path, sizeof(path), "%s-f%03u.cpu.i420", dump_pfx, frames);
		write_file(path, i420, i420_size);
	}
}

#ifdef WITH_LIBMT21C
static mt21c_converter *lib;
static uint8_t *libdst;
static size_t lib_stride;

/* libmt21c, as CpuMt21Converter in v4l2_codec2 calls it: footer basis = sizeimage, the
 * mapped plane lengths checked against it, the visible rectangle written into a
 * minigbm-shaped NV12 buffer (stride ALIGN(w, 64), CbCr at stride * h). */
static void lib_convert(unsigned di, char md5[33], bool dump)
{
	unsigned w = vis.left + vis.width, h = vis.top + vis.height;
	struct mt21c_src src = { .y = cbuf[di].p[0], .y_len = csize[0], .uv = cbuf[di].p[1],
				 .uv_len = csize[1], .stride = cbpl[0], .coded_height = coded_h,
				 .y_footer = MT21C_FOOTER_AUTO, .uv_footer = MT21C_FOOTER_AUTO,
				 .y_buf_len = cbuf[di].len[0], .uv_buf_len = cbuf[di].len[1] };
	struct mt21c_dst dst;
	double t0, dt;
	const uint8_t *y, *uv;
	int r;

	if (!lib) {
		lib = mt21c_create(lib_threads);
		lib_stride = ALIGN(w, 64);
		libdst = malloc(lib_stride * h + lib_stride * ((h + 1) / 2));
		if (!lib || !libdst)
			die("libmt21c: out of memory");
		printf("libmt21c %s %s threads %d dst stride %zu (minigbm NV12)\n", MT21C_VERSION,
		       mt21c_have_neon() ? "neon" : "scalar", lib_threads, lib_stride);
	}
	dst = (struct mt21c_dst){ libdst, lib_stride, libdst + lib_stride * h, lib_stride };
	t0 = now();
	r = mt21c_convert(lib, &src, &dst, w, h);
	dt = now() - t0;
	if (r) {
		lib_errors++;
		printf("libmt21c: mt21c_convert failed: %s\n", strerror(-r));
		memset(md5, '0', 32);
		md5[32] = 0;
		return;
	}
	lib_sum += dt;
	if (dt > lib_max)
		lib_max = dt;
	y = libdst + (size_t)vis.top * lib_stride + vis.left;
	uv = libdst + lib_stride * h + (size_t)(vis.top / 2) * lib_stride + (vis.left & ~1u);
	pack_i420(y, lib_stride, uv, lib_stride, 2, uv + 1, lib_stride);
	hash(md5);
	if (dump) {
		char path[512];

		snprintf(path, sizeof(path), "%s-f%03u.lib.i420", dump_pfx, frames);
		write_file(path, i420, i420_size);
	}
}
#endif

static void dump_raw(unsigned di, const struct v4l2_buffer *vb, const struct v4l2_plane *pl)
{
	char path[512];
	FILE *f;
	unsigned j;

	for (j = 0; j < 2; j++) {
		snprintf(path, sizeof(path), "%s-f%03u.%s.mt21", dump_pfx, frames, j ? "c" : "y");
		write_file(path, cbuf[di].p[j], cbuf[di].len[j]);
	}
	snprintf(path, sizeof(path), "%s-f%03u.txt", dump_pfx, frames);
	f = fopen(path, "w");
	if (!f)
		die("write %s", path);
	fprintf(f, "frame %u (display order) capture_index %u sequence %u timestamp %ld.%06ld flags 0x%x\n"
		"pixelformat MT21 (V4L2_PIX_FMT_MT21C), 2 memory planes (multi-planar)\n"
		"coded %ux%u (G_FMT width/height) visible %ux%u@%d,%d (G_SELECTION COMPOSE)\n",
		frames, di, vb->sequence, (long)vb->timestamp.tv_sec, (long)vb->timestamp.tv_usec,
		vb->flags, coded_w, coded_h, vis.width, vis.height, vis.left, vis.top);
	for (j = 0; j < 2; j++)
		fprintf(f, "plane %u (%s): bytesperline %u sizeimage %u bytesused %u buffer_length %zu "
			"data_offset %u -> file has buffer_length bytes\n", j, j ? "chroma" : "luma",
			cbpl[j], csize[j], pl[j].bytesused, cbuf[di].len[j], pl[j].data_offset);
	fclose(f);
}

static void handle_frame(unsigned di, struct v4l2_buffer *vb, struct v4l2_plane *pl)
{
	char m1[33] = "", m2[33] = "", m3[33] = "";
	const char *ref = frames < nrefs ? refs[frames] : NULL;
	bool dump = want_dump(frames);
	unsigned j;

	if (!t_first)
		t_first = now();
	t_last = now();
	if (dump)
		dump_raw(di, vb, pl);
	if (conv_mdp)
		mdp_convert(di, pl, m1, dump);
	if (conv_cpu)
		cpu_convert(di, conv_mdp ? m2 : m1, dump);
#ifdef WITH_LIBMT21C
	if (conv_lib) {
		lib_convert(di, m3, dump);
		if (!m1[0])
			strcpy(m1, m3);
	}
#endif
	if (md5_out && m1[0])
		fprintf(md5_out, "%s\n", m1);
	if (subseq && nrefs) {
		/* in order, gaps allowed: the next reference frame that matches */
		for (j = ref_pos; j < nrefs && strcmp(refs[j], m1); j++)
			;
		if (j < nrefs) {
			refs_skipped += j - ref_pos;
			ref = refs[j];
			ref_pos = j + 1;
		} else {
			ref = "no match";
		}
	}
	if (ref && loops == 1) {
		if (conv_mdp) {
			if (!strcmp(m1, ref))
				ok_mdp++;
			else
				bad_mdp++;
		}
		if (conv_cpu) {
			const char *c = conv_mdp ? m2 : m1;

			if (!strcmp(c, ref))
				ok_cpu++;
			else
				bad_cpu++;
		}
	}
	if (conv_mdp && conv_cpu) {
		if (!strcmp(m1, m2))
			ok_mdpcpu++;
		else
			bad_mdpcpu++;
	}
	if (conv_lib) {
		if (ref && loops == 1) {
			if (!strcmp(m3, ref))
				ok_lib++;
			else
				bad_lib++;
		}
		if (conv_cpu) {
			const char *c = conv_mdp ? m2 : m1;

			if (!strcmp(c, m3))
				ok_libcpu++;
			else
				bad_libcpu++;
		}
	}
	if (!quiet)
		printf("frame %3u buf %2u ts %ld.%-4ld used %u/%u flags 0x%05x %s%s%s%s%s%s%s\n", frames,
		       di, (long)vb->timestamp.tv_sec, (long)vb->timestamp.tv_usec, pl[0].bytesused,
		       pl[1].bytesused, vb->flags,
		       conv_mdp ? "mdp " : (conv_cpu ? "cpu " : (conv_lib ? "lib " : "")), m1,
		       conv_mdp && conv_cpu ? " cpu " : "", m2,
		       conv_lib && (conv_mdp || conv_cpu) ? " lib " : "",
		       conv_lib && (conv_mdp || conv_cpu) ? m3 : "",
		       ref && loops == 1 && m1[0] ?
			       (strcmp(m1, ref) || (conv_lib && strcmp(m3, ref)) ? " MISMATCH" : " ok") : "");
	frames++;
}

static void dequeue_captures(void)
{
	for (;;) {
		struct v4l2_plane pl[2] = { 0 };
		struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
					  .memory = V4L2_MEMORY_MMAP, .length = 2, .m.planes = pl };

		if (xioctl(dec, VIDIOC_DQBUF, &vb)) {
			if (errno == EPIPE) {
				/* stopped by the drain test: wait for the START */
				if (drain_phase != 2)
					got_last = true;
				return;
			}
			if (errno != EAGAIN)
				die("CAPTURE DQBUF: %s", strerror(errno));
			return;
		}
		if (!(vb.flags & V4L2_BUF_FLAG_ERROR)) {
			if (vb.sequence != cap_seq_next)
				seq_err_cap++;
			cap_seq_next = vb.sequence + 1;
		}
		if (vb.flags & V4L2_BUF_FLAG_ERROR) {
			cap_errors++;
			printf("CAPTURE error flag: buf %u ts %ld.%ld\n", vb.index, (long)vb.timestamp.tv_sec,
			       (long)vb.timestamp.tv_usec);
		} else if (pl[0].bytesused) {
			if (drain_phase == 1 && vb.timestamp.tv_sec == 0 && vb.timestamp.tv_usec > drain_at) {
				post_stop_frames++;
				printf("DRAIN: frame of unit %ld (queued after STOP) before LAST\n",
				       (long)vb.timestamp.tv_usec);
			}
			if (frames < max_frames)
				handle_frame(vb.index, &vb, pl);
		} else if (!(vb.flags & V4L2_BUF_FLAG_LAST)) {
			empty_bufs++;
		}
		if (vb.flags & V4L2_BUF_FLAG_LAST) {
			if (drain_phase == 1) {
				drain_phase = 2;
				t_stopped = now();
				printf("DRAIN: LAST after %u frames (%zu units queued)\n", frames, next_unit);
				queue_capture(vb.index); /* for after the START */
				return;
			}
			got_last = true;
			return;
		}
		queue_capture(vb.index);
	}
}

/* -e: CAPTURE streaming with the default format before the stream header, then a drain */
static void early_drain(void)
{
	struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
	struct v4l2_decoder_cmd c = { .cmd = V4L2_DEC_CMD_STOP };
	double t0;
	unsigned i;

	if (xioctl(dec, VIDIOC_G_FMT, &f))
		die("CAPTURE G_FMT (default): %s", strerror(errno));
	cplanes = f.fmt.pix_mp.num_planes;
	cn = 2;
	reqbufs(dec, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, V4L2_MEMORY_MMAP, &cn, 0, NULL);
	map_bufs(dec, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, cbuf, cn, cplanes, PROT_READ, false);
	for (i = 0; i < cn; i++)
		queue_capture(i);
	streamon(dec, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
	cap_on = true;
	printf("EARLY: CAPTURE %s %ux%u, %u buffers, streaming before the header\n",
	       fcc(f.fmt.pix_mp.pixelformat), f.fmt.pix_mp.width, f.fmt.pix_mp.height, cn);
	if (xioctl(dec, VIDIOC_DECODER_CMD, &c))
		die("EARLY: DECODER_CMD STOP: %s", strerror(errno));
	for (t0 = now(); now() - t0 < 2 && !early_last;) {
		struct v4l2_plane pl[2] = { 0 };
		struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
					  .memory = V4L2_MEMORY_MMAP, .length = 2, .m.planes = pl };

		poll(&(struct pollfd){ .fd = dec, .events = POLLIN }, 1, 100);
		if (xioctl(dec, VIDIOC_DQBUF, &vb))
			continue;
		if (vb.flags & V4L2_BUF_FLAG_LAST)
			early_last = 1;
		printf("EARLY: CAPTURE buf %u flags 0x%x bytesused %u\n", vb.index, vb.flags, pl[0].bytesused);
	}
	printf("EARLY: LAST %s\n", early_last ? "received" : "NOT received in 2 s");
	early_stop = 1; /* stopped: count what comes back */
}

static void early_restart(void)
{
	struct v4l2_decoder_cmd c = { .cmd = V4L2_DEC_CMD_START };
	struct v4l2_event ev;
	double t0 = now();
	unsigned i;

	while (now() - t0 < 0.5) {
		poll(&(struct pollfd){ .fd = dec, .events = POLLIN | POLLOUT | POLLPRI }, 1, 50);
		while (!xioctl(dec, VIDIOC_DQEVENT, &ev))
			if (ev.type == V4L2_EVENT_SOURCE_CHANGE)
				early_parsed++;
		dequeue_outputs();
	}
	printf("EARLY: while stopped: %u source changes, %u OUTPUT buffers returned\n", early_parsed,
	       early_returned);
	if (xioctl(dec, VIDIOC_DECODER_CMD, &c))
		die("EARLY: DECODER_CMD START: %s", strerror(errno));
	printf("EARLY: START\n");
	early_stop = 2;
	/*
	 * The CAPTURE buffers of the default format are re-allocated when the source
	 * change comes. The driver must not decode into the one still queued before
	 * that (DANGEROUS on kernels without that check: never run -e there).
	 */
	(void)i;
}

static void read_refs(void)
{
	FILE *f = fopen(ref_path, "r");
	char line[128];

	if (!f)
		die("open %s", ref_path);
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, " \r\n")] = 0;
		if (strlen(line) != 32)
			continue;
		refs = realloc(refs, (nrefs + 1) * sizeof(*refs));
		refs[nrefs++] = strdup(line);
	}
	fclose(f);
}

static void cpu_stat(unsigned long long *busy, unsigned long long *total)
{
	unsigned long long v[10] = { 0 };
	FILE *f = fopen("/proc/stat", "r");
	int i;

	*busy = *total = 0;
	if (!f)
		return;
	if (fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4],
		   &v[5], &v[6], &v[7]) == 8) {
		for (i = 0; i < 8; i++)
			*total += v[i];
		*busy = *total - v[3] - v[4];
	}
	fclose(f);
}

int main(int argc, char **argv)
{
	struct v4l2_format f = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };
	struct v4l2_event_subscription sub = { .type = V4L2_EVENT_SOURCE_CHANGE };
	struct v4l2_capability cap = { 0 };
	unsigned long long b0, t0, b1, t1;
	struct rusage ru0, ru1;
	double last_progress, cpu_self, wall;
	unsigned last_frames = 0, i;
	size_t last_unit = 0;
	int opt, ret = 0;
	const char *clip;

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((opt = getopt(argc, argv, "d:p:c:f:r:o:D:F:n:s:kx:CL:quMT:Z:S:A::Y:z:IP:O:Qe2:X:")) != -1) {
		switch (opt) {
		case 'd': dec_dev = optarg; break;
		case 'p': mdp_dev = optarg; break;
		case 'c':
			conv_mdp = !strcmp(optarg, "mdp") || !strcmp(optarg, "both");
			conv_cpu = !strcmp(optarg, "cpu") || !strcmp(optarg, "both") ||
				   !strcmp(optarg, "libcpu");
			conv_lib = !strcmp(optarg, "lib") || !strcmp(optarg, "libcpu");
#ifndef WITH_LIBMT21C
			if (conv_lib)
				die("-c %s needs a build with -DWITH_LIBMT21C (build-lib.sh)", optarg);
#endif
			if (!conv_mdp && !conv_cpu && !conv_lib && strcmp(optarg, "none"))
				die("bad -c %s", optarg);
			break;
		case 'T': lib_threads = atoi(optarg); break;
		case 'f':
			if (!strcmp(optarg, "YM12"))
				mdp_fmt = V4L2_PIX_FMT_YUV420M;
			else if (!strcmp(optarg, "NM12"))
				mdp_fmt = V4L2_PIX_FMT_NV12M;
			else if (!strcmp(optarg, "YV12"))
				mdp_fmt = V4L2_PIX_FMT_YVU420;
			else
				die("bad -f %s", optarg);
			break;
		case 'r': ref_path = optarg; break;
		case 'o': md5_out_path = optarg; break;
		case 'D': dump_pfx = optarg; break;
		case 'F': dump_list = optarg; break;
		case 'n': max_frames = atoi(optarg); break;
		case 's': h264_au = !strcmp(optarg, "au"); break;
		case 'k': keep_sei = 1; break;
		case 'x': extra_bufs = atoi(optarg); break;
		case 'C': cached = 1; break;
		case 'L': loops = atoi(optarg); break;
		case 'q': quiet = 1; break;
		case 'u': list_units = 1; break;
		case 'M': mdp_force = 1; break;
		case 'Z': zpad = atoi(optarg); break;
		case 'Y': zalign = atoi(optarg); break;
		case 'S': drain_at = !strcmp(optarg, "g") ? -2 : atol(optarg); break;
		case 'A':
			drain_restart = 1;
			seek_restart = optarg && !strcmp(optarg, "s");
			break;
		case 'z': zfixed = atoi(optarg); break;
		case 'I': subseq = 1; break;
		case 'P': data_off = atoi(optarg); break;
		case 'O':
			if (strcmp(optarg, "heap"))
				die("bad -O %s", optarg);
			heap_out = 1;
			break;
		case 'Q': prequeue = 1; break;
		case 'e': early_stop = 1; break;
		case '2': merge_at = atol(optarg); break;
		case 'X': if (sscanf(optarg, "%ux%u", &max_cw, &max_ch) != 2) die("-X WxH"); break;
		default: die("see the comment at the top of vdec-test.c for usage");
		}
	}
	if (optind >= argc)
		die("no clip");
	clip = argv[optind];
	if (dump_pfx) {
		char *s = strdup(dump_list), *t;

		for (t = strtok(s, ","); t && ndump < 64; t = strtok(NULL, ","))
			dump_frames[ndump++] = atoi(t);
	}
	if (ref_path)
		read_refs();
	if (md5_out_path && !(md5_out = fopen(md5_out_path, "w")))
		die("open %s", md5_out_path);

	load(clip);
	if (file_len > 4 && !memcmp(file_buf, "DKIF", 4))
		parse_ivf();
	else
		parse_h264();
	if ((zpad || zalign || zfixed >= 0) && codec == V4L2_PIX_FMT_H264 && h264_au)
		pad_units();
	if (merge_at >= 0)
		merge_units();
	if (drain_at == -2)
		drain_at = second_key_boundary();
	printf("clip %s codec %s units %zu (max %zu bytes)%s%s ivf %ux%u\n", clip, fcc(codec), nunits,
	       max_unit, codec == V4L2_PIX_FMT_H264 ? (h264_au ? " h264=au" : " h264=nal") : "",
	       keep_sei ? "+sei" : "", ivf_w, ivf_h);
	if (list_units) {
		for (i = 0; i < nunits; i++)
			printf("unit %zu type %d size %zu\n", (size_t)i, units[i].type, units[i].n);
		return 0;
	}

	dec = open(dec_dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (dec < 0)
		die("open %s: %s", dec_dev, strerror(errno));
	if (xioctl(dec, VIDIOC_QUERYCAP, &cap))
		die("QUERYCAP: %s", strerror(errno));
	printf("decoder %s card '%s' bus %s\n", cap.driver, cap.card, cap.bus_info);
	if (xioctl(dec, VIDIOC_SUBSCRIBE_EVENT, &sub))
		die("SUBSCRIBE SOURCE_CHANGE: %s", strerror(errno));
	sub.type = V4L2_EVENT_EOS;
	if (xioctl(dec, VIDIOC_SUBSCRIBE_EVENT, &sub))
		printf("SUBSCRIBE EOS: %s\n", strerror(errno));

	osize = ALIGN(max_unit + data_off + 4096, 4096);
	if (osize < 1 << 20)
		osize = 1 << 20;
	f.fmt.pix_mp.pixelformat = codec;
	f.fmt.pix_mp.width = ivf_w;
	f.fmt.pix_mp.height = ivf_h;
	f.fmt.pix_mp.num_planes = 1;
	f.fmt.pix_mp.plane_fmt[0].sizeimage = osize;
	if (xioctl(dec, VIDIOC_S_FMT, &f))
		die("OUTPUT S_FMT %s: %s", fcc(codec), strerror(errno));
	printf("OUTPUT %s sizeimage %u (asked %zu)\n", fcc(f.fmt.pix_mp.pixelformat),
	       f.fmt.pix_mp.plane_fmt[0].sizeimage, osize);
	if (heap_out) {
		reqbufs(dec, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, V4L2_MEMORY_DMABUF, &on, 0, NULL);
		heap_fd = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
		if (heap_fd < 0)
			die("open /dev/dma_heap/system: %s", strerror(errno));
		for (i = 0; i < on; i++) {
			struct dma_heap_allocation_data a = { .len = osize, .fd_flags = O_RDWR | O_CLOEXEC };

			if (xioctl(heap_fd, DMA_HEAP_IOCTL_ALLOC, &a))
				die("DMA_HEAP_IOCTL_ALLOC %zu: %s", osize, strerror(errno));
			ofd[i] = a.fd;
			obuf[i].p[0] = mmap(NULL, osize, PROT_READ | PROT_WRITE, MAP_SHARED, a.fd, 0);
			if (obuf[i].p[0] == MAP_FAILED)
				die("mmap dmabuf: %s", strerror(errno));
			obuf[i].len[0] = osize;
		}
		printf("OUTPUT %u DMABUF buffers from the system dma-heap (cached), %zu bytes\n", on, osize);
	} else {
		reqbufs(dec, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, V4L2_MEMORY_MMAP, &on, 0, NULL);
		map_bufs(dec, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, obuf, on, 1, PROT_READ | PROT_WRITE, false);
	}
	if (data_off)
		printf("OUTPUT data at offset %d (data_offset)\n", data_off);

	getrusage(RUSAGE_SELF, &ru0);
	cpu_stat(&b0, &t0);
	if (prequeue) {
		for (i = 0; i < on; i++)
			queue_output(i);
		printf("OUTPUT %u buffers queued before STREAMON\n", on);
	}
	streamon(dec, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
	if (early_stop)
		early_drain();
	if (!prequeue)
		for (i = 0; i < on; i++)
			queue_output(i);
	if (early_stop)
		early_restart();
	last_progress = now();
	while (!got_last) {
		struct pollfd p = { .fd = dec, .events = POLLIN | POLLOUT | POLLPRI };
		int r = poll(&p, 1, 100);

		if (r < 0 && errno != EINTR)
			die("poll: %s", strerror(errno));
		if (r > 0 && (p.revents & POLLERR) && !(p.revents & (POLLIN | POLLOUT | POLLPRI)))
			usleep(1000);
		handle_events();
		dequeue_outputs();
		if (cap_on)
			dequeue_captures();
		if (drain_phase == 2 && now() - t_stopped > 0.5) {
			if (!drain_restart) {
				printf("DRAIN: tearing down with %zu units queued, post-STOP buffers pending\n",
				       next_unit);
				break;
			} else if (seek_restart) {
				/* a seek: OUTPUT off and on, then on from the unit after the STOP */
				streamoff(dec, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
				for (i = 0; i < on; i++)
					obusy[i] = false;
				streamon(dec, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
				next_unit = drain_at + 1;
				drain_phase = 3;
				printf("DRAIN: SEEK (OUTPUT STREAMOFF/STREAMON), queuing from unit %zu\n", next_unit);
				for (i = 0; i < on; i++)
					queue_output(i);
				last_progress = now();
			} else {
				struct v4l2_decoder_cmd c = { .cmd = V4L2_DEC_CMD_START };

				if (xioctl(dec, VIDIOC_DECODER_CMD, &c))
					die("DECODER_CMD START: %s", strerror(errno));
				drain_phase = 3;
				printf("DRAIN: START\n");
				last_progress = now();
			}
		}
		if (drain_phase == 2) {
			last_progress = now();
			continue;
		}
		if (drain_phase == 1 && !all_units_queued())
			last_progress = now(); /* waiting for LAST */
		if (cap_on && !stop_sent && all_units_queued() && drain_phase != 1)
			send_stop();
		if (frames >= max_frames && !stop_sent)
			send_stop();
		if (frames != last_frames || next_unit != last_unit) {
			last_frames = frames;
			last_unit = next_unit;
			last_progress = now();
		} else if (now() - last_progress > 5) {
			printf("STALL: no progress for 5 s: frames %u units queued %zu/%zu loop %d cap_on %d "
			       "stop_sent %d\n", frames, next_unit, nunits, loop_no, cap_on, stop_sent);
			for (i = 0; i < on; i++)
				if (obusy[i])
					printf("  output buf %u still queued\n", i);
			ret = 3;
			break;
		}
	}
	getrusage(RUSAGE_SELF, &ru1);
	cpu_stat(&b1, &t1);
	wall = now() - t_start;
	cpu_self = (ru1.ru_utime.tv_sec - ru0.ru_utime.tv_sec + ru1.ru_stime.tv_sec - ru0.ru_stime.tv_sec) +
		   (ru1.ru_utime.tv_usec - ru0.ru_utime.tv_usec + ru1.ru_stime.tv_usec - ru0.ru_stime.tv_usec) / 1e6;

	{
		double t_td = now();

		if (cap_on)
			streamoff(dec, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
		streamoff(dec, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
		teardown_ms = 1000 * (now() - t_td);
	}
	if (mdp >= 0) {
		streamoff(mdp, V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE);
		streamoff(mdp, V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE);
	}
	if (md5_out)
		fclose(md5_out);

	printf("RESULT clip=%s codec=%s coded=%ux%u visible=%ux%u frames=%u ref=%u units=%zu loops=%d "
	       "cap_err=%u out_err=%u empty=%u srcchg=%u dpb=%u bufs=%u wall=%.3f fps_total=%.1f "
	       "fps_steady=%.1f cpu_self=%.1f%% cpu_sys=%.1f%%/600%%",
	       strrchr(clip, '/') ? strrchr(clip, '/') + 1 : clip, fcc(codec), coded_w, coded_h, vis.width,
	       vis.height, frames, nrefs, nunits, loops, cap_errors, out_errors, empty_bufs, src_changes,
	       dpb, cn, wall, frames / wall, frames > 1 ? (frames - 1) / (t_last - t_first) : 0,
	       100 * cpu_self / wall, t1 > t0 ? 600.0 * (b1 - b0) / (t1 - t0) : 0);
	if (conv_mdp)
		printf(" mdp_ms=%.2f/%.2f", frames ? 1000 * mdp_sum / frames : 0, 1000 * mdp_max);
	if (conv_cpu)
		printf(" cpuconv_ms=%.2f/%.2f", frames ? 1000 * cpu_sum / frames : 0, 1000 * cpu_max);
	if (conv_lib)
		printf(" libconv_ms=%.2f/%.2f lib_threads=%d lib_err=%u", frames ? 1000 * lib_sum / frames : 0,
		       1000 * lib_max, lib_threads, lib_errors);
	if (ref_path && loops == 1) {
		if (conv_mdp)
			printf(" mdp_match=%u/%u", ok_mdp, ok_mdp + bad_mdp);
		if (conv_cpu)
			printf(" cpu_match=%u/%u", ok_cpu, ok_cpu + bad_cpu);
	}
	if (conv_mdp && conv_cpu)
		printf(" mdp_eq_cpu=%u/%u", ok_mdpcpu, ok_mdpcpu + bad_mdpcpu);
	if (conv_lib && ref_path && loops == 1)
		printf(" lib_match=%u/%u", ok_lib, ok_lib + bad_lib);
	if (conv_lib && conv_cpu)
		printf(" lib_eq_cpu=%u/%u", ok_libcpu, ok_libcpu + bad_libcpu);
	printf(" seq_err_cap=%u seq_err_out=%u drc=%u teardown_ms=%.1f", seq_err_cap, seq_err_out,
	       drc_count, teardown_ms);
	if (subseq)
		printf(" subseq=1 refs_skipped=%u", refs_skipped);
	if (zfixed >= 0)
		printf(" zfixed=%d", zfixed);
	if (data_off)
		printf(" data_offset=%d", data_off);
	if (heap_out)
		printf(" output=heap");
	if (prequeue)
		printf(" prequeue=1");
	if (merge_at >= 0)
		printf(" merged=%ld", merge_at);
	if (early_stop)
		printf(" early_last=%u early_parsed=%u early_returned=%u", early_last, early_parsed,
		       early_returned);
	if (zpad)
		printf(" zpad=%d", zpad);
	if (zalign)
		printf(" zalign=%d", zalign);
	if (drain_at >= 0)
		printf(" drain_at=%ld drain_phase=%d post_stop_frames=%u out_while_stopped=%u restart=%d",
		       drain_at, drain_phase, post_stop_frames, out_while_stopped, drain_restart);
	printf("\n");
	if (!ret && (bad_mdp || bad_cpu || bad_lib || bad_libcpu || lib_errors ||
		     (ref_path && loops == 1 && frames != nrefs && !subseq &&
		      !(drain_at >= 0 && !drain_restart))))
		ret = 1;
	if (!ret && early_stop && (!early_last || early_parsed || early_returned))
		ret = 5;
	if (!ret && drain_at >= 0 && (post_stop_frames || out_while_stopped || drain_phase < 2))
		ret = 4;
	if (!ret && (cap_errors || out_errors))
		ret = 2;
	return ret;
}
