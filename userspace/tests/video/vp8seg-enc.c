/*
 * vp8seg-enc: encode raw I420 from stdin to a VP8 IVF file whose frames use
 * segmentation with a map that persists between updates, to test a decoder's
 * segment-map storage at large frame sizes.
 *
 * The map (set through VP8E_SET_ROI_MAP) is sent with frame 0 and then every
 * UPDATE frames, each time shifted, so the frames in between carry
 * segmentation_enabled=1 with update_mb_segmentation_map=0 and the decoder has
 * to keep the map of every macroblock from the last update. The four segments
 * have different quantizer deltas, so a segment id the decoder loses or
 * misreads changes the picture. Key frames only at frame 0.
 *
 * usage: vp8seg-enc WIDTH HEIGHT FRAMES UPDATE OUT.ivf < in.i420
 * build: cc -O2 -o vp8seg-enc vp8seg-enc.c -lvpx
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <vpx/vp8cx.h>
#include <vpx/vpx_encoder.h>

static void put_le16(uint8_t *p, unsigned v) { p[0] = v; p[1] = v >> 8; }
static void put_le32(uint8_t *p, uint32_t v) { put_le16(p, v); put_le16(p + 2, v >> 16); }

static void ivf_header(FILE *f, int w, int h, int frames)
{
	uint8_t hd[32] = { 'D', 'K', 'I', 'F' };

	put_le16(hd + 4, 0);
	put_le16(hd + 6, 32);
	memcpy(hd + 8, "VP80", 4);
	put_le16(hd + 12, w);
	put_le16(hd + 14, h);
	put_le32(hd + 16, 30);	/* time base 1/30 */
	put_le32(hd + 20, 1);
	put_le32(hd + 24, frames);
	fwrite(hd, 1, sizeof(hd), f);
}

static void set_map(vpx_codec_ctx_t *c, unsigned rows, unsigned cols, unsigned shift)
{
	/*
	 * Quantizer deltas only. libvpx (the reference) clamps a segment's loop-filter
	 * level to 0..63 before adding the reference and mode deltas, FFmpeg's own
	 * decoder only at the end, so loop-filter deltas that leave the range make
	 * the two disagree; the quantizer index is clamped the same way in both.
	 */
	static const int dq[4] = { 0, 12, -12, 24 };
	static const int dlf[4] = { 0, 0, 0, 0 };
	vpx_roi_map_t roi = { 0 };
	unsigned r, k;

	roi.rows = rows;
	roi.cols = cols;
	roi.roi_map = malloc(rows * cols);
	if (!roi.roi_map)
		exit(1);
	/* bands of 4x4 macroblocks across the whole frame, including the last rows */
	for (r = 0; r < rows; r++)
		for (k = 0; k < cols; k++)
			roi.roi_map[r * cols + k] = (r / 4 + k / 4 + shift) & 3;
	memcpy(roi.delta_q, dq, sizeof(dq));
	memcpy(roi.delta_lf, dlf, sizeof(dlf));
	if (vpx_codec_control(c, VP8E_SET_ROI_MAP, &roi)) {
		fprintf(stderr, "VP8E_SET_ROI_MAP: %s\n", vpx_codec_error_detail(c));
		exit(1);
	}
	free(roi.roi_map);
}

int main(int argc, char **argv)
{
	vpx_codec_enc_cfg_t cfg;
	vpx_codec_ctx_t c;
	vpx_image_t img;
	const vpx_codec_cx_pkt_t *pkt;
	vpx_codec_iter_t it;
	int w, h, n, upd, i, out = 0, flush = 0;
	size_t fsz;
	FILE *f;

	if (argc != 6) {
		fprintf(stderr, "usage: vp8seg-enc WIDTH HEIGHT FRAMES UPDATE OUT.ivf < in.i420\n");
		return 2;
	}
	w = atoi(argv[1]); h = atoi(argv[2]); n = atoi(argv[3]); upd = atoi(argv[4]);
	if (w <= 0 || h <= 0 || n <= 0 || upd <= 0 || (w | h) & 1)
		return 2;
	f = fopen(argv[5], "wb");
	if (!f)
		return 1;
	if (vpx_codec_enc_config_default(vpx_codec_vp8_cx(), &cfg, 0))
		return 1;
	cfg.g_w = w;
	cfg.g_h = h;
	cfg.g_timebase.num = 1;
	cfg.g_timebase.den = 30;
	cfg.rc_end_usage = VPX_CBR;
	cfg.rc_target_bitrate = 6000;
	cfg.g_lag_in_frames = 0;
	cfg.kf_mode = VPX_KF_DISABLED;	/* the first frame is a key frame anyway */
	cfg.g_error_resilient = 0;
	if (vpx_codec_enc_init(&c, vpx_codec_vp8_cx(), &cfg, 0)) {
		fprintf(stderr, "init: %s\n", vpx_codec_error_detail(&c));
		return 1;
	}
	vpx_codec_control(&c, VP8E_SET_CPUUSED, 4);
	vpx_codec_control(&c, VP8E_SET_STATIC_THRESHOLD, 0);
	if (!vpx_img_alloc(&img, VPX_IMG_FMT_I420, w, h, 1))
		return 1;
	fsz = (size_t)w * h * 3 / 2;
	ivf_header(f, w, h, n);
	for (i = 0; i <= n; i++) {
		vpx_image_t *in = NULL;

		if (i < n) {
			/* the buffer is one block: Y, U and V planes in a row */
			if (fread(img.planes[0], 1, fsz, stdin) != fsz) {
				fprintf(stderr, "short input at frame %d\n", i);
				return 1;
			}
			if (i % upd == 0)
				set_map(&c, (h + 15) / 16, (w + 15) / 16, i / upd);
			in = &img;
		} else {
			flush = 1;
		}
		if (vpx_codec_encode(&c, in, i, 1, 0, VPX_DL_GOOD_QUALITY)) {
			fprintf(stderr, "encode: %s\n", vpx_codec_error_detail(&c));
			return 1;
		}
		it = NULL;
		while ((pkt = vpx_codec_get_cx_data(&c, &it))) {
			uint8_t fh[12];

			if (pkt->kind != VPX_CODEC_CX_FRAME_PKT)
				continue;
			put_le32(fh, pkt->data.frame.sz);
			put_le32(fh + 4, (uint32_t)pkt->data.frame.pts);
			put_le32(fh + 8, (uint32_t)(pkt->data.frame.pts >> 32));
			fwrite(fh, 1, 12, f);
			fwrite(pkt->data.frame.buf, 1, pkt->data.frame.sz, f);
			out++;
		}
		(void)flush;
	}
	fclose(f);
	vpx_codec_destroy(&c);
	fprintf(stderr, "%d frames written\n", out);
	return out == n ? 0 : 1;
}
