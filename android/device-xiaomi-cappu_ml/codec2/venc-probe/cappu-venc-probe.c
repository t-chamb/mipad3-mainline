/*
 * cappu-venc-probe: does the kernel's H.264 encoder take portrait frames?
 *
 * mtk-vcodec-enc takes frames higher than wide (up to 1088x1920) from kernel
 * #111 (7.4.0-rc3-g72146b556ba4) on; older kernels (#108) cut the height to 1088
 * lines, and a portrait encode fails at start. The codec list has to say which
 * (media_codecs_v4l2_c2.xml and its portrait variant), and the boot image can be
 * rolled back without the vendor image, so the vendor image asks the kernel: TRY_FMT
 * of a 720x1280 NV12M frame on the H.264 encoder's OUTPUT queue, which keeps the height
 * only where portrait frames are taken.
 *
 * Sets vendor.cappu.venc.portrait to 1 or 0 (init.cappu.rc picks the codec list from
 * it), and leaves it unset if there is no H.264 encoder to ask.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cutils/properties.h>
#include <linux/videodev2.h>
#include <log/log.h>

#undef LOG_TAG
#define LOG_TAG "cappu-venc-probe"

static int has_h264_capture(int fd)
{
	struct v4l2_fmtdesc d;

	for (unsigned int i = 0;; i++) {
		memset(&d, 0, sizeof(d));
		d.index = i;
		d.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
		if (ioctl(fd, VIDIOC_ENUM_FMT, &d))
			return 0;
		if (d.pixelformat == V4L2_PIX_FMT_H264)
			return 1;
	}
}

/* 1: portrait frames taken, 0: cut to landscape, -1: could not ask */
static int probe(const char *node)
{
	struct v4l2_capability cap;
	struct v4l2_format f;
	int fd, ret = -1;

	fd = open(node, O_RDWR | O_CLOEXEC);
	if (fd < 0)
		return -1;
	memset(&cap, 0, sizeof(cap));
	if (ioctl(fd, VIDIOC_QUERYCAP, &cap) || strcmp((const char *)cap.driver, "mtk-vcodec-enc") ||
	    !has_h264_capture(fd))
		goto out;

	memset(&f, 0, sizeof(f));
	f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_H264;
	f.fmt.pix_mp.width = 720;
	f.fmt.pix_mp.height = 1280;
	f.fmt.pix_mp.num_planes = 1;
	if (ioctl(fd, VIDIOC_S_FMT, &f)) {
		ALOGE("%s: S_FMT H.264: %s", node, strerror(errno));
		goto out;
	}

	memset(&f, 0, sizeof(f));
	f.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
	f.fmt.pix_mp.pixelformat = V4L2_PIX_FMT_NV12M;
	f.fmt.pix_mp.width = 720;
	f.fmt.pix_mp.height = 1280;
	f.fmt.pix_mp.num_planes = 2;
	if (ioctl(fd, VIDIOC_TRY_FMT, &f)) {
		ALOGE("%s: TRY_FMT 720x1280 NV12M: %s", node, strerror(errno));
		goto out;
	}
	ALOGI("%s: TRY_FMT 720x1280 NV12M gives %ux%u", node, f.fmt.pix_mp.width,
	      f.fmt.pix_mp.height);
	ret = f.fmt.pix_mp.height >= 1280;
out:
	close(fd);
	return ret;
}

int main(void)
{
	char node[32];
	int ret = -1;

	/* the codec nodes are video3-5 (ueventd.cappu.rc); look at every node all the same */
	for (int i = 0; i < 16 && ret < 0; i++) {
		char name[64] = "", path[64];
		FILE *fp;

		snprintf(path, sizeof(path), "/sys/class/video4linux/video%d/name", i);
		fp = fopen(path, "re");
		if (!fp)
			continue;
		if (!fgets(name, sizeof(name), fp))
			name[0] = 0;
		fclose(fp);
		/* only encoders are opened: the MDP node must not be (file.te) */
		if (strncmp(name, "mtk-vcodec-enc", 14))
			continue;
		snprintf(node, sizeof(node), "/dev/video%d", i);
		ret = probe(node);
	}

	if (ret < 0) {
		ALOGW("no H.264 encoder answered: vendor.cappu.venc.portrait left unset");
		return 1;
	}
	ALOGI("H.264 encoder %s portrait frames", ret ? "takes" : "does not take");
	property_set("vendor.cappu.venc.portrait", ret ? "1" : "0");
	return 0;
}
