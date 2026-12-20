// SPDX-License-Identifier: GPL-2.0
/*
 * subdev-fmt NAME PAD WIDTH HEIGHT: set the active SGRBG10_1X10 format on a pad of
 * the V4L2 subdevice whose name starts with NAME (a workaround for an early
 * version of the seninf driver, which routed every mux to the only enabled sensor,
 * so that the idle capture unit's sink pad had to match too; the published driver
 * does not need it).
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/media-bus-format.h>
#include <linux/v4l2-subdev.h>

int main(int argc, char **argv)
{
	struct v4l2_subdev_format f = { .which = V4L2_SUBDEV_FORMAT_ACTIVE };
	char path[300] = "", p[600], name[64];
	struct dirent *e;
	DIR *d;
	int fd;

	if (argc != 5) {
		fprintf(stderr, "usage: %s NAME PAD WIDTH HEIGHT\n", argv[0]);
		return 2;
	}
	d = opendir("/sys/class/video4linux");
	while (d && (e = readdir(d))) {
		FILE *n;

		if (strncmp(e->d_name, "v4l-subdev", 10))
			continue;
		snprintf(p, sizeof(p), "/sys/class/video4linux/%s/name", e->d_name);
		n = fopen(p, "r");
		if (!n || !fgets(name, sizeof(name), n)) {
			if (n)
				fclose(n);
			continue;
		}
		fclose(n);
		name[strcspn(name, "\n")] = 0;
		if (!strcmp(name, argv[1])) {
			snprintf(path, sizeof(path), "/dev/%s", e->d_name);
			break;
		}
	}
	if (d)
		closedir(d);
	if (!path[0]) {
		fprintf(stderr, "no subdev named %s\n", argv[1]);
		return 1;
	}
	fd = open(path, O_RDWR);
	if (fd < 0) {
		perror(path);
		return 1;
	}
	f.pad = atoi(argv[2]);
	f.format.width = atoi(argv[3]);
	f.format.height = atoi(argv[4]);
	f.format.code = MEDIA_BUS_FMT_SGRBG10_1X10;
	f.format.field = V4L2_FIELD_NONE;
	if (ioctl(fd, VIDIOC_SUBDEV_S_FMT, &f) < 0) {
		perror("VIDIOC_SUBDEV_S_FMT");
		return 1;
	}
	printf("%s (%s) pad %u: %ux%u code 0x%04x\n", argv[1], path, f.pad,
	       f.format.width, f.format.height, f.format.code);
	close(fd);
	return 0;
}
