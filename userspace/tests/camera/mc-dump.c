// SPDX-License-Identifier: GPL-2.0
/*
 * mc-dump [/dev/mediaN]: print entities, links (with flags) and the active
 * format of every subdev pad. Read-only (MEDIA_IOC_G_TOPOLOGY, SUBDEV_G_FMT).
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <dirent.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <linux/media.h>
#include <linux/v4l2-subdev.h>

#define MAXN 64

/* Find the /dev node of a character device (Android has no /dev/char) */
static void find_node(unsigned int maj, unsigned int min, char *out, size_t len)
{
	DIR *d = opendir("/dev");
	struct dirent *e;
	struct stat st;
	char p[300];

	while (d && (e = readdir(d))) {
		snprintf(p, sizeof(p), "/dev/%s", e->d_name);
		if (!stat(p, &st) && S_ISCHR(st.st_mode) &&
		    major(st.st_rdev) == maj && minor(st.st_rdev) == min) {
			snprintf(out, len, "%s", p);
			break;
		}
	}
	if (d)
		closedir(d);
}

int main(int argc, char **argv)
{
	struct media_v2_entity ents[MAXN];
	struct media_v2_pad pads[MAXN * 4];
	struct media_v2_link links[MAXN * 4];
	struct media_v2_interface ifs[MAXN];
	struct media_v2_topology t = { 0 };
	const char *dev = argc > 1 ? argv[1] : "/dev/media0";
	int fd = open(dev, O_RDWR);

	if (fd < 0) {
		perror(dev);
		return 1;
	}
	t.ptr_entities = (uintptr_t)ents;
	t.num_entities = MAXN;
	t.ptr_pads = (uintptr_t)pads;
	t.num_pads = MAXN * 4;
	t.ptr_links = (uintptr_t)links;
	t.num_links = MAXN * 4;
	t.ptr_interfaces = (uintptr_t)ifs;
	t.num_interfaces = MAXN;
	if (ioctl(fd, MEDIA_IOC_G_TOPOLOGY, &t) < 0) {
		perror("G_TOPOLOGY");
		return 1;
	}

	for (unsigned int e = 0; e < t.num_entities; e++) {
		char node[64] = "";
		int sfd = -1;

		/* Interface link: interface -> entity */
		for (unsigned int l = 0; l < t.num_links; l++) {
			if ((links[l].flags & MEDIA_LNK_FL_LINK_TYPE) != MEDIA_LNK_FL_INTERFACE_LINK ||
			    links[l].sink_id != ents[e].id)
				continue;
			for (unsigned int i = 0; i < t.num_interfaces; i++) {
				if (ifs[i].id != links[l].source_id)
					continue;
				find_node(ifs[i].devnode.major, ifs[i].devnode.minor,
					  node, sizeof(node));
			}
		}
		printf("entity %u '%s' fn 0x%x %s\n", ents[e].id, ents[e].name,
		       ents[e].function, node);
		if (node[0])
			sfd = open(node, O_RDWR);

		for (unsigned int p = 0; p < t.num_pads; p++) {
			if (pads[p].entity_id != ents[e].id)
				continue;
			printf("  pad %u %s", pads[p].index,
			       pads[p].flags & MEDIA_PAD_FL_SINK ? "sink" : "source");
			if (sfd >= 0) {
				struct v4l2_subdev_format f = {
					.which = V4L2_SUBDEV_FORMAT_ACTIVE,
					.pad = pads[p].index,
				};
				if (!ioctl(sfd, VIDIOC_SUBDEV_G_FMT, &f))
					printf(" fmt %ux%u code 0x%04x field %u cs %u",
					       f.format.width, f.format.height,
					       f.format.code, f.format.field,
					       f.format.colorspace);
			}
			printf("\n");
			for (unsigned int l = 0; l < t.num_links; l++) {
				if ((links[l].flags & MEDIA_LNK_FL_LINK_TYPE) != MEDIA_LNK_FL_DATA_LINK ||
				    links[l].source_id != pads[p].id)
					continue;
				for (unsigned int q = 0; q < t.num_pads; q++) {
					if (pads[q].id != links[l].sink_id)
						continue;
					for (unsigned int x = 0; x < t.num_entities; x++)
						if (ents[x].id == pads[q].entity_id)
							printf("    -> '%s':%u %s%s\n", ents[x].name,
							       pads[q].index,
							       links[l].flags & MEDIA_LNK_FL_ENABLED ? "ENABLED" : "disabled",
							       links[l].flags & MEDIA_LNK_FL_IMMUTABLE ? " IMMUTABLE" : "");
				}
			}
		}
		if (sfd >= 0)
			close(sfd);
	}
	return 0;
}
