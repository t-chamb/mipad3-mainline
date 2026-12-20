// SPDX-License-Identifier: GPL-2.0
/*
 * mc-link SOURCE_ENTITY SOURCE_PAD SINK_ENTITY SINK_PAD 0|1 [/dev/mediaN]
 * Enable or disable a media link, entities given by name (MEDIA_IOC_SETUP_LINK).
 * libcamera leaves only the sensor link in use enabled; the bring-up tool's
 * per-camera capture units need both sensor links enabled (the probe default).
 */
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <linux/media.h>

static int entity_id(int fd, const char *name)
{
	struct media_v2_entity ents[64];
	struct media_v2_topology t = { .ptr_entities = (uintptr_t)ents, .num_entities = 64 };

	if (ioctl(fd, MEDIA_IOC_G_TOPOLOGY, &t) < 0)
		return -1;
	for (unsigned int i = 0; i < t.num_entities; i++)
		if (!strcmp(ents[i].name, name))
			return ents[i].id;
	return -1;
}

int main(int argc, char **argv)
{
	struct media_link_desc l = { 0 };
	int fd, src, sink;

	if (argc < 6) {
		fprintf(stderr, "usage: %s SRC SRC_PAD SINK SINK_PAD 0|1 [/dev/mediaN]\n", argv[0]);
		return 2;
	}
	fd = open(argc > 6 ? argv[6] : "/dev/media0", O_RDWR);
	if (fd < 0) {
		perror("open");
		return 1;
	}
	src = entity_id(fd, argv[1]);
	sink = entity_id(fd, argv[3]);
	if (src < 0 || sink < 0) {
		fprintf(stderr, "entity not found\n");
		return 1;
	}
	l.source.entity = src;
	l.source.index = atoi(argv[2]);
	l.sink.entity = sink;
	l.sink.index = atoi(argv[4]);
	l.flags = atoi(argv[5]) ? MEDIA_LNK_FL_ENABLED : 0;
	if (ioctl(fd, MEDIA_IOC_SETUP_LINK, &l) < 0) {
		perror("MEDIA_IOC_SETUP_LINK");
		return 1;
	}
	printf("'%s':%s -> '%s':%s %s\n", argv[1], argv[2], argv[3], argv[4],
	       l.flags ? "enabled" : "disabled");
	close(fd);
	return 0;
}
