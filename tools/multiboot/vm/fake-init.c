// Rehearsal guest: stands in for Android's init (/init.real in the ramdisk) and for a
// Linux system's /sbin/init. Reports what it was handed, then powers off.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <unistd.h>

static void show(const char *path, const char *what)
{
	char buf[256];
	FILE *f = fopen(path, "r");

	if (!f)
		return;
	while (fgets(buf, sizeof(buf), f))
		if (!what || strstr(buf, what))
			printf("FAKEINIT   %s: %s", path, buf);
	fclose(f);
}

int main(int argc, char **argv)
{
	int had_proc = access("/proc/mounts", R_OK) == 0, had_dev = access("/dev/null", F_OK) == 0;
	int con, n;

	mkdir("/dev", 0755); mkdir("/proc", 0555); mkdir("/sys", 0555);
	if (!had_dev)
		mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	if (!had_proc)
		mount("proc", "/proc", "proc", 0, NULL);
	if (access("/sys/block", F_OK) < 0)
		mount("sysfs", "/sys", "sysfs", 0, NULL);
	con = open("/dev/console", O_RDWR);
	if (con >= 0) { dup2(con, 0); dup2(con, 1); dup2(con, 2); }
	printf("FAKEINIT start: argv0=%s pid=%d, /proc %s, /dev %s\n", argv[0], getpid(),
	       had_proc ? "handed over" : "mounted here", had_dev ? "handed over" : "mounted here");
	show("/proc/mounts", " / ");
	for (n = 0; n < 8; n++) {
		char p[64], name[80] = "", head[64] = "";
		long long sectors = -1;
		int ro = -1, fd, w;
		FILE *f;

		snprintf(p, sizeof(p), "/sys/block/dm-%d/dm/name", n);
		f = fopen(p, "r");
		if (!f)
			continue;
		if (fgets(name, sizeof(name), f))
			name[strcspn(name, "\n")] = 0;
		fclose(f);
		snprintf(p, sizeof(p), "/sys/block/dm-%d/size", n);
		if ((f = fopen(p, "r"))) { if (fscanf(f, "%lld", &sectors) != 1) sectors = -1; fclose(f); }
		snprintf(p, sizeof(p), "/sys/block/dm-%d/ro", n);
		if ((f = fopen(p, "r"))) { if (fscanf(f, "%d", &ro) != 1) ro = -1; fclose(f); }
		snprintf(p, sizeof(p), "/dev/dm-%d", n);
		fd = open(p, O_RDONLY);
		if (fd >= 0) {
			if (read(fd, head, 40) > 0)
				head[strcspn(head, "\n")] = 0;
			close(fd);
		}
		fd = open(p, O_WRONLY);
		w = fd >= 0;
		if (fd >= 0)
			close(fd);
		printf("FAKEINIT dm-%d name=%s MiB=%lld ro=%d open-for-write=%s head=\"%.40s\"\n", n, name,
		       sectors / 2048, ro, w ? "yes" : strerror(errno), head);
	}
	printf("FAKEINIT DONE\n");
	fflush(stdout);
	sync();
	reboot(RB_POWER_OFF);
	for (;;)
		pause();
}
