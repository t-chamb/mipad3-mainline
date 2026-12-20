/*
 * c2enc: encode raw I420 frames through the Android framework (NDK MediaCodec, i.e. CCodec
 * and the Codec2 HAL) with ByteBuffer input, and write the bitstream (H.264 Annex B, or VP8
 * in IVF), with timing and the CPU time of the codec services.
 *
 * The input buffers are written as the codec's input format describes them ("stride" and
 * "slice-height" for the requested color format, or "image-data" when it is there).
 *
 * usage: c2enc -c CODEC -i in.yuv -W w -H h -o out [options]
 *   -c NAME   component (c2.v4l2.avc.encoder, c2.android.avc.encoder, c2.v4l2.vp8.encoder ...)
 *   -m MIME   video/avc (default) or video/x-vnd.on2.vp8
 *   -b BPS    bitrate (default 4000000)
 *   -r FPS    frame rate (default 30)
 *   -g S      key frame interval in seconds (default 1)
 *   -n N      encode N frames, looping over the file (default: the frames of the file)
 *   -p        paced: queue at the frame rate (real time) instead of as fast as possible
 *   -B MODE   bitrate mode: cbr (default) | vbr | none (not set)
 *   -s N      request a sync frame before frame N (PARAMETER_KEY_REQUEST_SYNC_FRAME)
 *   -R N:BPS  change the bitrate to BPS before frame N
 *   -E N      EOS after N frames, then flush and encode again from frame 0 (restart)
 *   -t S      give up when nothing happens for S seconds (default 10)
 *   -F FMT    input color format: 21 (YUV420SemiPlanar, NV12, default) or 19 (YUV420Planar)
 *             The NDK has no input Image API, and the input format of a flexible-format
 *             codec does not carry the "image-data" of its buffers, so the layout comes
 *             from "stride" and "slice-height" of the input format.
 *
 * Lines on stdout:
 *   I key=value ...    information (codec, formats)
 *   O <n> <pts_us> <size> <flags>   one per output buffer
 *   R key=value ...    result summary, last line
 */
#include <dirent.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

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

static void put_le16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put_le32(uint8_t *p, uint32_t v) { p[0] = v; p[1] = v >> 8; p[2] = v >> 16; p[3] = v >> 24; }
static void put_le64(uint8_t *p, uint64_t v) { put_le32(p, (uint32_t)v); put_le32(p + 4, (uint32_t)(v >> 32)); }

