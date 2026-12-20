/*
 * venc-test: MT8173 stateful encoder (mtk-vcodec-enc, H.264 on video3, VP8 on video4) test.
 *
 * Reads raw NV12 frames (tightly packed W x H, Y then interleaved UV), encodes them and
 * writes the bitstream (H.264 Annex-B, or VP8 in IVF). The input can be given to the
 * encoder in three ways:
 *   mmap     MMAP NV12M, two driver-allocated buffers (the plain V4L2 path)
 *   dmabuf2  two dma-heap buffers, one per plane (DMABUF import, data_offset 0)
 *   dmabuf1  ONE dma-heap buffer holding both planes, chroma at plane[1].data_offset =
 *            bytesperline * coded_height: the v4l2_codec2 / Chrome layout
 *
 * usage: venc-test -i src.nv12 -W w -H h -o out.{h264,ivf} [options]
 *   -d DEV     encoder node (default /dev/video3)
 *   -b BPS     bitrate (default 4000000)
 *   -g N       GOP size / H.264 I period (default 30)
 *   -P PROF    H.264 profile: base | main | high (default high)
 *   -l LEVEL   H.264 level menu index (V4L2_MPEG_VIDEO_H264_LEVEL_*, default: driver default)
 *   -n N       frames (default: all in the file)
 *   -m MODE    mmap | dmabuf1 | dmabuf2 (default mmap)
 *   -r FPS     frame rate (default 30)
 *
 * Tests for the encoder driver fixes:
 *   -B BPL     ask for this OUTPUT bytesperline (stride) in S_FMT; frames are laid out with
 *              the stride the driver returns, the padding beyond the coded width is 0x5a
 *   -X         no S_FMT on the CAPTURE queue (stream with the default coded format)
 *   -R N       restart test: after N frames STOP, wait for LAST, STREAMOFF both queues,
 *              STREAMON both again (no S_FMT) and encode the rest
 *   -m dmabuf1g  one dma-heap buffer shaped like a minigbm (generic) NV12 buffer: stride
 *              from the driver (see -B), CbCr at stride * visible height, size
 *              stride * ALIGN(3 * height / 2, 64) + -E bytes
 *   -G MODE    dmabuf1g plane lengths: codec2 (sizeimage + data_offset, as v4l2_codec2
 *              sets them) or exact (the dmabuf size), default exact
 *   -E BYTES   extra bytes at the end of a dmabuf1g buffer (minigbm encoder padding)
 *   The V4L2_EVENT_EOS event is subscribed to and reported (eos=).
 *
 * Drain test and three-plane input:
 *   -S K       drain test: ENCODER_CMD STOP right after queuing frame K, keep queuing; after
 *              the LAST buffer a second STOP (must do nothing), then 0.5 s in which no
 *              OUTPUT buffer queued after the STOP may come back (out_while_stopped) and no
 *              second LAST may come (extra_last); then START (-A) and encode the rest, or
 *              tear down
 *   -A         with -S: ENCODER_CMD START after the stopped period
 *   -f FMT     OUTPUT format: nv12m (default) or yuv420m (three planes, MMAP only)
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

#define NOUT 4
#define NCAP 4

static const char *dev = "/dev/video3", *in_path, *out_path, *mode = "mmap";
static unsigned W, H, bitrate = 4000000, gop = 30, fps = 30, nframes = ~0u;
static int profile = V4L2_MPEG_VIDEO_H264_PROFILE_HIGH, level = -1;
static unsigned req_bpl, restart_at, extra_bytes;
static int no_cap_fmt, codec2_len;
static long drain_k = -1;
static int drain_restart, yuv420m;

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
	printf("FATAL: ");
	vprintf(fmt, ap);
	printf("\n");
	va_end(ap);
	exit(2);
}

static const char *fcc(uint32_t f)
{
	static char b[2][5];
	static int i;
	char *p = b[i++ & 1];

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

static void ctrl(int fd, uint32_t id, int val, const char *name)
{
	struct v4l2_control c = { .id = id, .value = val };

	if (xioctl(fd, VIDIOC_S_CTRL, &c))
		printf("S_CTRL %s=%d: %s\n", name, val, strerror(errno));
	else
		printf("ctrl %s=%d\n", name, c.value);
}

static void put16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put32(uint8_t *p, uint32_t v) { put16(p, v); put16(p + 2, v >> 16); }

struct obuf {
	int fd[3];       /* dmabuf fds (dmabuf modes) */
	void *p[3];      /* CPU mappings of plane 0/1(/2) data (start of the plane's data) */
	void *map[3];
	size_t maplen[3];
	size_t len[3];   /* plane length given to the driver */
	size_t off[3];   /* data_offset */
	bool busy;
};

