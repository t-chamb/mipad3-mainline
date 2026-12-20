/*
 * c2dec: decode a media file through the Android framework (NDK MediaExtractor +
 * MediaCodec, i.e. CCodec and the Codec2 HAL) and print one MD5 per output frame,
 * computed like "ffmpeg -f framemd5 -pix_fmt yuv420p" (visible Y, then U, then V,
 * tightly packed), plus timing and CPU accounting of the codec service.
 *
 * Output to ByteBuffers (default) or to a Surface (an AImageReader, -i), whose
 * images are read back on the CPU. Flows for the decoder tests:
 * seek with flush (-S), start in the middle of a GOP (-k),
 * a corrupt first frame (-C), EOS after N inputs (-E), holding every output for a
 * while (-H), paced playback (-r), looping for a duration (-l).
 *
 * Lines on stdout:
 *   F <n> <pts_us> <md5>     one per output frame (n counts from 0)
 *   S <n> <target_us>        a seek (flush) before output n
 *   I key=value ...          information (codec name, formats)
 *   R key=value ...          result summary, last line
 */
#include <errno.h>
#include <stdbool.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <dirent.h>
#include <dlfcn.h>

#include <media/NdkImage.h>
#include <media/NdkImageReader.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaExtractor.h>
#include <media/NdkMediaFormat.h>
#include <android/native_window.h>

#include "md5.h"

#define COLOR_FormatYUV420Flexible 0x7F420888

struct plane_info {
	uint32_t offset;
	int32_t col_inc;
	int32_t row_inc;
	uint32_t hsub;
	uint32_t vsub;
};
struct media_image2 {
	int32_t type;
	uint32_t num_planes;
	uint32_t width;
	uint32_t height;
	uint32_t bit_depth;
	uint32_t bit_depth_allocated;
	struct plane_info plane[4];
};

