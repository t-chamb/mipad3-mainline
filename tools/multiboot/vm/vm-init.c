// Rehearsal guest: PID 1 that runs /rehearse.sh with the console as its output and
// powers the machine off when it ends.
#define _GNU_SOURCE
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

int main(void)
{
	int status = 0;
	pid_t pid;

	mkdir("/dev", 0755); mkdir("/proc", 0555); mkdir("/sys", 0555); mkdir("/tmp", 01777);
	mount("devtmpfs", "/dev", "devtmpfs", 0, NULL);
	mount("proc", "/proc", "proc", 0, NULL);
	mount("sysfs", "/sys", "sysfs", 0, NULL);
	mount("tmpfs", "/tmp", "tmpfs", 0, NULL);
	pid = fork();
	if (pid == 0) {
		int fd = open("/dev/console", O_RDWR);

		dup2(fd, 0); dup2(fd, 1); dup2(fd, 2); if (fd > 2) close(fd);
		setenv("PATH", "/bin:/usr/bin:/sbin", 1);
		execl("/bin/sh", "sh", "/rehearse.sh", (char *)NULL);
		_exit(127);
	}
	waitpid(pid, &status, 0);
	printf("VMINIT: rehearse.sh ended, status %#x\n", status);
	fflush(stdout);
	sync();
	reboot(RB_POWER_OFF);
	for (;;)
		pause();
}
