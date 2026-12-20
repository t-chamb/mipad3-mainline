// SPDX-License-Identifier: GPL-2.0
/* subdev-ctrls /dev/v4l-subdevN: print every control with its value and range (read-only) */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/videodev2.h>

int main(int argc, char **argv)
{
	struct v4l2_query_ext_ctrl q = { .id = V4L2_CTRL_FLAG_NEXT_CTRL | V4L2_CTRL_FLAG_NEXT_COMPOUND };
	int fd = open(argc > 1 ? argv[1] : "/dev/v4l-subdev2", O_RDWR);

	if (fd < 0) {
		perror("open");
		return 1;
	}
	while (!ioctl(fd, VIDIOC_QUERY_EXT_CTRL, &q)) {
		if (q.type != V4L2_CTRL_TYPE_CTRL_CLASS) {
			struct v4l2_ext_control c = { .id = q.id };
			struct v4l2_ext_controls cs = { .which = V4L2_CTRL_WHICH_CUR_VAL, .count = 1, .controls = &c };

			if (!ioctl(fd, VIDIOC_G_EXT_CTRLS, &cs))
				printf("%-28s 0x%08x = %lld  [%lld..%lld] def %lld flags 0x%x\n", q.name, q.id,
				       q.type == V4L2_CTRL_TYPE_INTEGER64 ? (long long)c.value64 : (long long)c.value,
				       (long long)q.minimum, (long long)q.maximum, (long long)q.default_value, q.flags);
		}
		q.id |= V4L2_CTRL_FLAG_NEXT_CTRL | V4L2_CTRL_FLAG_NEXT_COMPOUND;
	}
	close(fd);
	return 0;
}