static int heap_alloc(int heap, size_t len)
{
	struct dma_heap_allocation_data a = { .len = len, .fd_flags = O_RDWR | O_CLOEXEC };

	if (xioctl(heap, DMA_HEAP_IOCTL_ALLOC, &a))
		die("DMA_HEAP_IOCTL_ALLOC %zu: %s", len, strerror(errno));
	return a.fd;
}

static void sync_dmabuf(int fd, uint64_t flags)
{
	struct dma_buf_sync s = { .flags = flags | DMA_BUF_SYNC_WRITE };

	if (fd >= 0 && xioctl(fd, DMA_BUF_IOCTL_SYNC, &s))
		printf("DMA_BUF_IOCTL_SYNC: %s\n", strerror(errno));
}

int main(int argc, char **argv)
{
	struct v4l2_capability cap = { 0 };
	struct v4l2_fmtdesc fd_cap = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
	struct v4l2_format fc = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE };
	struct v4l2_format fo = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };
	struct v4l2_selection sel = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT, .target = V4L2_SEL_TGT_CROP };
	struct v4l2_streamparm parm = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE };
	struct v4l2_requestbuffers rb;
	struct obuf ob[NOUT] = { 0 };
	void *cp[NCAP];

	unsigned coded_w, coded_h, bpl[3] = { 0 }, simg[3] = { 0 }, i, j, in_frames, queued = 0, out_frames = 0;
	unsigned np = 2, phase = 0, out_while_stopped = 0, extra_last = 0, stop2_rc = 0;
	double t_stopped = 0;
	unsigned keyframes = 0, errors = 0;
	uint64_t total_bytes = 0;
	uint32_t codec;
	int fd, heap = -1, opt, memory;
	bool stop_sent = false, done = false, dmabuf1, dmabuf, gbm, restarted = false;
	unsigned eos_events = 0, eos_after_last = 0, last_seen = 0, limit;
	FILE *in, *out;
	uint8_t *frame, ivf[32] = { 0 };
	size_t fsize;
	struct stat st;
	struct rusage ru0, ru1;
	double t0, t_first = 0, t_last = 0, wall, last_progress, cpu;

	setvbuf(stdout, NULL, _IOLBF, 0);
	while ((opt = getopt(argc, argv, "d:i:o:W:H:b:g:P:l:n:m:r:B:XR:G:E:S:Af:")) != -1) {
		switch (opt) {
		case 'd': dev = optarg; break;
		case 'i': in_path = optarg; break;
		case 'o': out_path = optarg; break;
		case 'W': W = atoi(optarg); break;
		case 'H': H = atoi(optarg); break;
		case 'b': bitrate = atoi(optarg); break;
		case 'g': gop = atoi(optarg); break;
		case 'P':
			profile = !strcmp(optarg, "base") ? V4L2_MPEG_VIDEO_H264_PROFILE_BASELINE :
				  !strcmp(optarg, "main") ? V4L2_MPEG_VIDEO_H264_PROFILE_MAIN :
							    V4L2_MPEG_VIDEO_H264_PROFILE_HIGH;
			break;
		case 'l': level = atoi(optarg); break;
		case 'n': nframes = atoi(optarg); break;
		case 'm': mode = optarg; break;
		case 'r': fps = atoi(optarg); break;
		case 'B': req_bpl = atoi(optarg); break;
		case 'X': no_cap_fmt = 1; break;
		case 'R': restart_at = atoi(optarg); break;
		case 'G': codec2_len = !strcmp(optarg, "codec2"); break;
		case 'E': extra_bytes = atoi(optarg); break;
		case 'S': drain_k = atol(optarg); break;
		case 'A': drain_restart = 1; break;
		case 'f':
			if (!strcmp(optarg, "yuv420m"))
				yuv420m = 1;
			else if (strcmp(optarg, "nv12m"))
				die("bad -f %s", optarg);
			break;
		default: die("see the comment at the top of venc-test.c for usage");
		}
	}
	if (!in_path || !out_path || !W || !H)
		die("need -i -o -W -H");
	gbm = !strcmp(mode, "dmabuf1g");
	dmabuf1 = gbm || !strcmp(mode, "dmabuf1");
	dmabuf = dmabuf1 || !strcmp(mode, "dmabuf2");
	if (!dmabuf && strcmp(mode, "mmap"))
		die("bad -m %s", mode);
	memory = dmabuf ? V4L2_MEMORY_DMABUF : V4L2_MEMORY_MMAP;
	if (yuv420m && dmabuf)
		die("-f yuv420m: MMAP only");
	np = yuv420m ? 3 : 2;

	in = fopen(in_path, "rb");
	if (!in || fstat(fileno(in), &st))
		die("open %s: %s", in_path, strerror(errno));
	fsize = (size_t)W * H * 3 / 2;
	in_frames = st.st_size / fsize;
	if (nframes > in_frames)
		nframes = in_frames;
	frame = malloc(fsize);

	fd = open(dev, O_RDWR | O_NONBLOCK | O_CLOEXEC);
	if (fd < 0)
		die("open %s: %s", dev, strerror(errno));
	xioctl(fd, VIDIOC_QUERYCAP, &cap);
	if (xioctl(fd, VIDIOC_ENUM_FMT, &fd_cap))
		die("ENUM_FMT CAPTURE: %s", strerror(errno));
	codec = fd_cap.pixelformat;
	printf("encoder %s card '%s' bus %s codec %s, input %s %ux%u, %u frames, mode %s\n", cap.driver,
	       cap.card, cap.bus_info, fcc(codec), in_path, W, H, nframes, mode);

	{
		struct v4l2_event_subscription sub = { .type = V4L2_EVENT_EOS };

		if (xioctl(fd, VIDIOC_SUBSCRIBE_EVENT, &sub))
			printf("SUBSCRIBE EOS: %s\n", strerror(errno));
		else
			printf("SUBSCRIBE EOS: ok\n");
	}
	/* CAPTURE (bitstream) first, as the stateful encoder interface asks */
	fc.fmt.pix_mp.pixelformat = codec;
	fc.fmt.pix_mp.width = W;
	fc.fmt.pix_mp.height = H;
	fc.fmt.pix_mp.num_planes = 1;
	fc.fmt.pix_mp.plane_fmt[0].sizeimage = W * H > (1 << 20) ? W * H : 1 << 20;
	if (no_cap_fmt) {
		if (xioctl(fd, VIDIOC_G_FMT, &fc))
			die("G_FMT CAPTURE: %s", strerror(errno));
		printf("CAPTURE: no S_FMT (-X), default format\n");
	} else if (xioctl(fd, VIDIOC_S_FMT, &fc))
		die("S_FMT CAPTURE: %s", strerror(errno));
	printf("CAPTURE %s %ux%u sizeimage %u\n", fcc(fc.fmt.pix_mp.pixelformat), fc.fmt.pix_mp.width,
	       fc.fmt.pix_mp.height, fc.fmt.pix_mp.plane_fmt[0].sizeimage);

	fo.fmt.pix_mp.pixelformat = yuv420m ? V4L2_PIX_FMT_YUV420M : V4L2_PIX_FMT_NV12M;
	fo.fmt.pix_mp.width = W;
	fo.fmt.pix_mp.height = H;
	fo.fmt.pix_mp.num_planes = np;
	fo.fmt.pix_mp.plane_fmt[0].bytesperline = req_bpl;
	fo.fmt.pix_mp.plane_fmt[1].bytesperline = yuv420m ? req_bpl / 2 : req_bpl;
	fo.fmt.pix_mp.plane_fmt[2].bytesperline = yuv420m ? req_bpl / 2 : 0;
	if (xioctl(fd, VIDIOC_S_FMT, &fo))
		die("S_FMT OUTPUT %s: %s", yuv420m ? "YM12" : "NM12", strerror(errno));
	if (fo.fmt.pix_mp.num_planes != np)
		die("OUTPUT: %u planes", fo.fmt.pix_mp.num_planes);
	coded_w = fo.fmt.pix_mp.width;
	coded_h = fo.fmt.pix_mp.height;
	for (i = 0; i < np; i++) {
		bpl[i] = fo.fmt.pix_mp.plane_fmt[i].bytesperline;
		simg[i] = fo.fmt.pix_mp.plane_fmt[i].sizeimage;
	}
	printf("OUTPUT %s coded %ux%u planes %u bpl %u/%u/%u sizeimage %u/%u/%u\n",
	       fcc(fo.fmt.pix_mp.pixelformat), coded_w, coded_h, fo.fmt.pix_mp.num_planes, bpl[0], bpl[1],
	       bpl[2], simg[0], simg[1], simg[2]);
	sel.r = (struct v4l2_rect){ 0, 0, W, H };
	if (xioctl(fd, VIDIOC_S_SELECTION, &sel))
		printf("S_SELECTION CROP: %s\n", strerror(errno));
	else
		printf("OUTPUT crop %ux%u\n", sel.r.width, sel.r.height);

	parm.parm.output.timeperframe.numerator = 1;
	parm.parm.output.timeperframe.denominator = fps;
	if (xioctl(fd, VIDIOC_S_PARM, &parm))
		printf("S_PARM: %s\n", strerror(errno));
	ctrl(fd, V4L2_CID_MPEG_VIDEO_BITRATE, bitrate, "bitrate");
	ctrl(fd, V4L2_CID_MPEG_VIDEO_GOP_SIZE, gop, "gop_size");
	ctrl(fd, V4L2_CID_MPEG_VIDEO_FRAME_RC_ENABLE, 1, "frame_rc");
	if (codec == V4L2_PIX_FMT_H264) {
		ctrl(fd, V4L2_CID_MPEG_VIDEO_H264_I_PERIOD, gop, "h264_i_period");
		ctrl(fd, V4L2_CID_MPEG_VIDEO_H264_PROFILE, profile, "h264_profile");
		if (level >= 0)
			ctrl(fd, V4L2_CID_MPEG_VIDEO_H264_LEVEL, level, "h264_level");
		ctrl(fd, V4L2_CID_MPEG_VIDEO_HEADER_MODE, V4L2_MPEG_VIDEO_HEADER_MODE_SEPARATE, "header_mode");
	}

	/* CAPTURE buffers */
	rb = (struct v4l2_requestbuffers){ .count = NCAP, .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
					   .memory = V4L2_MEMORY_MMAP };
	if (xioctl(fd, VIDIOC_REQBUFS, &rb) || rb.count < NCAP)
		die("REQBUFS CAPTURE: %s (%u)", strerror(errno), rb.count);
	for (i = 0; i < NCAP; i++) {
		struct v4l2_plane pl = { 0 };
		struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_MMAP,
					  .index = i, .length = 1, .m.planes = &pl };

		if (xioctl(fd, VIDIOC_QUERYBUF, &vb))
			die("QUERYBUF CAPTURE: %s", strerror(errno));

		cp[i] = mmap(NULL, pl.length, PROT_READ, MAP_SHARED, fd, pl.m.mem_offset);
		if (cp[i] == MAP_FAILED)
			die("mmap CAPTURE: %s", strerror(errno));
	}

	/* OUTPUT buffers */
	rb = (struct v4l2_requestbuffers){ .count = NOUT, .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
					   .memory = memory };
	if (xioctl(fd, VIDIOC_REQBUFS, &rb) || rb.count < NOUT)
		die("REQBUFS OUTPUT: %s (%u)", strerror(errno), rb.count);
	if (dmabuf) {
		heap = open("/dev/dma_heap/system", O_RDONLY | O_CLOEXEC);
		if (heap < 0)
			die("open /dev/dma_heap/system: %s", strerror(errno));
	}
	for (i = 0; i < NOUT; i++) {
		if (!dmabuf) {
			struct v4l2_plane pl[3] = { 0 };
			struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE,
						  .memory = V4L2_MEMORY_MMAP, .index = i, .length = np,
						  .m.planes = pl };

			if (xioctl(fd, VIDIOC_QUERYBUF, &vb))
				die("QUERYBUF OUTPUT: %s", strerror(errno));
			for (j = 0; j < np; j++) {
				ob[i].len[j] = ob[i].maplen[j] = pl[j].length;
				ob[i].map[j] = ob[i].p[j] = mmap(NULL, pl[j].length, PROT_READ | PROT_WRITE,
								 MAP_SHARED, fd, pl[j].m.mem_offset);
				if (ob[i].p[j] == MAP_FAILED)
					die("mmap OUTPUT: %s", strerror(errno));
				ob[i].fd[j] = -1;
			}
		} else if (gbm) {
			/* minigbm generic NV12: CbCr at stride * height, ALIGN(3h/2, 64) rows */
			size_t uvoff = (size_t)bpl[0] * H;
			size_t total = (size_t)bpl[0] * ((H * 3 / 2 + 63) & ~63u) + extra_bytes;
			size_t alloc = (total + 4095) & ~4095ul;

			ob[i].fd[0] = ob[i].fd[1] = heap_alloc(heap, alloc);
			ob[i].map[0] = mmap(NULL, alloc, PROT_READ | PROT_WRITE, MAP_SHARED, ob[i].fd[0], 0);
			if (ob[i].map[0] == MAP_FAILED)
				die("mmap dmabuf: %s", strerror(errno));
			ob[i].maplen[0] = alloc;
			ob[i].p[0] = ob[i].map[0];
			ob[i].p[1] = (uint8_t *)ob[i].map[0] + uvoff;
			ob[i].off[1] = uvoff;
			if (codec2_len) {
				ob[i].len[0] = simg[0];
				ob[i].len[1] = simg[1] + uvoff;
			} else {
				ob[i].len[0] = ob[i].len[1] = alloc;
			}
			if (!i)
				printf("dmabuf1g: one %zu-byte dma-heap buffer (minigbm %zu + %u), stride %u, "
				       "chroma data_offset %zu, plane lengths %zu/%zu (%s)\n", alloc, total - extra_bytes,
				       extra_bytes, bpl[0], uvoff, ob[i].len[0], ob[i].len[1],
				       codec2_len ? "codec2" : "exact");
		} else if (dmabuf1) {
			size_t uvoff = (size_t)bpl[0] * coded_h, total = uvoff + simg[1];

			total = (total + 4095) & ~4095ul;
			ob[i].fd[0] = ob[i].fd[1] = heap_alloc(heap, total);
			ob[i].map[0] = mmap(NULL, total, PROT_READ | PROT_WRITE, MAP_SHARED, ob[i].fd[0], 0);
			if (ob[i].map[0] == MAP_FAILED)
				die("mmap dmabuf: %s", strerror(errno));
			ob[i].maplen[0] = total;
			ob[i].p[0] = ob[i].map[0];
			ob[i].p[1] = (uint8_t *)ob[i].map[0] + uvoff;
			ob[i].len[0] = ob[i].len[1] = total;
			ob[i].off[1] = uvoff;
			if (!i)
				printf("dmabuf1: one %zu-byte dma-heap buffer per frame, chroma data_offset %zu\n",
				       total, uvoff);
		} else {
			for (j = 0; j < 2; j++) {
				size_t len = (simg[j] + 4095) & ~4095ul;

				ob[i].fd[j] = heap_alloc(heap, len);
				ob[i].map[j] = ob[i].p[j] = mmap(NULL, len, PROT_READ | PROT_WRITE, MAP_SHARED,
								 ob[i].fd[j], 0);
				if (ob[i].p[j] == MAP_FAILED)
					die("mmap dmabuf: %s", strerror(errno));
				ob[i].len[j] = ob[i].maplen[j] = len;
			}
		}
	}

	out = fopen(out_path, "wb");
	if (!out)
		die("open %s", out_path);
	if (codec == V4L2_PIX_FMT_VP8) {
		memcpy(ivf, "DKIF", 4);
		put16(ivf + 6, 32);
		memcpy(ivf + 8, "VP80", 4);
		put16(ivf + 12, W);
		put16(ivf + 14, H);
		put32(ivf + 16, fps);
		put32(ivf + 20, 1);
		fwrite(ivf, 1, 32, out);
	}

	i = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	if (xioctl(fd, VIDIOC_STREAMON, &i))
		die("STREAMON OUTPUT: %s", strerror(errno));
	i = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	if (xioctl(fd, VIDIOC_STREAMON, &i))
		die("STREAMON CAPTURE: %s", strerror(errno));
	for (i = 0; i < NCAP; i++) {
		struct v4l2_plane pl = { 0 };
		struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE, .memory = V4L2_MEMORY_MMAP,
					  .index = i, .length = 1, .m.planes = &pl };

		if (xioctl(fd, VIDIOC_QBUF, &vb))
			die("QBUF CAPTURE: %s", strerror(errno));
	}

	getrusage(RUSAGE_SELF, &ru0);
	t0 = last_progress = now();
	while (!done) {
		struct pollfd p = { .fd = fd, .events = POLLIN | POLLOUT };

		limit = restart_at && !restarted ? restart_at : nframes;
		/* feed free OUTPUT buffers */
		for (i = 0; i < NOUT && queued < limit; i++) {
			struct v4l2_plane pl[3] = { 0 };
			struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = memory,
						  .index = i, .length = np, .m.planes = pl };
			unsigned r;

			if (ob[i].busy)
				continue;
			if (fread(frame, 1, fsize, in) != fsize)
				die("short read at frame %u", queued);
			sync_dmabuf(ob[i].fd[0], DMA_BUF_SYNC_START);
			if (!dmabuf1)
				sync_dmabuf(ob[i].fd[1], DMA_BUF_SYNC_START);
			/* copy the visible frame, replicate the last row/column into the coded padding */
			for (r = 0; r < (gbm ? H : coded_h); r++) {
				uint8_t *d = (uint8_t *)ob[i].p[0] + (size_t)r * bpl[0];

				memcpy(d, frame + (size_t)(r < H ? r : H - 1) * W, W);
				memset(d + W, d[W - 1], coded_w - W);
				memset(d + coded_w, 0x5a, bpl[0] - coded_w);
			}
			for (r = 0; !yuv420m && r < (gbm ? H : coded_h) / 2; r++) {
				uint8_t *d = (uint8_t *)ob[i].p[1] + (size_t)r * bpl[1];
				const uint8_t *s = frame + (size_t)W * H + (size_t)(r < H / 2 ? r : H / 2 - 1) * W;

				memcpy(d, s, W);
				for (j = W; j + 1 < coded_w; j += 2) {
					d[j] = s[W - 2];
					d[j + 1] = s[W - 1];
				}
				memset(d + coded_w, 0x5a, bpl[1] - coded_w);
			}
			/* YUV420M: U and V from the interleaved NV12 chroma */
			for (r = 0; yuv420m && r < coded_h / 2; r++) {
				const uint8_t *s = frame + (size_t)W * H + (size_t)(r < H / 2 ? r : H / 2 - 1) * W;
				unsigned c;

				for (c = 1; c <= 2; c++) {
					uint8_t *d = (uint8_t *)ob[i].p[c] + (size_t)r * bpl[c];

					for (j = 0; j < coded_w / 2; j++)
						d[j] = s[2 * (j < W / 2 ? j : W / 2 - 1) + c - 1];
					memset(d + coded_w / 2, 0x5a, bpl[c] - coded_w / 2);
				}
			}
			sync_dmabuf(ob[i].fd[0], DMA_BUF_SYNC_END);
			if (!dmabuf1)
				sync_dmabuf(ob[i].fd[1], DMA_BUF_SYNC_END);
			for (j = 0; j < np; j++) {
				pl[j].length = ob[i].len[j];
				pl[j].data_offset = ob[i].off[j];
				pl[j].bytesused = ob[i].off[j] + (dmabuf1 && !j ? ob[i].off[1] : simg[j]);
				if (yuv420m && pl[j].bytesused > ob[i].len[j])
					pl[j].bytesused = ob[i].len[j];
				if (gbm) /* as v4l2_codec2: offset + coded plane area */
					pl[j].bytesused = ob[i].off[j] + coded_w * (j ? coded_h / 2 : coded_h);
				if (pl[j].bytesused > pl[j].length)
					pl[j].bytesused = pl[j].length;
				if (dmabuf)
					pl[j].m.fd = ob[i].fd[j];
			}
			vb.timestamp.tv_usec = queued;
			if (xioctl(fd, VIDIOC_QBUF, &vb))
				die("QBUF OUTPUT frame %u: %s", queued, strerror(errno));
			ob[i].busy = true;
			queued++;
			if (drain_k >= 0 && phase == 0 && queued == drain_k + 1) {
				struct v4l2_encoder_cmd c = { .cmd = V4L2_ENC_CMD_STOP };

				if (xioctl(fd, VIDIOC_ENCODER_CMD, &c))
					die("ENCODER_CMD STOP (drain test): %s", strerror(errno));
				phase = 1;
				printf("DRAIN: STOP after frame %ld, queuing on\n", drain_k);
			}
		}
		if (phase == 2 && now() - t_stopped > 0.5) {
			if (!drain_restart) {
				printf("DRAIN: tearing down, %u frames queued\n", queued);
				break;
			} else {
				struct v4l2_encoder_cmd c = { .cmd = V4L2_ENC_CMD_START };

				if (xioctl(fd, VIDIOC_ENCODER_CMD, &c))
					die("ENCODER_CMD START: %s", strerror(errno));
				phase = 3;
				printf("DRAIN: START\n");
				last_progress = now();
			}
		}
		if (queued == limit && !stop_sent && phase != 1 && phase != 2) {
			struct v4l2_encoder_cmd c = { .cmd = V4L2_ENC_CMD_STOP };

			if (xioctl(fd, VIDIOC_ENCODER_CMD, &c))
				die("ENCODER_CMD STOP: %s", strerror(errno));
			stop_sent = true;
		}
		p.events |= POLLPRI;
		poll(&p, 1, 100);
		for (;;) {
			struct v4l2_event ev;

			if (xioctl(fd, VIDIOC_DQEVENT, &ev))
				break;
			if (ev.type == V4L2_EVENT_EOS) {
				eos_events++;
				if (last_seen)
					eos_after_last++;
				printf("EVENT eos (after LAST: %s)\n", last_seen ? "yes" : "no");
			}
		}
		for (;;) { /* finished inputs */
			struct v4l2_plane pl[3] = { 0 };
			struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE, .memory = memory,
						  .length = np, .m.planes = pl };

			if (xioctl(fd, VIDIOC_DQBUF, &vb))
				break;
			ob[vb.index].busy = false;
			if (phase == 2 && vb.timestamp.tv_usec > drain_k) {
				out_while_stopped++;
				printf("DRAIN: OUTPUT frame %ld (queued after STOP) returned while stopped\n",
				       (long)vb.timestamp.tv_usec);
			}
			if (vb.flags & V4L2_BUF_FLAG_ERROR) {
				errors++;
				printf("OUTPUT error frame %ld\n", (long)vb.timestamp.tv_usec);
			}
		}
		for (;;) { /* bitstream */
			struct v4l2_plane pl = { 0 };
			struct v4l2_buffer vb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
						  .memory = V4L2_MEMORY_MMAP, .length = 1, .m.planes = &pl };
			size_t n;

			if (xioctl(fd, VIDIOC_DQBUF, &vb)) {
				if (errno == EPIPE && phase != 2)
					done = true;
				break;
			}
			n = pl.bytesused - pl.data_offset;
			if (vb.flags & V4L2_BUF_FLAG_ERROR)
				errors++;
			if (n) {
				uint8_t hdr[12];

				if (!t_first)
					t_first = now();
				t_last = now();
				if (codec == V4L2_PIX_FMT_VP8) {
					put32(hdr, n);
					put32(hdr + 4, out_frames);
					put32(hdr + 8, 0);
					fwrite(hdr, 1, 12, out);
				}
				fwrite((uint8_t *)cp[vb.index] + pl.data_offset, 1, n, out);
				total_bytes += n;
				if (vb.flags & V4L2_BUF_FLAG_KEYFRAME)
					keyframes++;
				printf("out %3u ts %-4ld %7zu bytes flags 0x%05x%s\n", out_frames,
				       (long)vb.timestamp.tv_usec, n, vb.flags,
				       vb.flags & V4L2_BUF_FLAG_KEYFRAME ? " key" : "");
				out_frames++;
			}
			if (vb.flags & V4L2_BUF_FLAG_LAST) {
				last_seen++;
				if (phase == 2) {
					extra_last++;
					printf("DRAIN: a second LAST buffer while stopped\n");
				}
				if (phase == 1) {
					struct v4l2_encoder_cmd c = { .cmd = V4L2_ENC_CMD_STOP };

					phase = 2;
					t_stopped = now();
					printf("DRAIN: LAST after %u frames out (%u queued)\n", out_frames, queued);
					/* a STOP while stopped must do nothing */
					if (xioctl(fd, VIDIOC_ENCODER_CMD, &c)) {
						stop2_rc = errno;
						printf("DRAIN: second STOP: %s\n", strerror(errno));
					}
					if (xioctl(fd, VIDIOC_QBUF, &vb))
						die("QBUF CAPTURE: %s", strerror(errno));
					last_progress = now();
					break;
				}
				if (restart_at && !restarted) {
					unsigned t;

					/* restart: both queues off and on again, no S_FMT */
					t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
					xioctl(fd, VIDIOC_STREAMOFF, &t);
					t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
					xioctl(fd, VIDIOC_STREAMOFF, &t);
					for (t = 0; t < NOUT; t++)
						ob[t].busy = false;
					t = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
					if (xioctl(fd, VIDIOC_STREAMON, &t))
						die("restart: STREAMON OUTPUT: %s", strerror(errno));
					t = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
					if (xioctl(fd, VIDIOC_STREAMON, &t))
						die("restart: STREAMON CAPTURE: %s", strerror(errno));
					for (t = 0; t < NCAP; t++) {
						struct v4l2_plane cpl = { 0 };
						struct v4l2_buffer cvb = { .type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE,
									   .memory = V4L2_MEMORY_MMAP, .index = t,
									   .length = 1, .m.planes = &cpl };

						if (xioctl(fd, VIDIOC_QBUF, &cvb))
							die("restart: QBUF CAPTURE: %s", strerror(errno));
					}
					restarted = true;
					stop_sent = false;
					printf("RESTART after %u frames: STREAMOFF/STREAMON both queues\n", queued);
					last_progress = now();
					break;
				}
				done = true;
				break;
			}
			if (xioctl(fd, VIDIOC_QBUF, &vb))
				die("QBUF CAPTURE: %s", strerror(errno));
			last_progress = now();
		}
		if (phase == 2)
			last_progress = now();
		if (now() - last_progress > 5) {
			printf("STALL: queued %u out %u\n", queued, out_frames);
			errors++;
			break;
		}
	}
	getrusage(RUSAGE_SELF, &ru1);
	wall = now() - t0;
	cpu = ru1.ru_utime.tv_sec - ru0.ru_utime.tv_sec + ru1.ru_stime.tv_sec - ru0.ru_stime.tv_sec +
	      (ru1.ru_utime.tv_usec - ru0.ru_utime.tv_usec + ru1.ru_stime.tv_usec - ru0.ru_stime.tv_usec) / 1e6;
	if (codec == V4L2_PIX_FMT_VP8) {
		put32(ivf + 24, out_frames);
		fseek(out, 0, SEEK_SET);
		fwrite(ivf, 1, 32, out);
	}
	fclose(out);
	i = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	xioctl(fd, VIDIOC_STREAMOFF, &i);
	i = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	xioctl(fd, VIDIOC_STREAMOFF, &i);
	printf("RESULT codec=%s size=%ux%u coded=%ux%u mode=%s in=%u out=%u key=%u errors=%u bytes=%llu "
	       "kbps=%.0f wall=%.3f fps=%.1f fps_steady=%.1f cpu_self=%.1f%% (includes the NV12 copy)\n",
	       fcc(codec), W, H, coded_w, coded_h, mode, queued, out_frames, keyframes, errors,
	       (unsigned long long)total_bytes, out_frames ? total_bytes * 8.0 * fps / out_frames / 1000 : 0,
	       wall, out_frames / wall, out_frames > 1 ? (out_frames - 1) / (t_last - t_first) : 0,
	       100 * cpu / wall);
	/* a late EOS event */
	for (;;) {
		struct v4l2_event ev;

		if (xioctl(fd, VIDIOC_DQEVENT, &ev))
			break;
		if (ev.type == V4L2_EVENT_EOS) {
			eos_events++;
			eos_after_last++;
		}
	}
	printf("RESULT2 eos=%u eos_after_last=%u restart=%u bpl=%u/%u", eos_events, eos_after_last,
	       restart_at, bpl[0], bpl[1]);
	if (yuv420m)
		printf("/%u fmt=yuv420m", bpl[2]);
	if (drain_k >= 0)
		printf(" drain_at=%ld phase=%u out_while_stopped=%u extra_last=%u stop2_errno=%u restart=%d",
		       drain_k, phase, out_while_stopped, extra_last, stop2_rc, drain_restart);
	printf("\n");
	if (!errors && drain_k >= 0 &&
	    (phase < 2 || out_while_stopped || extra_last || stop2_rc ||
	     (drain_restart && (out_frames < queued || eos_events != 2))))
		return 4;
	return errors ? 2 : 0;
}