static int64_t now_us(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static void sleep_us(int64_t us)
{
	if (us <= 0)
		return;
	struct timespec ts = { us / 1000000, (us % 1000000) * 1000 };
	nanosleep(&ts, NULL);
}

/* CPU ticks (utime + stime) of a process, -1 if gone */
static long long proc_ticks(int pid)
{
	char path[64], buf[1024];
	FILE *f;
	long long ut = 0, st = 0;

	if (pid <= 0)
		return -1;
	snprintf(path, sizeof(path), "/proc/%d/stat", pid);
	f = fopen(path, "r");
	if (!f)
		return -1;
	if (!fgets(buf, sizeof(buf), f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	char *p = strrchr(buf, ')');
	if (!p)
		return -1;
	/* fields after ')': state(3) ... utime(14) stime(15) */
	int field = 2;
	char *tok = strtok(p + 1, " ");
	while (tok) {
		field++;
		if (field == 14)
			ut = atoll(tok);
		else if (field == 15) {
			st = atoll(tok);
			break;
		}
		tok = strtok(NULL, " ");
	}
	return ut + st;
}

static int find_pid(const char *needle)
{
	DIR *d = opendir("/proc");
	struct dirent *e;
	int found = -1;

	if (!d)
		return -1;
	while ((e = readdir(d))) {
		char path[64], cmd[256];
		int pid = atoi(e->d_name);
		FILE *f;
		size_t n;

		if (pid <= 0)
			continue;
		snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
		f = fopen(path, "r");
		if (!f)
			continue;
		n = fread(cmd, 1, sizeof(cmd) - 1, f);
		fclose(f);
		cmd[n] = 0;
		if (n && strstr(cmd, needle)) {
			found = pid;
			break;
		}
	}
	closedir(d);
	return found;
}

static long proc_rss_kb(int pid)
{
	char path[64], line[256];
	FILE *f;
	long kb = -1;

	snprintf(path, sizeof(path), "/proc/%d/status", pid);
	f = fopen(path, "r");
	if (!f)
		return -1;
	while (fgets(line, sizeof(line), f))
		if (!strncmp(line, "VmRSS:", 6))
			kb = atol(line + 6);
	fclose(f);
	return kb;
}

struct opts {
	const char *file;
	const char *codec;
	int image;          /* output to an AImageReader */
	int max_frames;     /* stop after this many outputs */
	int seek_at;        /* seek before output n */
	int64_t seek_to;    /* us */
	int seek_at2;       /* second seek */
	int64_t seek_to2;
	int skip;           /* skip the first K samples */
	int corrupt;        /* 1: garbage after the first bytes of sample 0, 2: all garbage */
	int eos_after;      /* queue EOS after this many inputs (0 = at the end) */
	int hold_at;        /* after this many outputs, stop dequeuing output for hold_ms */
	int hold_ms;
	double fps;         /* pace the output (render at this rate), 0 = as fast as possible */
	int loop_s;         /* loop the file for this many seconds */
	int quiet;          /* no F lines */
	int timeout_s;      /* give up when nothing happens for this long */
	int max_images;
	int nomd5;
	int stats_s;        /* print a P line every stats_s seconds */
	int xflush_n;       /* flush (back to the start, -k applied again) after this many inputs */
	int xflush_count;   /* ... this many times */
	int64_t hold_seek;  /* at the end of the -H hold, seek here (us) and flush; -1 = no */
};

static int g_chroma_floor; /* -e: chroma planes w/2 x h/2 (what CCodec copies for odd sizes) */

static void md5_frame_buffer(const uint8_t *base, const struct media_image2 *mi, int cl, int ct,
			     int w, int h, char hex[33])
{
	struct md5 m;
	int p, y, x;

	md5_init(&m);
	for (p = 0; p < 3; p++) {
		const struct plane_info *pi = &mi->plane[p];
		int pw = p ? (w + !g_chroma_floor) / 2 : w, ph = p ? (h + !g_chroma_floor) / 2 : h;
		int px = p ? cl / 2 : cl, py = p ? ct / 2 : ct;
		uint8_t row[8192];

		for (y = 0; y < ph; y++) {
			const uint8_t *s = base + pi->offset + (int64_t)(py + y) * pi->row_inc +
					   (int64_t)px * pi->col_inc;
			if (pi->col_inc == 1) {
				md5_update(&m, s, pw);
			} else {
				for (x = 0; x < pw; x++)
					row[x] = s[(int64_t)x * pi->col_inc];
				md5_update(&m, row, pw);
			}
		}
	}
	md5_final(&m, hex);
}

static int md5_image(AImage *img, char hex[33], int *ow, int *oh)
{
	AImageCropRect r;
	int32_t fmt, n, p, y, x;
	struct md5 m;

	if (AImage_getFormat(img, &fmt) || AImage_getNumberOfPlanes(img, &n) || n < 3)
		return -1;
	if (AImage_getCropRect(img, &r))
		return -1;
	int w = r.right - r.left, h = r.bottom - r.top;
	*ow = w;
	*oh = h;
	md5_init(&m);
	for (p = 0; p < 3; p++) {
		uint8_t *d;
		int len, ps, rs;
		uint8_t row[8192];
		int pw = p ? (w + !g_chroma_floor) / 2 : w, ph = p ? (h + !g_chroma_floor) / 2 : h;
		int px = p ? r.left / 2 : r.left, py = p ? r.top / 2 : r.top;

		if (AImage_getPlaneData(img, p, &d, &len) || AImage_getPlanePixelStride(img, p, &ps) ||
		    AImage_getPlaneRowStride(img, p, &rs))
			return -1;
		for (y = 0; y < ph; y++) {
			const uint8_t *s = d + (int64_t)(py + y) * rs + (int64_t)px * ps;
			if (ps == 1) {
				md5_update(&m, s, pw);
			} else {
				for (x = 0; x < pw; x++)
					row[x] = s[(int64_t)x * ps];
				md5_update(&m, row, pw);
			}
		}
	}
	md5_final(&m, hex);
	return 0;
}

static void usage(void)
{
	fprintf(stderr,
		"usage: c2dec [-c codec] [-i] [-n frames] [-S n:us[,n:us]] [-k skip] [-C 1|2]\n"
		"             [-E inputs] [-H n:ms] [-r fps] [-l seconds] [-q] [-M] [-T timeout_s]\n"
		"             [-P stats_s] [-X inputs:count] [-Y us] FILE\n"
		"  -X n:c  right after queueing n inputs, seek to the start (then skip -k samples)\n"
		"          and flush, without waiting for output; c times\n"
		"  -Y us   at the end of the -H hold, seek to us and flush (outputs still held), then\n"
		"          decode to the end of the file (-E no longer applies)\n");
	exit(2);
}

int main(int argc, char **argv)
{
	struct opts o = { .timeout_s = 10, .max_images = 4, .seek_at = -1, .seek_at2 = -1,
			  .hold_at = -1, .hold_seek = -1 };
	int c;

	while ((c = getopt(argc, argv, "c:in:S:k:C:E:H:r:l:qMT:P:eX:Y:")) != -1) {
		switch (c) {
		case 'c': o.codec = optarg; break;
		case 'i': o.image = 1; break;
		case 'n': o.max_frames = atoi(optarg); break;
		case 'S': {
			long long a, b, a2, b2;
			int k = sscanf(optarg, "%lld:%lld,%lld:%lld", &a, &b, &a2, &b2);
			if (k < 2) usage();
			o.seek_at = a; o.seek_to = b;
			if (k == 4) { o.seek_at2 = a2; o.seek_to2 = b2; }
			break;
		}
		case 'k': o.skip = atoi(optarg); break;
		case 'C': o.corrupt = atoi(optarg); break;
		case 'E': o.eos_after = atoi(optarg); break;
		case 'H':
			if (sscanf(optarg, "%d:%d", &o.hold_at, &o.hold_ms) != 2) usage();
			break;
		case 'r': o.fps = atof(optarg); break;
		case 'l': o.loop_s = atoi(optarg); break;
		case 'q': o.quiet = 1; break;
		case 'M': o.nomd5 = 1; break;
		case 'T': o.timeout_s = atoi(optarg); break;
		case 'P': o.stats_s = atoi(optarg); break;
		case 'e': g_chroma_floor = 1; break;
		case 'X':
			if (sscanf(optarg, "%d:%d", &o.xflush_n, &o.xflush_count) != 2) usage();
			break;
		case 'Y': o.hold_seek = atoll(optarg); break;
		default: usage();
		}
	}
	if (optind != argc - 1)
		usage();
	o.file = argv[optind];
	setvbuf(stdout, NULL, _IOLBF, 0);

	/*
	 * Binder threads for the callbacks the codec services make into this process
	 * (the AIDL Codec2 HAL's IGraphicBufferAllocator for surface output, bufferpool2's
	 * IClientManager): an app has them, a plain executable has none. The NDK has no
	 * header for libbinder_ndk's process API, so look it up.
	 */
	void *bn = dlopen("libbinder_ndk.so", RTLD_NOW);
	bool (*set_max)(uint32_t) = bn ? dlsym(bn, "ABinderProcess_setThreadPoolMaxThreadCount") : NULL;
	void (*start_pool)(void) = bn ? dlsym(bn, "ABinderProcess_startThreadPool") : NULL;
	if (set_max)
		set_max(4);
	if (start_pool)
		start_pool();
	else
		printf("I warning=no-binder-threadpool\n");

	int fd = open(o.file, O_RDONLY);
	if (fd < 0) { perror(o.file); return 1; }
	struct stat st;
	fstat(fd, &st);
	AMediaExtractor *ex = AMediaExtractor_new();
	if (AMediaExtractor_setDataSourceFd(ex, fd, 0, st.st_size) != AMEDIA_OK) {
		printf("R error=extractor\n");
		return 1;
	}
	int track = -1;
	const char *mime = NULL;
	AMediaFormat *tf = NULL;
	for (size_t i = 0; i < AMediaExtractor_getTrackCount(ex); i++) {
		AMediaFormat *f = AMediaExtractor_getTrackFormat(ex, i);
		const char *m;
		if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &m) && !strncmp(m, "video/", 6)) {
			track = i;
			tf = f;
			mime = strdup(m);
			break;
		}
		AMediaFormat_delete(f);
	}
	if (track < 0) { printf("R error=no-video-track\n"); return 1; }
	AMediaExtractor_selectTrack(ex, track);
	int32_t tw = 0, th = 0;
	AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_WIDTH, &tw);
	AMediaFormat_getInt32(tf, AMEDIAFORMAT_KEY_HEIGHT, &th);
	printf("I track=%d mime=%s size=%dx%d format=%s\n", track, mime, tw, th,
	       AMediaFormat_toString(tf));

	AMediaCodec *codec = o.codec ? AMediaCodec_createCodecByName(o.codec)
				     : AMediaCodec_createDecoderByType(mime);
	if (!codec) { printf("R error=create-codec\n"); return 1; }
	char *cname = NULL;
	if (AMediaCodec_getName(codec, &cname) == AMEDIA_OK) {
		printf("I codec=%s\n", cname);
	}

	AImageReader *reader = NULL;
	ANativeWindow *win = NULL;
	if (o.image) {
		if (AImageReader_newWithUsage(tw, th, AIMAGE_FORMAT_YUV_420_888,
					      AHARDWAREBUFFER_USAGE_CPU_READ_OFTEN, o.max_images,
					      &reader) != AMEDIA_OK ||
		    AImageReader_getWindow(reader, &win) != AMEDIA_OK) {
			printf("R error=imagereader\n");
			return 1;
		}
	} else {
		AMediaFormat_setInt32(tf, AMEDIAFORMAT_KEY_COLOR_FORMAT, COLOR_FormatYUV420Flexible);
	}
	media_status_t ms = AMediaCodec_configure(codec, tf, win, NULL, 0);
	if (ms != AMEDIA_OK) { printf("R error=configure status=%d\n", ms); return 1; }
	ms = AMediaCodec_start(codec);
	if (ms != AMEDIA_OK) { printf("R error=start status=%d\n", ms); return 1; }

	int svc = find_pid("android.hardware.media.c2-service-v4l2");
	int swc = find_pid("media.swcodec");
	long long svc0 = proc_ticks(svc), swc0 = proc_ticks(swc), self0 = proc_ticks(getpid());
	long rss_max = 0;

	size_t cap = 1 << 22;
	uint8_t *corrupt_buf = NULL;
	int in_n = 0, out_n = 0, in_eos = 0, out_eos = 0, sample_n = 0, errors = 0;
	int seeks = 0, late = 0, dropped = 0, empty_out = 0, fmt_changes = 0, held = 0;
	int64_t t_start = now_us(), t_first = -1, t_last_progress = t_start, pts_first = -1;
	int64_t loop_end = o.loop_s ? t_start + (int64_t)o.loop_s * 1000000 : 0;
	int64_t pts_offset = 0, pts_max = 0, frame_dur = 33333, t_next_stats = 0;
	int64_t pace_base = -1;
	int loops = 0;
	int in_since_flush = 0;
	int32_t ow = tw, oh = th, crop_l = 0, crop_t = 0, crop_r = tw - 1, crop_b = th - 1;
	struct media_image2 mi;
	int have_mi = 0;
	int64_t hold_until = -1;
	long long hold_svc0 = 0;
	int64_t hold_t0 = 0;
	double hold_cpu_pct = -1;
	(void)cap;

	if (o.skip > 0) {
		for (int i = 0; i < o.skip; i++)
			AMediaExtractor_advance(ex);
		printf("I skipped=%d first_flags=%u\n", o.skip, AMediaExtractor_getSampleFlags(ex));
	}
	if (o.stats_s)
		t_next_stats = t_start + (int64_t)o.stats_s * 1000000;

	while (!out_eos) {
		int64_t t = now_us();
		int progressed = 0;

		if (o.stats_s && t >= t_next_stats) {
			long long s = proc_ticks(svc), w = proc_ticks(swc), me = proc_ticks(getpid());
			printf("P t=%.1f out=%d late=%d dropped=%d svc_ticks=%lld swc_ticks=%lld self_ticks=%lld rss_kb=%ld\n",
			       (t - t_start) / 1e6, out_n, late, dropped, s - svc0, w - swc0, me - self0,
			       svc > 0 ? proc_rss_kb(svc) : -1);
			t_next_stats += (int64_t)o.stats_s * 1000000;
		}

		/* input */
		while (!in_eos) {
			ssize_t ib = AMediaCodec_dequeueInputBuffer(codec, 0);
			if (ib < 0)
				break;
			size_t bsize;
			uint8_t *buf = AMediaCodec_getInputBuffer(codec, ib, &bsize);
			ssize_t n = AMediaExtractor_readSampleData(ex, buf, bsize);
			int64_t pts = AMediaExtractor_getSampleTime(ex);
			if (n < 0 && loop_end && now_us() < loop_end) {
				/* loop: back to the start, timestamps continue */
				pts_offset = pts_max + frame_dur;
				AMediaExtractor_seekTo(ex, 0, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
				loops++;
				n = AMediaExtractor_readSampleData(ex, buf, bsize);
				pts = AMediaExtractor_getSampleTime(ex);
			}
			if (n < 0 || (o.eos_after && in_n >= o.eos_after)) {
				AMediaCodec_queueInputBuffer(codec, ib, 0, 0, 0,
							     AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM);
				in_eos = 1;
				progressed = 1;
				printf("I input_eos after=%d\n", in_n);
				break;
			}
			if (o.corrupt && sample_n == 0 && n > 16) {
				uint32_t seed = 12345;
				int from = o.corrupt == 1 ? 3 : 0;
				for (ssize_t i = from; i < n; i++) {
					seed = seed * 1103515245 + 12345;
					buf[i] = seed >> 16;
				}
				printf("I corrupted sample 0 from byte %d (%zd bytes)\n", from, n);
			}
			pts += pts_offset;
			if (pts > pts_max)
				pts_max = pts;
			AMediaCodec_queueInputBuffer(codec, ib, 0, n, pts, 0);
			AMediaExtractor_advance(ex);
			in_n++;
			sample_n++;
			progressed = 1;
			if (o.xflush_count > 0 && ++in_since_flush >= o.xflush_n) {
				/* flush while the inputs just queued are still being handled */
				media_status_t fs = AMediaCodec_flush(codec);
				AMediaExtractor_seekTo(ex, 0, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
				for (int i = 0; i < o.skip; i++)
					AMediaExtractor_advance(ex);
				printf("S %d xflush after_inputs=%d flush=%d sample_time=%" PRId64 "\n", out_n,
				       in_since_flush, fs, AMediaExtractor_getSampleTime(ex));
				o.xflush_count--;
				in_since_flush = 0;
				seeks++;
				if (o.image) {
					AImage *img;
					while (AImageReader_acquireNextImage(reader, &img) == AMEDIA_OK)
						AImage_delete(img);
				}
				break;
			}
		}

		/* hold: no output dequeued for hold_ms (every output block stays with us) */
		if (hold_until > 0) {
			if (now_us() < hold_until) {
				sleep_us(5000);
				if (now_us() - t_last_progress > (int64_t)o.timeout_s * 1000000 + o.hold_ms * 1000LL)
					break;
				continue;
			}
			long long s1 = proc_ticks(svc);
			double el = (now_us() - hold_t0) / 1e6;
			hold_cpu_pct = svc > 0 ? 100.0 * (s1 - hold_svc0) / sysconf(_SC_CLK_TCK) / el : -1;
			printf("I hold_end held_ms=%d svc_cpu_pct=%.1f in=%d in_eos=%d\n", o.hold_ms,
			       hold_cpu_pct, in_n, in_eos);
			hold_until = -1;
			t_last_progress = now_us();
			if (o.hold_seek >= 0) {
				/* seek with every output still held (EOS queued if in_eos) */
				AMediaExtractor_seekTo(ex, o.hold_seek, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
				media_status_t fs = AMediaCodec_flush(codec);
				printf("S %d %" PRId64 " flush=%d sample_time=%" PRId64 " (end of hold)\n", out_n,
				       o.hold_seek, fs, AMediaExtractor_getSampleTime(ex));
				in_eos = 0;
				o.eos_after = 0;	/* after the seek: decode to the end of the file */
				seeks++;
				if (o.image) {
					AImage *img;
					while (AImageReader_acquireNextImage(reader, &img) == AMEDIA_OK)
						AImage_delete(img);
				}
				continue;
			}
		}

		/* output */
		AMediaCodecBufferInfo info;
		ssize_t ob = AMediaCodec_dequeueOutputBuffer(codec, &info, in_eos ? 5000 : 2000);
		if (ob == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
			AMediaFormat *of = AMediaCodec_getOutputFormat(codec);
			AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_WIDTH, &ow);
			AMediaFormat_getInt32(of, AMEDIAFORMAT_KEY_HEIGHT, &oh);
			crop_l = crop_t = 0; crop_r = ow - 1; crop_b = oh - 1;
			AMediaFormat_getRect(of, AMEDIAFORMAT_KEY_DISPLAY_CROP, &crop_l, &crop_t, &crop_r,
					     &crop_b);
			void *d = NULL;
			size_t dsz = 0;
			have_mi = AMediaFormat_getBuffer(of, "image-data", &d, &dsz) && dsz >= sizeof(mi);
			if (have_mi)
				memcpy(&mi, d, sizeof(mi));
			printf("I output_format n=%d %s\n", out_n, AMediaFormat_toString(of));
			if (have_mi)
				printf("I image-data type=%d planes=%u %ux%u depth=%u Y(%u,%d,%d) U(%u,%d,%d) V(%u,%d,%d)\n",
				       mi.type, mi.num_planes, mi.width, mi.height, mi.bit_depth,
				       mi.plane[0].offset, mi.plane[0].col_inc, mi.plane[0].row_inc,
				       mi.plane[1].offset, mi.plane[1].col_inc, mi.plane[1].row_inc,
				       mi.plane[2].offset, mi.plane[2].col_inc, mi.plane[2].row_inc);
			AMediaFormat_delete(of);
			fmt_changes++;
			progressed = 1;
		} else if (ob >= 0) {
			int eos = info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM;
			progressed = 1;
			if (eos && o.image) {
				/* In surface mode the size says nothing: an EOS buffer with a
				 * frame shows up in the reader, an empty one does not. */
				AMediaCodec_releaseOutputBuffer(codec, ob, true);
				AImage *img = NULL;
				int64_t tw0 = now_us();
				while (AImageReader_acquireNextImage(reader, &img) ==
					       AMEDIA_IMGREADER_NO_BUFFER_AVAILABLE &&
				       now_us() - tw0 < 300000)
					sleep_us(1000);
				if (img) {
					char hex[33] = "-";
					int iw, ih;
					if (!o.nomd5 && md5_image(img, hex, &iw, &ih))
						strcpy(hex, "image-error");
					AImage_delete(img);
					if (!o.quiet)
						printf("F %d %" PRId64 " %s eos\n", out_n, info.presentationTimeUs, hex);
					out_n++;
				}
				out_eos = 1;
				break;
			}
			if (info.size > 0 || o.image) {
				if (t_first < 0) {
					t_first = now_us();
					pts_first = info.presentationTimeUs;
				}
				/* pacing */
				int render = 1;
				if (o.fps > 0) {
					if (pace_base < 0)
						pace_base = now_us();
					int64_t due = pace_base + (int64_t)(out_n * 1000000.0 / o.fps);
					int64_t lag = now_us() - due;
					if (lag < 0)
						sleep_us(-lag);
					else if (lag > 1000000.0 / o.fps) {
						late++;
						if (lag > 2 * 1000000.0 / o.fps)
							render = 0, dropped++;
					}
				}
				char hex[33] = "-";
				int fw = crop_r - crop_l + 1, fh = crop_b - crop_t + 1;
				if (!o.image) {
					size_t osz;
					uint8_t *obuf = AMediaCodec_getOutputBuffer(codec, ob, &osz);
					if (!o.nomd5 && obuf && have_mi)
						md5_frame_buffer(obuf + info.offset, &mi, crop_l, crop_t, fw, fh, hex);
					AMediaCodec_releaseOutputBuffer(codec, ob, false);
				} else {
					AMediaCodec_releaseOutputBuffer(codec, ob, render);
					if (render) {
						AImage *img = NULL;
						int64_t tw0 = now_us();
						media_status_t ir;
						while ((ir = AImageReader_acquireNextImage(reader, &img)) ==
							       AMEDIA_IMGREADER_NO_BUFFER_AVAILABLE &&
						       now_us() - tw0 < 2000000)
							sleep_us(500);
						if (ir == AMEDIA_OK && img) {
							int iw, ih;
							if (!o.nomd5 && md5_image(img, hex, &iw, &ih))
								strcpy(hex, "image-error");
							AImage_delete(img);
						} else {
							strcpy(hex, "no-image");
							errors++;
						}
					}
				}
				if (!o.quiet)
					printf("F %d %" PRId64 " %s%s\n", out_n, info.presentationTimeUs, hex,
					       render ? "" : " dropped");
				out_n++;
				if (info.presentationTimeUs - pts_offset > 0 && out_n > 1)
					; /* fine */
			} else {
				empty_out += !eos;
				AMediaCodec_releaseOutputBuffer(codec, ob, false);
			}
			if (eos)
				out_eos = 1;
			if (o.max_frames && out_n >= o.max_frames)
				break;
			if (o.hold_at >= 0 && out_n == o.hold_at) {
				o.hold_at = -1;
				hold_until = now_us() + o.hold_ms * 1000LL;
				hold_svc0 = proc_ticks(svc);
				hold_t0 = now_us();
				printf("I hold_start n=%d ms=%d\n", out_n, o.hold_ms);
			}
			int which = (o.seek_at >= 0 && out_n == o.seek_at) ? 1 :
				    (o.seek_at2 >= 0 && out_n == o.seek_at2) ? 2 : 0;
			if (which) {
				int64_t to = which == 1 ? o.seek_to : o.seek_to2;
				if (which == 1) o.seek_at = -1; else o.seek_at2 = -1;
				AMediaExtractor_seekTo(ex, to, AMEDIAEXTRACTOR_SEEK_PREVIOUS_SYNC);
				media_status_t fs = AMediaCodec_flush(codec);
				printf("S %d %" PRId64 " flush=%d sample_time=%" PRId64 "\n", out_n, to, fs,
				       AMediaExtractor_getSampleTime(ex));
				in_eos = 0;
				seeks++;
				if (o.image) {
					AImage *img;
					while (AImageReader_acquireNextImage(reader, &img) == AMEDIA_OK)
						AImage_delete(img);
				}
				progressed = 1;
			}
		} else if (ob != AMEDIACODEC_INFO_TRY_AGAIN_LATER &&
			   ob != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
			printf("I dequeue_output_error=%zd\n", ob);
			errors++;
			break;
		}
		if (progressed)
			t_last_progress = now_us();
		else if (now_us() - t_last_progress > (int64_t)o.timeout_s * 1000000) {
			printf("I timeout no progress for %d s (in=%d in_eos=%d out=%d)\n", o.timeout_s,
			       in_n, in_eos, out_n);
			errors++;
			break;
		}
		if (svc > 0 && (out_n % 30) == 0) {
			long r = proc_rss_kb(svc);
			if (r > rss_max)
				rss_max = r;
		}
	}
	int64_t t_end = now_us();
	long long svc1 = proc_ticks(svc), swc1 = proc_ticks(swc), self1 = proc_ticks(getpid());
	double el = (t_end - t_start) / 1e6;
	double dec_el = t_first >= 0 ? (t_end - t_first) / 1e6 : 0;
	long hz = sysconf(_SC_CLK_TCK);
	printf("R codec=%s frames=%d inputs=%d eos=%d errors=%d seeks=%d fmt_changes=%d empty=%d "
	       "late=%d dropped=%d loops=%d elapsed_s=%.3f first_frame_ms=%.1f fps=%.2f "
	       "svc_cpu_pct=%.1f swc_cpu_pct=%.1f self_cpu_pct=%.1f svc_rss_max_kb=%ld hold_cpu_pct=%.1f\n",
	       cname ? cname : "?", out_n, in_n, out_eos, errors, seeks, fmt_changes, empty_out, late,
	       dropped, loops, el, t_first >= 0 ? (t_first - t_start) / 1e3 : -1.0,
	       dec_el > 0 && out_n > 1 ? (out_n - 1) / dec_el : 0.0,
	       svc > 0 ? 100.0 * (svc1 - svc0) / hz / el : -1.0,
	       swc > 0 ? 100.0 * (swc1 - swc0) / hz / el : -1.0, 100.0 * (self1 - self0) / hz / el,
	       rss_max, hold_cpu_pct);
	(void)pts_first;
	(void)corrupt_buf;
	(void)held;
	(void)ow;
	(void)oh;
	AMediaCodec_stop(codec);
	AMediaCodec_delete(codec);
	if (reader)
		AImageReader_delete(reader);
	AMediaExtractor_delete(ex);
	close(fd);
	/*
	 * _exit: the binder threads started above can still run a callback into
	 * libmediandk while the static destructors tear it down, which aborted
	 * ("pthread_mutex_lock called on a destroyed mutex") and left a tombstone.
	 */
	fflush(stdout);
	_exit(errors ? 1 : 0);
}
