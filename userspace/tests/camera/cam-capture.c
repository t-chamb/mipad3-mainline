// SPDX-License-Identifier: GPL-2.0
/*
 * Minimal bring-up capture for the Mi Pad 3 camera chain:
 *   sensor -> mtk-seninf (sink CSIn, source muxN) -> mtk-camsvX-sd -> mtk-camsvX
 * Sets the same SGRBG10 size on every pad, captures frames, writes the last
 * one as raw 16-bit samples and prints per-frame statistics.
 *
 * usage: cam-capture [-c 0|1] [-w W] [-h H] [-n frames] [-o file] [-t timeout_s] [-p]
 *   -p: feed the capture unit from the seninf test model instead of the sensor
 *   -k: packed RAW10 (the packer's own layout) instead of 16-bit samples
 *   -s N: sensor test pattern menu index; -e N: exposure (lines); -g N: analogue gain
 *   -c 0: rear S5K3L8 on camsv0 (default), -c 1: front S5K5E8 on camsv1
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>
#include <linux/media-bus-format.h>
#include <linux/v4l2-subdev.h>
#include <linux/videodev2.h>

#define NBUF 4

static int find_node(const char *prefix, const char *name, char *path, size_t len)
{
	DIR *d = opendir("/sys/class/video4linux");
	struct dirent *e;
	int found = -1;

	if (!d)
		return -1;
	while ((e = readdir(d))) {
		char p[512], buf[64] = "";
		int fd;
		ssize_t n;

		if (strncmp(e->d_name, prefix, strlen(prefix)))
			continue;
		snprintf(p, sizeof(p), "/sys/class/video4linux/%s/name", e->d_name);
		fd = open(p, O_RDONLY);
		if (fd < 0)
			continue;
		n = read(fd, buf, sizeof(buf) - 1);
		close(fd);
		if (n <= 0)
			continue;
		buf[n] = 0;
		if (buf[n - 1] == '\n')
			buf[n - 1] = 0;
		/* sensor subdev names are "s5k3l8 3-002d": match the prefix */
		if (!strncmp(buf, name, strlen(name)) &&
		    (buf[strlen(name)] == 0 || buf[strlen(name)] == ' ')) {
			snprintf(path, len, "/dev/%s", e->d_name);
			found = 0;
			break;
		}
	}
	closedir(d);
	return found;
}

static int set_pad(const char *what, int fd, unsigned int pad, unsigned int w,
		   unsigned int h, unsigned int code)
{
	struct v4l2_subdev_format f = { .which = V4L2_SUBDEV_FORMAT_ACTIVE, .pad = pad };

	f.format.width = w;
	f.format.height = h;
	f.format.code = code;
	f.format.field = V4L2_FIELD_NONE;
	if (ioctl(fd, VIDIOC_SUBDEV_S_FMT, &f) < 0) {
		fprintf(stderr, "%s pad %u S_FMT: %s\n", what, pad, strerror(errno));
		return -1;
	}
	printf("%s pad %u: %ux%u code 0x%04x\n", what, pad, f.format.width,
	       f.format.height, f.format.code);
	if (f.format.width != w || f.format.height != h || f.format.code != code) {
		fprintf(stderr, "%s pad %u: driver changed the format\n", what, pad);
		return -1;
	}
	return 0;
}

static double now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec + ts.tv_nsec / 1e9;
}

