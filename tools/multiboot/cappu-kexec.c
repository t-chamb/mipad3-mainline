// cappu-kexec: load a kernel with kexec_file_load(2) and, unless -n is given, reboot into it.
//
//   cappu-kexec [-n] KERNEL INITRD|- CMDLINE
//
// KERNEL is an uncompressed arm64 Image (kexec_file_load on arm64 takes no Image.gz).
// The device tree passed on is the one the running kernel was started with (LK's, with
// /chosen rewritten by the kernel), as docs/boot-chain.md asks of a second stage.
// -n: load only; `cappu-kexec -n ...` followed by `systemctl kexec` lets systemd shut down
// first. Without -n the reboot happens at once (after a sync), as a boot menu needs it.
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <linux/kexec.h>
#include <linux/reboot.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	int load_only = 0, kfd, ifd = -1;
	unsigned long flags = 0;

	if (argc > 1 && !strcmp(argv[1], "-n")) {
		load_only = 1;
		argv++;
		argc--;
	}
	if (argc != 4) {
		fprintf(stderr, "usage: cappu-kexec [-n] KERNEL INITRD|- CMDLINE\n");
		return 2;
	}
	kfd = open(argv[1], O_RDONLY | O_CLOEXEC);
	if (kfd < 0) {
		perror(argv[1]);
		return 1;
	}
	if (strcmp(argv[2], "-")) {
		ifd = open(argv[2], O_RDONLY | O_CLOEXEC);
		if (ifd < 0) {
			perror(argv[2]);
			return 1;
		}
	} else {
		flags |= KEXEC_FILE_NO_INITRAMFS;
	}
	// the length includes the terminating NUL
	if (syscall(SYS_kexec_file_load, kfd, ifd, strlen(argv[3]) + 1, argv[3], flags)) {
		fprintf(stderr, "kexec_file_load: %s\n", strerror(errno));
		return 1;
	}
	if (load_only)
		return 0;
	sync();
	syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, LINUX_REBOOT_CMD_KEXEC, NULL);
	fprintf(stderr, "reboot(KEXEC): %s\n", strerror(errno));
	return 1;
}