int main(int argc, char **argv)
{
	const char *codec = NULL, *in = NULL, *out = NULL, *mime = "video/avc", *brmode = "cbr";
	int W = 0, H = 0, fps = 30, nframes = -1, paced = 0, timeout_s = 10;
	int bitrate = 4000000, sync_at = -1, br_at = -1, br_new = 0, eos_at = -1, cfmt = 21;
	float gop_s = 1;
	int c;

	while ((c = getopt(argc, argv, "c:i:o:m:W:H:b:r:g:n:pB:s:R:E:t:F:")) != -1) {
		switch (c) {
		case 'c': codec = optarg; break;
		case 'i': in = optarg; break;
		case 'o': out = optarg; break;
		case 'm': mime = optarg; break;
		case 'W': W = atoi(optarg); break;
		case 'H': H = atoi(optarg); break;
		case 'b': bitrate = atoi(optarg); break;
		case 'r': fps = atoi(optarg); break;
		case 'g': gop_s = atof(optarg); break;
		case 'n': nframes = atoi(optarg); break;
		case 'p': paced = 1; break;
		case 'B': brmode = optarg; break;
		case 's': sync_at = atoi(optarg); break;
		case 'R': if (sscanf(optarg, "%d:%d", &br_at, &br_new) != 2) return 2; break;
		case 'E': eos_at = atoi(optarg); break;
		case 't': timeout_s = atoi(optarg); break;
		case 'F': cfmt = atoi(optarg); break;
		default: fprintf(stderr, "bad option\n"); return 2;
		}
	}
	if (!codec || !in || !out || W <= 0 || H <= 0) {
		fprintf(stderr, "usage: c2enc -c CODEC -i in.yuv -W w -H h -o out [options]\n");
		return 2;
	}
	bool vp8 = strstr(mime, "vp8") != NULL;

	/* A binder thread pool: CCodec's AIDL callbacks into a plain executable need one. */
	void *bn = dlopen("libbinder_ndk.so", RTLD_NOW);
	bool (*set_max)(uint32_t) = bn ? dlsym(bn, "ABinderProcess_setThreadPoolMaxThreadCount") : NULL;
	void (*start_pool)(void) = bn ? dlsym(bn, "ABinderProcess_startThreadPool") : NULL;
	if (set_max && start_pool) {
		set_max(4);
		start_pool();
	} else {
		printf("I warning=no-binder-threadpool\n");
	}

	int fd = open(in, O_RDONLY);
	struct stat st;
	if (fd < 0 || fstat(fd, &st)) {
		printf("R error=open-input\n");
		return 1;
	}
	size_t frame_size = (size_t)W * H + 2 * (size_t)((W + 1) / 2) * ((H + 1) / 2);
	int file_frames = st.st_size / frame_size;
	if (file_frames <= 0) {
		printf("R error=short-input\n");
		return 1;
	}
	const uint8_t *src = mmap(NULL, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (src == MAP_FAILED) {
		printf("R error=mmap-input\n");
		return 1;
	}
	if (nframes < 0)
		nframes = file_frames;

	FILE *fo = fopen(out, "wb");
	if (!fo) {
		printf("R error=open-output\n");
		return 1;
	}
	if (vp8) {
		uint8_t hdr[32] = { 'D', 'K', 'I', 'F' };
		put_le16(hdr + 4, 0);
		put_le16(hdr + 6, 32);
		memcpy(hdr + 8, "VP80", 4);
		put_le16(hdr + 12, W);
		put_le16(hdr + 14, H);
		put_le32(hdr + 16, fps);
		put_le32(hdr + 20, 1);
		put_le32(hdr + 24, nframes);
		fwrite(hdr, 1, 32, fo);
	}

	AMediaCodec *mc = AMediaCodec_createCodecByName(codec);
	if (!mc) {
		printf("R error=create\n");
		return 1;
	}
	AMediaFormat *fmt = AMediaFormat_new();
	AMediaFormat_setString(fmt, AMEDIAFORMAT_KEY_MIME, mime);
	AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_WIDTH, W);
	AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_HEIGHT, H);
	AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_COLOR_FORMAT, cfmt);
	AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_BIT_RATE, bitrate);
	AMediaFormat_setInt32(fmt, AMEDIAFORMAT_KEY_FRAME_RATE, fps);
	AMediaFormat_setFloat(fmt, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, gop_s);
	if (!strcmp(brmode, "cbr"))
		AMediaFormat_setInt32(fmt, "bitrate-mode", 2);
	else if (!strcmp(brmode, "vbr"))
		AMediaFormat_setInt32(fmt, "bitrate-mode", 1);
	media_status_t s = AMediaCodec_configure(mc, fmt, NULL, NULL, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
	if (s != AMEDIA_OK) {
		printf("R error=configure status=%d\n", s);
		return 1;
	}
	AMediaFormat *ifmt = AMediaCodec_getInputFormat(mc);
	struct media_image2 mi;
	bool have_mi = false;
	void *mid = NULL;
	size_t misz = 0;
	if (ifmt && AMediaFormat_getBuffer(ifmt, "image-data", &mid, &misz) && misz >= sizeof(mi)) {
		memcpy(&mi, mid, sizeof(mi));
		have_mi = true;
	}
	if (ifmt)
		printf("I input-format=%s\n", AMediaFormat_toString(ifmt));
	if (!have_mi) {
		/* fall back to I420 with stride/slice-height */
		int32_t stride = W, slice = H;
		if (ifmt) {
			AMediaFormat_getInt32(ifmt, "stride", &stride);
			AMediaFormat_getInt32(ifmt, "slice-height", &slice);
		}
		mi = (struct media_image2){ .type = 1, .num_planes = 3, .width = W, .height = H };
		mi.plane[0] = (struct plane_info){ 0, 1, stride, 1, 1 };
		if (cfmt == 21) { /* NV12 */
			mi.plane[1] = (struct plane_info){ stride * slice, 2, stride, 2, 2 };
			mi.plane[2] = (struct plane_info){ stride * slice + 1, 2, stride, 2, 2 };
		} else { /* I420 */
			mi.plane[1] = (struct plane_info){ stride * slice, 1, stride / 2, 2, 2 };
			mi.plane[2] = (struct plane_info){ stride * slice + (stride / 2) * (slice / 2), 1, stride / 2, 2, 2 };
		}
		printf("I image-data=absent color-format=%d stride=%d slice-height=%d\n", cfmt, stride, slice);
	}
	printf("I layout Y off %u inc %d/%d U off %u inc %d/%d V off %u inc %d/%d\n", mi.plane[0].offset,
	       mi.plane[0].col_inc, mi.plane[0].row_inc, mi.plane[1].offset, mi.plane[1].col_inc,
	       mi.plane[1].row_inc, mi.plane[2].offset, mi.plane[2].col_inc, mi.plane[2].row_inc);

	if (AMediaCodec_start(mc) != AMEDIA_OK) {
		printf("R error=start\n");
		return 1;
	}

	int svc = find_pid("android.hardware.media.c2-service-v4l2");
	int sw = find_pid("media.swcodec");
	long long svc0 = proc_ticks(svc), sw0 = proc_ticks(sw);
	long hz = sysconf(_SC_CLK_TCK);

	int queued = 0, outputs = 0, frames_out = 0, keyframes = 0, errors = 0, round = 0;
	bool eos_queued = false, done = false;
	size_t bytes = 0, csd_bytes = 0;
	int64_t t0 = now_us(), tlast = t0, tfirst_out = 0;
	int64_t frame_us = 1000000 / fps;

	while (!done) {
		bool progress = false;
		if (!eos_queued) {
			if (paced) {
				int64_t due = t0 + (int64_t)queued * frame_us;
				int64_t n = now_us();
				if (n < due)
					sleep_us(due - n > 2000 ? 2000 : due - n);
			}
			if (!paced || now_us() >= t0 + (int64_t)queued * frame_us) {
				ssize_t ix = AMediaCodec_dequeueInputBuffer(mc, 2000);
				if (ix >= 0) {
					size_t cap;
					uint8_t *buf = AMediaCodec_getInputBuffer(mc, ix, &cap);
					int64_t pts = (int64_t)queued * frame_us;
					bool last = queued >= nframes - 1 || (eos_at >= 0 && queued == eos_at - 1);
					if (sync_at >= 0 && queued == sync_at) {
						AMediaFormat *p = AMediaFormat_new();
						AMediaFormat_setInt32(p, "request-sync", 0);
						AMediaCodec_setParameters(mc, p);
						AMediaFormat_delete(p);
					}
					if (br_at >= 0 && queued == br_at) {
						AMediaFormat *p = AMediaFormat_new();
						AMediaFormat_setInt32(p, "video-bitrate", br_new);
						AMediaCodec_setParameters(mc, p);
						AMediaFormat_delete(p);
					}
					const uint8_t *f = src + (size_t)(queued % file_frames) * frame_size;
					const uint8_t *pl[3] = { f, f + (size_t)W * H,
								 f + (size_t)W * H + (size_t)((W + 1) / 2) * ((H + 1) / 2) };
					for (int p = 0; p < 3; p++) {
						int pw = p ? (W + 1) / 2 : W, ph = p ? (H + 1) / 2 : H;
						const struct plane_info *pi = &mi.plane[p];
						for (int y = 0; y < ph; y++) {
							uint8_t *d = buf + pi->offset + (size_t)y * pi->row_inc;
							const uint8_t *sr = pl[p] + (size_t)y * pw;
							if (pi->col_inc == 1) {
								memcpy(d, sr, pw);
							} else {
								for (int x = 0; x < pw; x++)
									d[(size_t)x * pi->col_inc] = sr[x];
							}
						}
					}
					AMediaCodec_queueInputBuffer(mc, ix, 0, cap, pts,
								     last ? AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM : 0);
					queued++;
					progress = true;
					if (last)
						eos_queued = true;
				}
			}
		}
		AMediaCodecBufferInfo info;
		ssize_t ox = AMediaCodec_dequeueOutputBuffer(mc, &info, eos_queued ? 10000 : 0);
		if (ox >= 0) {
			size_t cap;
			uint8_t *ob = AMediaCodec_getOutputBuffer(mc, ox, &cap);
			bool csd = info.flags & AMEDIACODEC_BUFFER_FLAG_CODEC_CONFIG;
			bool key = info.flags & 1; /* BUFFER_FLAG_KEY_FRAME */
			if (info.size > 0) {
				if (!tfirst_out)
					tfirst_out = now_us();
				if (vp8 && !csd) {
					uint8_t fh[12];
					put_le32(fh, info.size);
					put_le64(fh + 4, frames_out);
					fwrite(fh, 1, 12, fo);
				}
				if (!vp8 || !csd)
					fwrite(ob + info.offset, 1, info.size, fo);
				bytes += info.size;
				if (csd)
					csd_bytes += info.size;
				else {
					frames_out++;
					keyframes += key;
				}
			}
			printf("O %d %" PRId64 " %d 0x%x\n", outputs, info.presentationTimeUs, info.size, info.flags);
			outputs++;
			AMediaCodec_releaseOutputBuffer(mc, ox, false);
			progress = true;
			if (info.flags & AMEDIACODEC_BUFFER_FLAG_END_OF_STREAM) {
				if (eos_at >= 0 && round == 0) {
					/* restart: flush, then encode the whole file again */
					round = 1;
					AMediaCodec_flush(mc);
					AMediaCodec_start(mc);
					eos_at = -1;
					queued = 0;
					eos_queued = false;
					printf("I restart\n");
				} else {
					done = true;
				}
			}
		} else if (ox == AMEDIACODEC_INFO_OUTPUT_FORMAT_CHANGED) {
			AMediaFormat *of = AMediaCodec_getOutputFormat(mc);
			printf("I output-format=%s\n", AMediaFormat_toString(of));
			AMediaFormat_delete(of);
		} else if (ox != AMEDIACODEC_INFO_TRY_AGAIN_LATER &&
			   ox != AMEDIACODEC_INFO_OUTPUT_BUFFERS_CHANGED) {
			errors++;
			printf("I dequeue-output=%zd\n", ox);
			if (errors > 5)
				break;
		}
		if (progress)
			tlast = now_us();
		else if (now_us() - tlast > (int64_t)timeout_s * 1000000) {
			printf("I timeout queued=%d frames_out=%d\n", queued, frames_out);
			break;
		}
	}
	int64_t t1 = now_us();
	long long svc1 = proc_ticks(svc), sw1 = proc_ticks(sw);
	double secs = (t1 - t0) / 1e6;
	double enc_secs = tfirst_out ? (t1 - tfirst_out) / 1e6 : 0;
	printf("R codec=%s size=%dx%d frames_in=%d frames_out=%d keyframes=%d bytes=%zu csd=%zu secs=%.3f fps=%.1f "
	       "kbps=%.0f svc_cpu=%.0f%% sw_cpu=%.0f%% done=%d\n",
	       codec, W, H, queued, frames_out, keyframes, bytes, csd_bytes, secs,
	       frames_out > 1 && enc_secs > 0 ? (frames_out - 1) / enc_secs : 0,
	       frames_out ? bytes * 8.0 / 1000 / ((double)frames_out / fps) : 0,
	       svc0 >= 0 && svc1 >= 0 ? 100.0 * (svc1 - svc0) / hz / secs : -1,
	       sw0 >= 0 && sw1 >= 0 ? 100.0 * (sw1 - sw0) / hz / secs : -1, done);
	fclose(fo);
	AMediaCodec_stop(mc);
	AMediaCodec_delete(mc);
	fflush(stdout);
	_exit(done ? 0 : 1);
}