int main(int argc, char **argv)
{
	unsigned int cam = 0, w = 2048, h = 1536, frames = 10, timeout = 3, pattern = 0, packed = 0;
	int spat = -1, expo = -1, gain = -1;
	unsigned int code = MEDIA_BUS_FMT_SGRBG10_1X10;
	const char *out = "/data/local/tmp/cam/frame.raw";
	char sensor_p[64], seninf_p[64], sv_sd_p[64], video_p[64], name[32];
	int sensor, seninf, svsd, vid, opt, ret = 1;
	void *map[NBUF];
	size_t maplen[NBUF];
	struct v4l2_format fmt;
	struct v4l2_requestbuffers rb;
	enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	unsigned int i, got = 0;
	double t0, tprev = 0;

	while ((opt = getopt(argc, argv, "c:w:h:n:o:t:pks:e:g:")) != -1) {
		switch (opt) {
		case 'c': cam = atoi(optarg); break;
		case 'w': w = atoi(optarg); break;
		case 'h': h = atoi(optarg); break;
		case 'n': frames = atoi(optarg); break;
		case 'o': out = optarg; break;
		case 't': timeout = atoi(optarg); break;
		case 'p': pattern = 1; break;
		case 'k': packed = 1; break;
		case 's': spat = atoi(optarg); break;
		case 'e': expo = atoi(optarg); break;
		case 'g': gain = atoi(optarg); break;
		default:
			fprintf(stderr, "usage: %s [-c 0|1] [-w W] [-h H] [-n N] [-o file] [-t s]\n", argv[0]);
			return 2;
		}
	}

	if (find_node("v4l-subdev", cam ? "s5k5e8" : "s5k3l8", sensor_p, sizeof(sensor_p)) ||
	    find_node("v4l-subdev", "mtk-seninf", seninf_p, sizeof(seninf_p))) {
		fprintf(stderr, "sensor or seninf subdev not found\n");
		return 1;
	}
	snprintf(name, sizeof(name), "mtk-camsv%u-sd", cam);
	if (find_node("v4l-subdev", name, sv_sd_p, sizeof(sv_sd_p))) {
		fprintf(stderr, "%s not found\n", name);
		return 1;
	}
	snprintf(name, sizeof(name), "mtk-camsv%u", cam);
	if (find_node("video", name, video_p, sizeof(video_p))) {
		fprintf(stderr, "%s video node not found\n", name);
		return 1;
	}
	printf("sensor %s seninf %s camsv-sd %s video %s\n", sensor_p, seninf_p, sv_sd_p, video_p);

	sensor = open(sensor_p, O_RDWR);
	seninf = open(seninf_p, O_RDWR);
	svsd = open(sv_sd_p, O_RDWR);
	vid = open(video_p, O_RDWR | O_NONBLOCK);
	if (sensor < 0 || seninf < 0 || svsd < 0 || vid < 0) {
		perror("open");
		return 1;
	}

	/* seninf pads: 0..2 CSI sinks, 3..6 mux1..mux4; camsv0 <- mux3, camsv1 <- mux4 */
	if (set_pad("sensor", sensor, 0, w, h, code) ||
	    set_pad("seninf", seninf, cam, w, h, code) ||
	    set_pad("camsv-sd", svsd, 0, w, h, code))
		return 1;

	{
		struct v4l2_control c = { .id = V4L2_CID_TEST_PATTERN, .value = pattern };

		if (ioctl(seninf, VIDIOC_S_CTRL, &c) < 0) {
			perror("seninf test pattern");
			if (pattern)
				return 1;
		} else {
			printf("seninf test pattern %u\n", pattern);
		}
	}

	{
		struct { unsigned int id; int val; const char *name; } sc[] = {
			{ V4L2_CID_TEST_PATTERN, spat, "sensor test pattern" },
			{ V4L2_CID_EXPOSURE, expo, "exposure" },
			{ V4L2_CID_ANALOGUE_GAIN, gain, "analogue gain" },
		};
		unsigned int k;

		for (k = 0; k < sizeof(sc) / sizeof(sc[0]); k++) {
			struct v4l2_control c = { .id = sc[k].id, .value = sc[k].val };

			if (sc[k].val < 0)
				continue;
			if (ioctl(sensor, VIDIOC_S_CTRL, &c) < 0) {
				fprintf(stderr, "%s %d: %s\n", sc[k].name, sc[k].val, strerror(errno));
				return 1;
			}
			printf("%s %d\n", sc[k].name, c.value);
		}
	}

	memset(&fmt, 0, sizeof(fmt));
	fmt.type = type;
	fmt.fmt.pix_mp.width = w;
	fmt.fmt.pix_mp.height = h;
	fmt.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_SGRBG14;
	fmt.fmt.pix_mp.field = V4L2_FIELD_NONE;
	fmt.fmt.pix_mp.num_planes = 1;
	if (ioctl(vid, VIDIOC_S_FMT, &fmt) < 0) {
		perror("VIDIOC_S_FMT");
		return 1;
	}
	printf("video: %ux%u bpl %u size %u\n", fmt.fmt.pix_mp.width, fmt.fmt.pix_mp.height,
	       fmt.fmt.pix_mp.plane_fmt[0].bytesperline, fmt.fmt.pix_mp.plane_fmt[0].sizeimage);

	memset(&rb, 0, sizeof(rb));
	rb.count = NBUF;
	rb.type = type;
	rb.memory = V4L2_MEMORY_MMAP;
	if (ioctl(vid, VIDIOC_REQBUFS, &rb) < 0 || rb.count < 2) {
		perror("VIDIOC_REQBUFS");
		return 1;
	}
	for (i = 0; i < rb.count; i++) {
		struct v4l2_plane pl = { 0 };
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP, .index = i,
					 .m.planes = &pl, .length = 1 };

		if (ioctl(vid, VIDIOC_QUERYBUF, &b) < 0) {
			perror("VIDIOC_QUERYBUF");
			return 1;
		}
		maplen[i] = pl.length;
		map[i] = mmap(NULL, pl.length, PROT_READ | PROT_WRITE, MAP_SHARED, vid,
			      pl.m.mem_offset);
		if (map[i] == MAP_FAILED) {
			perror("mmap");
			return 1;
		}
		/* poison so an untouched buffer is obvious */
		memset(map[i], 0xa5, pl.length);
		if (ioctl(vid, VIDIOC_QBUF, &b) < 0) {
			perror("VIDIOC_QBUF");
			return 1;
		}
	}

	if (ioctl(vid, VIDIOC_STREAMON, &type) < 0) {
		perror("VIDIOC_STREAMON");
		goto unmap;
	}
	printf("streaming\n");
	t0 = now();

	while (got < frames) {
		struct pollfd p = { .fd = vid, .events = POLLIN };
		struct v4l2_plane pl = { 0 };
		struct v4l2_buffer b = { .type = type, .memory = V4L2_MEMORY_MMAP,
					 .m.planes = &pl, .length = 1 };
		uint16_t *px;
		uint64_t sum = 0;
		unsigned int poison = 0, maxv = 0, n, k;
		double t;

		if (poll(&p, 1, timeout * 1000) <= 0) {
			fprintf(stderr, "timeout after %u frames\n", got);
			break;
		}
		if (ioctl(vid, VIDIOC_DQBUF, &b) < 0) {
			perror("VIDIOC_DQBUF");
			break;
		}
		t = now();
		px = map[b.index];
		n = pl.bytesused / 2;
		for (k = 0; k < n; k += 97) {
			if (px[k] == 0xa5a5)
				poison++;
			sum += px[k];
			if (px[k] > maxv)
				maxv = px[k];
		}
		printf("frame %u seq %u idx %u bytes %u flags 0x%x dt %.1f ms mean %.1f max %u poison %u/%u%s\n",
		       got, b.sequence, b.index, pl.bytesused, b.flags,
		       tprev ? (t - tprev) * 1000 : (t - t0) * 1000,
		       n ? (double)sum / ((n + 96) / 97) : 0, maxv, poison, (n + 96) / 97,
		       (b.flags & V4L2_BUF_FLAG_ERROR) ? " ERROR" : "");
		tprev = t;
		got++;
		if (got == frames) {
			FILE *f = fopen(out, "wb");

			if (f) {
				fwrite(px, 1, pl.bytesused, f);
				fclose(f);
				printf("wrote %s\n", out);
			}
		}
		if (got < frames && ioctl(vid, VIDIOC_QBUF, &b) < 0) {
			perror("VIDIOC_QBUF");
			break;
		}
	}

	if (ioctl(vid, VIDIOC_STREAMOFF, &type) < 0)
		perror("VIDIOC_STREAMOFF");

	/* How much of each buffer the DMA wrote: the first and last non-poison bytes */
	for (i = 0; i < rb.count; i++) {
		const uint8_t *b = map[i];
		size_t first = maplen[i], last = 0, k, touched = 0;

		for (k = 0; k < maplen[i]; k++) {
			if (b[k] != 0xa5) {
				touched++;
				if (first == maplen[i])
					first = k;
				last = k;
			}
		}
		if (touched)
			printf("buffer %u: %zu of %zu bytes written, first at %zu (line %zu), last at %zu (line %zu)\n",
			       i, touched, maplen[i], first, first / fmt.fmt.pix_mp.plane_fmt[0].bytesperline,
			       last, last / fmt.fmt.pix_mp.plane_fmt[0].bytesperline);
		else
			printf("buffer %u: untouched\n", i);
	}
	ret = got == frames ? 0 : 1;
unmap:
	for (i = 0; i < rb.count; i++)
		munmap(map[i], maplen[i]);
	return ret;
}
