// SPDX-License-Identifier: GPL-2.0-only
/*
 * Mi Pad 3 spike init helper, built static for the initramfs.
 *
 *   /init (or cappu-helper run as PID 1)
 *       The whole of init, with no shell involved: mount the pseudo filesystems, start
 *       the dead-man timer, enable charging, then serve the USB serial gadget. toybox sh
 *       as PID 1 re-ran its script from the top every 80 ms (2026-11-22).
 *   cappu-helper deadman SECONDS FLAGFILE
 *       Restart (see below) after SECONDS unless FLAGFILE exists by then.
 *   cappu-helper restart
 *       sync, then a clean reboot(2): the kernel offlines the secondary CPUs first
 *       (which powers their MTCMOS domains down). Falls back to sysrq 'b'.
 *   cappu-helper dump ADDR LEN
 *       Hex dump of LEN bytes of physical (register) space at ADDR, read as 32-bit
 *       words through /dev/mem.
 *   cappu-helper serve TTY
 *       Command server for the host (spike-shell.py): read lines from TTY (raw mode, no
 *       echo) and run each with /bin/sh -c, output to TTY. No interactive shell, no job
 *       control. I/O errors are logged and the tty is reopened.
 *   cappu-helper console TTY PROGRAM [ARG...]
 *       Forever: open TTY as the controlling terminal of a new session, make it
 *       fds 0-2, run PROGRAM; reopen when it exits.
 *   cappu-helper daemon [CONF]
 *       The part of init that a running system needs, as a service of that system
 *       (Ubuntu's cappu-tablet.service): the charger and its guard, the USB gadget and
 *       its network address, then the command server on the serial gadget. CONF:
 *       settings as in /android-boot.conf, default /etc/cappu/helper.conf if present.
 *   cappu-helper alone
 *       Exit 0 unless a charge guard ("cappu-charge") is already running, as it is
 *       when this system was started by the helper as init and inherited its children.
 *
 * As init with a "loader" line, the boot menu lists the boot entries on a volume of
 * their own (the Boot Loader Specification's type #1 files) and starts the chosen one
 * with kexec, with its own kernel, initrd and command line (see loader_boot()).
 *
 * Every failure is logged with its errno to /dev/kmsg, which reaches ramoops, so a
 * broken console or reboot path shows up in the next log.
 */
#include <signal.h>
#include <poll.h>
#include <arpa/inet.h>
#include <dirent.h>
#include <linux/dm-ioctl.h>
#include <linux/fib_rules.h>
#include <linux/falloc.h>
#include <linux/fs.h>
#include <linux/loop.h>
#include <linux/nbd.h>
#include <linux/netlink.h>
#include <linux/rtnetlink.h>
#include <linux/tiocl.h>
#include <linux/watchdog.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <errno.h>
#include <drm/drm.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <linux/kexec.h>
#include <linux/fb.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/reboot.h>
#include <sys/syscall.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/mount.h>
#include <sys/epoll.h>
#include <sys/prctl.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

static int klog_stderr;	/* commands run by a person: the messages on stderr as well */

static void klog(const char *fmt, ...)
{
	char buf[512];
	va_list ap;
	int fd, n;

	n = snprintf(buf, sizeof(buf), "cappu-helper[%d]: ", getpid());
	va_start(ap, fmt);
	n += vsnprintf(buf + n, sizeof(buf) - n, fmt, ap);
	va_end(ap);
	if (n >= (int)sizeof(buf) - 1)
		n = sizeof(buf) - 2;
	buf[n++] = '\n';
	if (klog_stderr) {
		dprintf(2, "%.*s", n, buf);
		return;
	}
	fd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (write(fd, buf, n) < 0)
			dprintf(2, "kmsg write: %s\n", strerror(errno));
		close(fd);
	}
}

static int restart(void)
{
	int fd;

	sync();
	klog("restart: clean reboot");
	reboot(RB_AUTOBOOT);
	klog("restart: reboot(2) failed: %s; trying sysrq", strerror(errno));
	fd = open("/proc/sys/kernel/sysrq", O_WRONLY);
	if (fd >= 0) {
		if (write(fd, "1", 1) != 1)
			klog("restart: enabling sysrq failed: %s", strerror(errno));
		close(fd);
	}
	fd = open("/proc/sysrq-trigger", O_WRONLY);
	if (fd < 0) {
		klog("restart: open sysrq-trigger: %s", strerror(errno));
		return 1;
	}
	if (write(fd, "b", 1) != 1)
		klog("restart: write sysrq-trigger: %s", strerror(errno));
	close(fd);
	return 1;
}

static int dump(unsigned long base, unsigned long len)
{
	unsigned long ps = sysconf(_SC_PAGESIZE);
	unsigned long start = base & ~(ps - 1), off = base - start;
	unsigned long maplen = (off + len + ps - 1) & ~(ps - 1), i;
	volatile uint32_t *p;
	int fd, j;

	fd = open("/dev/mem", O_RDONLY | O_SYNC);
	if (fd < 0) {
		dprintf(2, "open /dev/mem: %s\n", strerror(errno));
		return 1;
	}
	p = mmap(NULL, maplen, PROT_READ, MAP_SHARED, fd, start);
	if (p == MAP_FAILED) {
		dprintf(2, "mmap %#lx: %s\n", start, strerror(errno));
		return 1;
	}
	for (i = 0; i < len; i += 16) {
		printf("%08lx:", base + i);
		for (j = 0; j < 4 && i + 4 * j < len; j++)
			printf(" %08x", p[(off + i) / 4 + j]);
		printf("\n");
	}
	return 0;
}

static int deadman(int seconds, const char *flag)
{
	klog("deadman: reboot in %d s unless %s exists", seconds, flag);
	sleep(seconds);
	if (access(flag, F_OK) == 0) {
		klog("deadman: %s present, host attached, standing down", flag);
		return 0;
	}
	klog("deadman: no host session, restarting (lands in fastboot)");
	return restart();
}

/* Android handover (see android_boot() below) */
#define ANDROID_INIT	"/init.real"
#define ANDROID_CONF	"/android-boot.conf"
#define HELPER_PROC	"/helper-proc"

/*
 * Host-silence watchdog. Every way of losing the tablet so far (a gadget switch that
 * did not come back, a shell command that never ended, a PHY register that made the
 * receiver deaf on 2026-11-23) ended with somebody holding the Power key, because
 * nothing on the tablet noticed that the host could no longer reach it. So: a child
 * that restarts the tablet (into fastboot, where it can always be reached) when no
 * command has arrived on the serial channel for LIMIT seconds. The host keeps a
 * session alive with any command; "@watchdog SECONDS" changes the limit, 0 stops it.
 * The same child holds the SoC's hardware watchdog, so a kernel that hangs is reset
 * as well.
 */
#define HOST_SILENCE_LIMIT	600

static void write_file(const char *path, const char *val);

static struct host_seen {
	volatile int64_t last;		/* CLOCK_MONOTONIC seconds of the last command */
	volatile int64_t limit;		/* seconds of silence allowed, 0 = no limit */
} *host_seen;

static int64_t mono_now(void)
{
	struct timespec ts;

	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec;
}

static void host_was_here(void)
{
	if (host_seen)
		host_seen->last = mono_now();
}

static int watchdog_loop(void)
{
	int wd = open("/dev/watchdog", O_WRONLY | O_CLOEXEC);
	int64_t warned = 0;

	if (wd >= 0) {
		int t = 30;

		if (ioctl(wd, WDIOC_SETTIMEOUT, &t) < 0)
			klog("watchdog: WDIOC_SETTIMEOUT: %s", strerror(errno));
		klog("watchdog: hardware watchdog armed, %d s", t);
	} else {
		klog("watchdog: /dev/watchdog: %s (host-silence check only)", strerror(errno));
	}
	for (;;) {
		int64_t limit = host_seen->limit, quiet = mono_now() - host_seen->last;

		if (wd >= 0)
			ioctl(wd, WDIOC_KEEPALIVE, 0);
		if (limit && quiet > limit) {
			klog("watchdog: no host command for %lld s (limit %lld), restarting",
			     (long long)quiet, (long long)limit);
			/*
			 * Not restart(): its sync() never returns when a block device
			 * has lost its server, which is one of the cases this is for.
			 * A sync that may hang goes to a child; and if reboot(2) hangs
			 * as well (it runs the drivers' shutdown hooks), this process
			 * no longer feeds the hardware watchdog, which then does it.
			 */
			if (fork() == 0) {
				sync();
				_exit(0);
			}
			sleep(3);
			reboot(RB_AUTOBOOT);
			write_file("/proc/sysrq-trigger", "b");
			write_file(HELPER_PROC "/sysrq-trigger", "b");
			for (;;)
				pause();
		} else if (limit && quiet > limit - 60 && warned != host_seen->last) {
			klog("watchdog: no host command for %lld s, restart in under a minute",
			     (long long)quiet);
			warned = host_seen->last;
		}
		sleep(5);
	}
	return 0;
}

static void watchdog_start(void)
{
	pid_t pid;

	host_seen = mmap(NULL, sizeof(*host_seen), PROT_READ | PROT_WRITE,
			 MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (host_seen == MAP_FAILED) {
		host_seen = NULL;
		klog("watchdog: mmap: %s", strerror(errno));
		return;
	}
	host_seen->last = mono_now();
	host_seen->limit = HOST_SILENCE_LIMIT;
	pid = fork();
	if (pid == 0) {
		setsid();
		_exit(watchdog_loop());
	}
}

static int android_mode;	/* the shell child: run commands in init's root */
static int daemon_mode;		/* "cappu-helper daemon": a service, in the system's own root */
static pid_t deadman_pid;	/* stood down once the host serves the block devices */
static int64_t android_handover;	/* when init was started, CLOCK_MONOTONIC seconds */

/*
 * The shell child reaches init's root through a mount of proc that is private to it.
 * That mount must not exist while init switches root: init moves every mount of the
 * old root into the new one and aborts on one that has no directory there ("Unable
 * to move mount at '/helper-proc'", the second boot attempt). So it is made late,
 * well after the switch, in the old root that only this process still sees.
 */
static int helper_proc(void)
{
	if (access(HELPER_PROC "/1/root", F_OK) == 0)
		return 1;
	/*
	 * Not the wall clock: Android sets it from the network, and when the RTC was
	 * ahead (it is after LineageOS 19.1 ran) that step back kept this waiting for
	 * as many days, with a shell that answered nothing (2026-11-26).
	 */
	if (mono_now() - android_handover < 15)
		return 0;
	mkdir(HELPER_PROC, 0555);
	return mount("proc", HELPER_PROC, "proc", 0, NULL) == 0;
}

/*
 * Bytes that arrived on the command channel while a command was running: the start of
 * the next line.
 */
static char pending[8192];
static size_t pending_len, pending_pos;

static ssize_t tty_getc(int fd, char *c)
{
	if (pending_pos < pending_len) {
		*c = pending[pending_pos++];
		if (pending_pos == pending_len)
			pending_pos = pending_len = 0;
		return 1;
	}
	for (;;) {
		ssize_t n = read(fd, c, 1);

		if (n < 0 && errno == EINTR)
			continue;
		return n;
	}
}

/*
 * Run one command line and wait for it. The wait watches the command channel: a Ctrl-C
 * byte (0x03) from the host kills the command's whole process group. Without that a
 * command that never ends takes the shell with it, and only the Power key gets the
 * tablet back: toybox sh deadlocks a pipeline whose middle stage exits early, because
 * it leaks the read end of a pipe into the stage that writes to it (2026-11-22).
 */
static void run_line(int tty, char *line)
{
	pid_t pid = fork();
	int status;

	if (pid < 0) {
		klog("serve: fork: %s", strerror(errno));
		return;
	}
	if (pid == 0) {
		int nul = open("/dev/null", O_RDONLY);

		setpgid(0, 0);
		if (android_mode && helper_proc() && chroot(HELPER_PROC "/1/root") == 0 && chdir("/") == 0 &&
		    access("/system/bin/sh", X_OK) == 0) {
			dup2(nul, 0);
			dup2(tty, 1);
			dup2(tty, 2);
			execl("/system/bin/sh", "sh", "-c", line, (char *)NULL);
		}
		dup2(nul, 0);
		dup2(tty, 1);
		dup2(tty, 2);
		if (nul > 2)
			close(nul);
		if (tty > 2)
			close(tty);
		execl("/bin/sh", "sh", "-c", line, (char *)NULL);
		klog("serve: exec /bin/sh: %s", strerror(errno));
		_exit(127);
	}
	setpgid(pid, pid);
	for (;;) {
		struct pollfd p = { .fd = tty, .events = POLLIN };
		pid_t r = waitpid(pid, &status, WNOHANG);
		char c;

		if (r == pid || (r < 0 && errno != EINTR))
			break;
		if (poll(&p, 1, 20) <= 0)
			continue;
		if (!(p.revents & POLLIN)) {
			usleep(20000);	/* hung up: the outer loop reopens it after the command */
			continue;
		}
		if (read(tty, &c, 1) != 1)
			continue;
		if (c == 3) {
			klog("serve: Ctrl-C from the host, killing: %.80s", line);
			kill(-pid, SIGKILL);
		} else if (pending_len < sizeof(pending)) {
			pending[pending_len++] = c;
		}
	}
	while (waitpid(-1, NULL, WNOHANG) > 0)
		;
}

/*
 * "@recv SIZE TARGET" on the command channel: take SIZE raw bytes from the host and
 * write them to TARGET, so that a new image never has to go through the bootloader's
 * fastboot download (which sometimes hangs for good in the middle of a transfer).
 * TARGET is "recovery" (the eMMC partition of that name, found by its GPT label) or a
 * file under /tmp; nothing else is accepted. Replies "READY", then after the data one
 * line with the CRC-32 of what was received and of what reads back from the target.
 */
static uint32_t crc32_update(uint32_t crc, const unsigned char *p, size_t n)
{
	static uint32_t table[256];
	size_t i;
	int k;

	if (!table[1])
		for (i = 0; i < 256; i++) {
			uint32_t c = i;

			for (k = 0; k < 8; k++)
				c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
			table[i] = c;
		}
	crc = ~crc;
	for (i = 0; i < n; i++)
		crc = table[(crc ^ p[i]) & 0xff] ^ (crc >> 8);
	return ~crc;
}

/*
 * ROOT is "" while the helper is the whole system, and init's root (reached through the
 * helper's private proc mount) once Android runs: the helper's own /sys and /dev are
 * unmounted at the handover, and Android keeps block device nodes in /dev/block.
 */
static int partition_by_name(const char *root, const char *name, char *dev, size_t len)
{
	char sys[128];
	DIR *d;
	struct dirent *e;
	int found = 0;

	snprintf(sys, sizeof(sys), "%s/sys/class/block", root);
	d = opendir(sys);
	if (!d)
		return 0;
	while (!found && (e = readdir(d))) {
		char path[400], line[128], want[80];
		FILE *f;

		if (strncmp(e->d_name, "mmcblk0p", 8))
			continue;
		snprintf(path, sizeof(path), "%s/%s/uevent", sys, e->d_name);
		snprintf(want, sizeof(want), "PARTNAME=%s\n", name);
		f = fopen(path, "r");
		if (!f)
			continue;
		while (fgets(line, sizeof(line), f))
			if (!strcmp(line, want)) {
				snprintf(dev, len, "%s/dev/%s%s", root, *root ? "block/" : "",
					 e->d_name);
				found = 1;
			}
		fclose(f);
	}
	closedir(d);
	return found;
}

static void recv_file(int tty, const char *args)
{
	static unsigned char buf[65536];
	char target[64] = "", dev[300] = "";
	unsigned long size = 0, got = 0;
	uint32_t crc = 0, crc_back = 0;
	int out;

	if (sscanf(args, "%lu %63s", &size, target) != 2 || !size || size > (768ul << 20)) {
		dprintf(tty, "recv: usage: @recv SIZE recovery|/tmp/FILE (at most 768 MiB)\n");
		return;
	}
	if (!strcmp(target, "recovery")) {
		const char *root = android_mode && helper_proc() ? HELPER_PROC "/1/root" : "";

		if (!partition_by_name(root, "recovery", dev, sizeof(dev))) {
			dprintf(tty, "recv: no partition named recovery\n");
			return;
		}
	} else if (!strncmp(target, "/tmp/", 5) && !strstr(target, "..")) {
		snprintf(dev, sizeof(dev), "%s", target);
	} else {
		dprintf(tty, "recv: target %s not allowed\n", target);
		return;
	}
	out = open(dev, O_WRONLY | O_CREAT, 0600);
	if (out < 0) {
		dprintf(tty, "recv: open %s: %s\n", dev, strerror(errno));
		return;
	}
	klog("recv: %lu bytes to %s", size, dev);
	dprintf(tty, "READY\n");

	while (got < size) {
		size_t want = size - got < sizeof(buf) ? size - got : sizeof(buf);
		ssize_t n = read(tty, buf, want), w = 0;

		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			klog("recv: read: %s after %lu bytes", n < 0 ? strerror(errno) : "EOF", got);
			close(out);
			return;
		}
		crc = crc32_update(crc, buf, n);
		while (w < n) {
			ssize_t x = write(out, buf + w, n - w);

			if (x <= 0) {
				dprintf(tty, "recv: write %s: %s\n", dev, strerror(errno));
				close(out);
				return;
			}
			w += x;
		}
		got += n;
	}
	fsync(out);
	close(out);

	/* read it back through a fresh descriptor, past the page cache where possible */
	out = open(dev, O_RDONLY);
	if (out >= 0) {
		posix_fadvise(out, 0, 0, POSIX_FADV_DONTNEED);
		for (got = 0; got < size; ) {
			size_t want = size - got < sizeof(buf) ? size - got : sizeof(buf);
			ssize_t n = read(out, buf, want);

			if (n <= 0)
				break;
			crc_back = crc32_update(crc_back, buf, n);
			got += n;
		}
		close(out);
	}
	klog("recv: done, crc %08x, read back %08x", crc, crc_back);
	dprintf(tty, "recv: %lu bytes to %s, crc32 %08x, read back %08x\n", size, dev, crc,
		crc_back);
}

static int gadget_net_test(void);
static void usbhost_command(int tty, const char *arg);

static int serve(const char *tty)
{
	static char line[8192];

	for (;;) {
		struct termios tio;
		size_t len = 0;
		unsigned long lines = 0;
		int fd = open(tty, O_RDWR | O_NOCTTY);

		if (fd < 0 && android_mode) {
			/* our /dev is gone; the node is in init's /dev, or made here */
			char alt[96];

			helper_proc();
			snprintf(alt, sizeof(alt), HELPER_PROC "/1/root%s", tty);
			fd = open(alt, O_RDWR | O_NOCTTY);
			if (fd < 0) {
				unsigned int maj = 0, min = 0;
				FILE *f = fopen("/sys/class/tty/ttyGS0/dev", "r");

				if (!f)
					f = fopen(HELPER_PROC "/1/root/sys/class/tty/ttyGS0/dev", "r");
				if (f) {
					if (fscanf(f, "%u:%u", &maj, &min) == 2) {
						mknod("/ttyGS0-helper", S_IFCHR | 0600, makedev(maj, min));
						fd = open("/ttyGS0-helper", O_RDWR | O_NOCTTY);
					}
					fclose(f);
				}
			}
		}
		if (fd < 0) {
			klog("serve: open %s: %s", tty, strerror(errno));
			sleep(1);
			continue;
		}
		if (tcgetattr(fd, &tio) == 0) {
			cfmakeraw(&tio);
			tio.c_cc[VMIN] = 1;
			tio.c_cc[VTIME] = 0;
			if (tcsetattr(fd, TCSANOW, &tio) < 0)
				klog("serve: tcsetattr: %s", strerror(errno));
		} else {
			klog("serve: tcgetattr: %s", strerror(errno));
		}
		klog("serve: %s open, waiting for commands", tty);
		for (;;) {
			char c;
			ssize_t n = tty_getc(fd, &c);

			if (n <= 0) {
				klog("serve: read %s: %s (after %lu commands)", tty,
				     n < 0 ? strerror(errno) : "end of file", lines);
				break;
			}
			if (c == '\r')
				continue;
			if (c == 3) {		/* Ctrl-C with nothing running: drop the line */
				len = 0;
				continue;
			}
			if (c != '\n') {
				if (len < sizeof(line) - 1)
					line[len++] = c;
				continue;
			}
			line[len] = 0;
			len = 0;
			if (!line[0])
				continue;
			if (!lines++)
				klog("serve: first command received");
			host_was_here();
			if (!strncmp(line, "@watchdog ", 10)) {
				if (host_seen) {
					host_seen->limit = atoll(line + 10);
					dprintf(fd, "watchdog: host-silence limit %lld s\n",
						(long long)host_seen->limit);
				} else {
					dprintf(fd, "watchdog: not running\n");
				}
			} else if (!strncmp(line, "@recv ", 6)) {
				recv_file(fd, line + 6);
			} else if (!strcmp(line, "@gadget-net")) {
				/*
				 * The serial gadget cannot be unbound while its tty is open
				 * (gserial_free_line() waits for the last close), and this
				 * process is the one that has it open.
				 */
				close(fd);
				fd = -1;
				gadget_net_test();
				break;		/* reopen the tty of whichever gadget is there now */
			} else if (!strncmp(line, "@usb-host", 9) && (!line[9] || line[9] == ' ')) {
				usbhost_command(fd, line + 9);
			} else {
				run_line(fd, line);
			}
		}
		if (fd >= 0)
			close(fd);
		sleep(1);
	}
	return 0;
}

static int console(const char *tty, char **argv)
{
	for (;;) {
		pid_t pid = fork();

		if (pid < 0) {
			klog("console: fork: %s", strerror(errno));
			sleep(1);
			continue;
		}
		if (pid == 0) {
			int fd;

			if (setsid() < 0)
				klog("console: setsid: %s", strerror(errno));
			fd = open(tty, O_RDWR | O_NOCTTY);
			if (fd < 0) {
				klog("console: open %s: %s", tty, strerror(errno));
				_exit(1);
			}
			if (ioctl(fd, TIOCSCTTY, 1) < 0)
				klog("console: TIOCSCTTY %s: %s", tty, strerror(errno));
			dup2(fd, 0);
			dup2(fd, 1);
			dup2(fd, 2);
			if (fd > 2)
				close(fd);
			if (write(1, "\r\ncappu spike shell\r\n", 21) < 0)
				klog("console: write %s: %s", tty, strerror(errno));
			execv(argv[0], argv);
			klog("console: exec %s: %s", argv[0], strerror(errno));
			_exit(1);
		}
		{
			int status = 0;

			waitpid(pid, &status, 0);
			klog("console: %s session ended (status %#x), reopening", tty, status);
		}
		sleep(1);
	}
}

/*
 * USB-C. Nothing in this kernel drives the TUSB320 (i2c@11013000, address 0x47), and a
 * USB-C host port only supplies VBUS once it sees the tablet's Rd on a CC line.
 *
 * The stock (LineageOS) driver can leave the chip unusable for whoever boots next: its
 * shutdown hook reselects UFP, the detach interrupt that causes runs the driver's
 * "back to DRP" sequence in the IRQ thread, and that sequence sets DISABLE_RD_RP
 * (register 0x45 bit 2), sleeps 100 ms and only then clears it. The restart wins the
 * race, the chip stays powered through the reset and keeps Rd/Rp off: the host sees
 * nothing on CC and the tablet runs on battery (found 2026-11-22: reg45 = 0x04, both CC
 * lines reported as an audio accessory, no VBUS; clearing the bit and restarting
 * detection brought VBUS back at once).
 *
 * So: re-enable the terminations, select UFP (this board cannot source VBUS anyway) and
 * restart attach detection. The mode only changes while unattached, so drop the CC
 * terminations around the write with DISABLE_TERM (the stock sequence for this chip).
 *   reg 0x08 bits 5:4  current advertised by the host: 0 default, 1 1.5 A, 3 3 A
 *   reg 0x09 bits 7:6  attached state: 0 none, 1 source, 2 sink, 3 accessory;
 *            bit 4     interrupt, write 1 to clear
 *   reg 0x0a bits 5:4  MODE_SELECT: 0 PORT pin, 1 UFP, 2 DFP, 3 DRP; bit 0 DISABLE_TERM
 *   reg 0x45 bit 2     DISABLE_RD_RP
 */
#define TUSB320_ADDR	0x47
#define CHARGER		"/sys/class/power_supply/bq24190-charger/"
#define GAUGE		"/sys/class/power_supply/bq27520-0/"

static int i2c_bus_for(const char *of_suffix)
{
	DIR *d = opendir("/sys/bus/i2c/devices");
	size_t want = strlen(of_suffix);
	struct dirent *e;
	int bus = -1;

	if (!d)
		return -1;
	while ((e = readdir(d))) {
		char path[300], link[300];
		ssize_t n;

		if (strncmp(e->d_name, "i2c-", 4))
			continue;
		snprintf(path, sizeof(path), "/sys/bus/i2c/devices/%s/of_node", e->d_name);
		n = readlink(path, link, sizeof(link) - 1);
		if (n < (ssize_t)want)
			continue;
		link[n] = 0;
		if (!strcmp(link + n - want, of_suffix))
			bus = atoi(e->d_name + 4);
	}
	closedir(d);
	return bus;
}

static int i2c_rd(int fd, int addr, int reg)
{
	unsigned char r = reg, v = 0;
	struct i2c_msg m[2] = {
		{ .addr = addr, .len = 1, .buf = &r },
		{ .addr = addr, .flags = I2C_M_RD, .len = 1, .buf = &v },
	};
	struct i2c_rdwr_ioctl_data x = { .msgs = m, .nmsgs = 2 };

	return ioctl(fd, I2C_RDWR, &x) < 0 ? -errno : v;
}

static int i2c_wr(int fd, int addr, int reg, int val)
{
	unsigned char b[2] = { reg, val };
	struct i2c_msg m = { .addr = addr, .len = 2, .buf = b };
	struct i2c_rdwr_ioctl_data x = { .msgs = &m, .nmsgs = 1 };

	return ioctl(fd, I2C_RDWR, &x) < 0 ? -errno : 0;
}

static int read_int_file(const char *path)
{
	char buf[16] = "";
	int fd = open(path, O_RDONLY);

	if (fd < 0)
		return -1;
	if (read(fd, buf, sizeof(buf) - 1) < 0)
		buf[0] = 0;
	close(fd);
	return buf[0] ? atoi(buf) : -1;
}

static void write_file(const char *path, const char *val)
{
	int fd = open(path, O_WRONLY);

	if (fd < 0 || write(fd, val, strlen(val)) < 0)
		klog("init: write %s to %s: %s", val, path, strerror(errno));
	if (fd >= 0)
		close(fd);
}

/* Returns the current the host advertises (reg 0x08 bits 5:4) once attached as a sink,
 * or -1 if the tablet is not a sink on a live port. */
static int usbc_sink(void)
{
	int bus = i2c_bus_for("/i2c@11013000");
	int r8, r9, ra, r45, fd, i;
	char dev[32];

	if (bus < 0) {
		klog("usbc: no i2c adapter for i2c@11013000");
		return -1;
	}
	snprintf(dev, sizeof(dev), "/dev/i2c-%d", bus);
	fd = open(dev, O_RDWR);
	if (fd < 0) {
		klog("usbc: open %s: %s", dev, strerror(errno));
		return -1;
	}
	r8 = i2c_rd(fd, TUSB320_ADDR, 0x08);
	r9 = i2c_rd(fd, TUSB320_ADDR, 0x09);
	ra = i2c_rd(fd, TUSB320_ADDR, 0x0a);
	r45 = i2c_rd(fd, TUSB320_ADDR, 0x45);
	if (r8 < 0 || r9 < 0 || ra < 0 || r45 < 0) {
		klog("usbc: tusb320 not answering on %s: %s", dev, strerror(-ra));
		close(fd);
		return -1;
	}
	klog("usbc: found reg8=%#04x reg9=%#04x regA=%#04x reg45=%#04x, charger pg_stat=%d%s",
	     r8, r9, ra, r45, read_int_file(CHARGER "f_pg_stat"),
	     r45 & 4 ? " -- CC terminations disabled (stock driver shutdown race)" : "");

	if ((r45 & 4) || ((ra >> 4) & 3) != 1 || (r9 >> 6) != 2) {
		i2c_wr(fd, TUSB320_ADDR, 0x45, r45 & ~4);
		i2c_wr(fd, TUSB320_ADDR, 0x0a, (ra & 0xc0) | 0x11);
		usleep(300000);
		i2c_wr(fd, TUSB320_ADDR, 0x0a, (ra & 0xc0) | 0x10);
		for (i = 0; i < 30; i++) {
			usleep(100000);
			r9 = i2c_rd(fd, TUSB320_ADDR, 0x09);
			if (r9 >= 0 && (r9 >> 6) == 2)
				break;
		}
		usleep(300000);		/* VBUS and the charger's input detection */
	}
	if (r9 >= 0)
		i2c_wr(fd, TUSB320_ADDR, 0x09, (r9 & 0x07) | 0x10);
	/*
	 * The advertised current is only valid some time after the attach (it read 0,
	 * "default", right after one on 2026-11-22 and 3 A a moment later): give it up
	 * to a second to show more than the default.
	 */
	for (i = 0; i < 10; i++) {
		r8 = i2c_rd(fd, TUSB320_ADDR, 0x08);
		if (r8 < 0 || ((r8 >> 4) & 3))
			break;
		usleep(100000);
	}
	klog("usbc: now   reg8=%#04x reg9=%#04x regA=%#04x reg45=%#04x, charger pg_stat=%d",
	     r8, r9, i2c_rd(fd, TUSB320_ADDR, 0x0a), i2c_rd(fd, TUSB320_ADDR, 0x45),
	     read_int_file(CHARGER "f_pg_stat"));
	close(fd);
	return r8 >= 0 && r9 >= 0 && (r9 >> 6) == 2 ? (r8 >> 4) & 3 : -1;
}

/*
 * Charging. LK hands over with charging off and 512 mA / 500 mA limits, and the charger
 * is not reset (see disable-reset in the DTS), so switch it on and take what the port
 * offers on CC: the charger only knows USB 2.0 detection, which says 500 mA on a host.
 *
 * LK also leaves the input voltage floor (VINDPM) at 4.60 V, where the chip's own
 * default is 4.36 V. The chip takes only as much current as keeps its input above
 * the floor, and through a cable or a plug with some resistance that is little: on
 * 2026-11-26 the path measured 1.2 ohm, the tablet got 0.4 A of the 2 A it was
 * allowed and ran its battery down under load. Every 160 mV of floor was worth
 * 0.13 A there.
 */
#define VINDPM_4V36	"6"		/* 3.88 V + 6 * 80 mV */
static void charger_setup(int advertised)
{
	const char *iin = NULL, *ichg = NULL;

	write_file(CHARGER "charge_type", "Fast");
	write_file(CHARGER "f_vindpm", VINDPM_4V36);
	if (advertised == 3) {			/* 3 A port */
		iin = "2000000";
		ichg = "2048000";
	} else if (advertised == 1) {		/* 1.5 A port */
		iin = "1500000";
		ichg = "1536000";
	}
	if (iin) {
		write_file(CHARGER "input_current_limit", iin);
		write_file(CHARGER "constant_charge_current", ichg);
	}
	klog("charger: port advertises %s; input limit %d uA, charge current %d uA",
	     advertised == 3 ? "3 A" : advertised == 1 ? "1.5 A" :
	     advertised < 0 ? "nothing (not attached as a sink)" : "default USB current",
	     read_int_file(CHARGER "input_current_limit"),
	     read_int_file(CHARGER "constant_charge_current"));
}

/*
 * The guard below outlives the handover to Android, whose init takes /sys and /dev
 * along into its own root: the paths are gone from here then, descriptors opened
 * before stay good. A sysfs attribute read at offset 0 is a fresh reading.
 */
static int attr_get(int fd)
{
	char buf[16] = "";

	if (fd < 0 || pread(fd, buf, sizeof(buf) - 1, 0) <= 0)
		return -1;
	return atoi(buf);
}

static void attr_put(int fd, const char *val)
{
	if (fd >= 0 && pwrite(fd, val, strlen(val), 0) < 0)
		klog("charger: write %s: %s", val, strerror(errno));
}

/* what the port advertises, as usbc_sink() returns it, without touching the controller */
static int usbc_advertised(int tusb)
{
	int r8 = i2c_rd(tusb, TUSB320_ADDR, 0x08), r9 = i2c_rd(tusb, TUSB320_ADDR, 0x09);

	return r8 >= 0 && r9 >= 0 && (r9 >> 6) == 2 ? (r8 >> 4) & 3 : -1;
}

/*
 * USB host mode: "@usb-host SECONDS [restart]" on the command channel.
 *
 * The port's role is the kernel's business: the mtu3 role switch, set by usb-conn-gpio
 * from the TUSB320's ID output (GPIO16), which also switches the charger's 5 V boost
 * onto VBUS. But the TUSB320 only pulls ID low when it has attached as a source, and
 * this program keeps it in UFP mode, where it never does. So the port stays the
 * peripheral it has always been until somebody asks here. Then the chip is a
 * dual-role port that prefers the sink side (DRP with Try.SNK, what the stock kernel
 * runs all the time) for SECONDS, and after that it is put back, whatever is plugged
 * in, by a process on the tablet that needs nothing from the host: with the port a
 * host, or the cable out, there is no host to ask.
 *
 * The standing rule (2026-11-22, 2026-11-23): nothing changes the only link to the
 * host without undoing itself. Closing the window:
 *   1. TUSB320 back to UFP: the chip detaches, ID goes high, the kernel returns to the
 *      device role and switches the boost off;
 *   2. the role is written to the role switch as well if it has not followed, and the
 *      boost is switched off at the charger if it is still on;
 *   3. with VBUS on the port, the host gets 30 s to configure the gadget; if it does
 *      not, the gadget is disconnected and connected again (soft_connect, not an
 *      unbind: that can block for good while the serial port is open) and it gets
 *      30 s more;
 *   4. with "restart" given, the tablet restarts if the host is still not there. For
 *      tests that end with a computer on the cable only: a wall charger has VBUS too.
 * A reset on the way (watchdog, panic) ends in usbc_sink() at the next boot, which
 * selects UFP again; the chip keeps its mode through a reset. And the charge guard, a
 * process of its own, holds the same line at every round whenever no window is open (see
 * usbhost_default()): UFP, role "device", boost off. That covers a window process that
 * died, an ID line that reads low by itself, and anything else that writes to the
 * role switch.
 *
 * Refused with the root filesystem on this very link (the tethered boot), and when
 * the host-silence watchdog would fire before the window is over. "@usb-host 0"
 * closes an open window at once, "@usb-host" alone says what is open.
 *
 * For somebody holding the tablet there is no command channel: host mode in normal
 * use is a setting, persist.vendor.cappu.usbhost=1, see usbhost_wanted() and
 * usbhost_default(). With it the chip is a dual-role port for as long as Android is
 * up, and a window is neither needed nor opened.
 *
 * Every step goes to the kernel log and to a file: while the port is a host these are
 * the only witnesses, and under Android the kernel log is gone in a few minutes.
 */
#define UH_LOG		"/data/local/tmp/usb-host.log"	/* /tmp/usb-host.log in the spike */
#define UH_MODE_UFP	0x10	/* MODE_SELECT 1 */
#define UH_MODE_DRP	0x32	/* MODE_SELECT 3 with SOURCE_PREF 1, Try.SNK */

static struct usbhost {
	volatile int64_t deadline;	/* CLOCK_MONOTONIC seconds */
	volatile pid_t pid;		/* the process that has the window open, 0 = none */
	volatile int cancelled;		/* "@usb-host 0" */
	volatile int tethered;		/* nbd_root, where the charge guard can see it */
} *usbhost;
static int nbd_root;			/* the root filesystem comes over this port */
static const char *uh_root = "";	/* where /sys and /dev are: init's root under Android */
static int uh_logfd = -1, uh_kmsg = -1;

/* before the first fork that is to see it: the charge guard reads it too */
static void usbhost_init(void)
{
	if (usbhost)
		return;
	usbhost = mmap(NULL, sizeof(*usbhost), PROT_READ | PROT_WRITE,
		       MAP_SHARED | MAP_ANONYMOUS, -1, 0);
	if (usbhost == MAP_FAILED)
		usbhost = NULL;
}

static int uh_open(const char *path, int flags)
{
	char full[400];

	snprintf(full, sizeof(full), "%s%s", uh_root, path);
	return open(full, flags | O_CLOEXEC, 0644);
}

/* not klog(): this program's own /dev is empty once Android's init runs */
__attribute__((format(printf, 1, 2)))
static void uh_log(const char *fmt, ...)
{
	char buf[400];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (uh_kmsg < 0)
		uh_kmsg = uh_open("/dev/kmsg", O_WRONLY);
	if (uh_kmsg >= 0 && dprintf(uh_kmsg, "cappu-helper[%d]: usb-host: %s\n", getpid(), buf) < 0)
		uh_kmsg = -1;
	if (uh_logfd >= 0)
		dprintf(uh_logfd, "[%6lld] %s\n", (long long)mono_now(), buf);
}

/* the first line of a file; "" if there is none to be had */
static const char *uh_get(const char *path, char *buf, size_t len)
{
	int fd = uh_open(path, O_RDONLY);
	ssize_t n = fd < 0 ? 0 : read(fd, buf, len - 1);

	if (fd >= 0)
		close(fd);
	buf[n > 0 ? n : 0] = 0;
	buf[strcspn(buf, "\n")] = 0;
	return buf;
}

static int uh_put(const char *path, const char *val)
{
	int fd = uh_open(path, O_WRONLY), ret = 0;

	if (fd < 0)
		return -errno;
	if (write(fd, val, strlen(val)) < 0)
		ret = -errno;
	close(fd);
	return ret;
}

/* the (one) device of a class: "/sys/class/udc" gives "/sys/class/udc/11271000.usb" */
static int uh_class_dev(const char *cls, char *out, size_t len)
{
	char dir[400];
	struct dirent *e;
	DIR *d;

	out[0] = 0;
	snprintf(dir, sizeof(dir), "%s%s", uh_root, cls);
	d = opendir(dir);
	while (d && (e = readdir(d)))
		if (e->d_name[0] != '.')
			snprintf(out, len, "%s/%.100s", cls, e->d_name);
	if (d)
		closedir(d);
	return out[0] ? 0 : -1;
}

/* the TUSB320's bus, as usbc_sink() finds it, in whichever root has /sys and /dev */
static int uh_tusb_open(void)
{
	static const char want[] = "/i2c@11013000";
	char path[400], link[300], dev[32];
	unsigned int maj = 0, min = 0;
	struct dirent *e;
	int bus = -1, fd;
	DIR *d;

	snprintf(path, sizeof(path), "%s/sys/bus/i2c/devices", uh_root);
	d = opendir(path);
	while (d && (e = readdir(d))) {
		ssize_t n;

		if (strncmp(e->d_name, "i2c-", 4))
			continue;
		snprintf(path, sizeof(path), "%s/sys/bus/i2c/devices/%.20s/of_node", uh_root, e->d_name);
		n = readlink(path, link, sizeof(link) - 1);
		if (n < (ssize_t)sizeof(want) - 1)
			continue;
		link[n] = 0;
		if (!strcmp(link + n - (sizeof(want) - 1), want))
			bus = atoi(e->d_name + 4);
	}
	if (d)
		closedir(d);
	if (bus < 0)
		return -1;
	snprintf(path, sizeof(path), "/dev/i2c-%d", bus);
	fd = uh_open(path, O_RDWR);
	if (fd >= 0)
		return fd;
	/* no node in that /dev: make one in this program's own root */
	snprintf(path, sizeof(path), "/sys/class/i2c-dev/i2c-%d/dev", bus);
	if (sscanf(uh_get(path, dev, sizeof(dev)), "%u:%u", &maj, &min) != 2)
		return -1;
	mknod("/i2c-usb-host", S_IFCHR | 0600, makedev(maj, min));
	return open("/i2c-usb-host", O_RDWR | O_CLOEXEC);
}

/*
 * MODE_SELECT and SOURCE_PREF, with the terminations off around the change: the data
 * sheet's sequence, valid while attached as well, and what usbc_sink() does. The far
 * end sees a detach. A chip left with DISABLE_TERM set shows no Rd, and a USB-C host
 * then supplies no VBUS: the write that clears it is repeated until it reads back.
 * Returns 1 when the mode is in but SOURCE_PREF did not take.
 */
static int uh_tusb_mode(int fd, int mode)
{
	int ra = i2c_rd(fd, TUSB320_ADDR, 0x0a), r45 = i2c_rd(fd, TUSB320_ADDR, 0x45);
	int deb = ra & 0xc0, i;

	if (ra < 0)
		return ra;
	if (r45 >= 0 && (r45 & 4))
		i2c_wr(fd, TUSB320_ADDR, 0x45, r45 & ~4);
	i2c_wr(fd, TUSB320_ADDR, 0x0a, deb | mode | 0x01);
	usleep(300000);
	for (i = 0; i < 10; i++) {
		i2c_wr(fd, TUSB320_ADDR, 0x0a, deb | mode);
		ra = i2c_rd(fd, TUSB320_ADDR, 0x0a);
		if (ra >= 0 && (ra & 0x31) == (mode & 0x31))
			return (ra & 0x06) != (mode & 0x06);
		usleep(50000);
	}
	return -EIO;
}

/* what is on the bus, and the disks, in one line */
static void uh_snapshot(char *out, size_t len)
{
	char dir[400], path[120], vid[8], pid[8], name[40];
	struct dirent *e;
	size_t n = 0;
	DIR *d;

	out[0] = 0;
	snprintf(dir, sizeof(dir), "%s/sys/bus/usb/devices", uh_root);
	d = opendir(dir);
	while (d && (e = readdir(d))) {
		if (e->d_name[0] == '.' || strchr(e->d_name, ':') || !strncmp(e->d_name, "usb", 3))
			continue;	/* not the interfaces, not the root hubs */
		snprintf(path, sizeof(path), "/sys/bus/usb/devices/%.40s/idVendor", e->d_name);
		uh_get(path, vid, sizeof(vid));
		snprintf(path, sizeof(path), "/sys/bus/usb/devices/%.40s/idProduct", e->d_name);
		uh_get(path, pid, sizeof(pid));
		snprintf(path, sizeof(path), "/sys/bus/usb/devices/%.40s/product", e->d_name);
		uh_get(path, name, sizeof(name));
		if (n < len)
			n += snprintf(out + n, len - n, " %.40s[%s:%s %s]", e->d_name, vid, pid, name);
	}
	if (d)
		closedir(d);
	snprintf(dir, sizeof(dir), "%s/sys/block", uh_root);
	d = opendir(dir);
	while (d && (e = readdir(d)))
		if (!strncmp(e->d_name, "sd", 2) && n < len)
			n += snprintf(out + n, len - n, " disk %.20s", e->d_name);
	if (d)
		closedir(d);
}

static int uh_wait_configured(const char *udc, int seconds)
{
	char path[260], st[32];
	int i;

	snprintf(path, sizeof(path), "%.200s/state", udc);
	for (i = 0; i < seconds * 10; i++) {
		if (!strncmp(uh_get(path, st, sizeof(st)), "configured", 10))
			return 1;
		usleep(100000);
	}
	return 0;
}

/*
 * The boost must not stay on with the port a device. The kernel switches it with the
 * role; this is for when it has not: REG01[5:4] back to charging (1), or to neither
 * (0) outside the temperature range in which the charge guard lets the battery charge.
 */
static void uh_boost_off(void)
{
	char b[8];
	int t, ok;

	if (atoi(uh_get(CHARGER "f_chg_config", b, sizeof(b))) < 2)
		return;
	t = atoi(uh_get(GAUGE "temp", b, sizeof(b)));
	ok = uh_put(CHARGER "f_chg_config", t > 0 && t < 450 ? "1" : "0");
	uh_log("the charger's boost was still on: switched off there (%d)", ok);
}

/*
 * Host mode in normal use. init.cappu.rc turns persist.vendor.cappu.usbhost into one
 * character in a file in Android's /dev: "1" once the system is up with the property
 * at 1, "0" when the property goes to 0 and before every shutdown or restart. Read
 * through init's root, which is there some 15 s after the handover.
 *   1: the port may become a host whenever something is plugged in that wants one;
 *   0: it may not (and the file UH_ACK tells init when the chip is back in UFP mode);
 *  -1: no such file: the property was never set, Android is not up, this is the
 *      spike, or the root filesystem is on this port. Everything as it always was.
 */
#define UH_CTL_FILE	"/dev/cappu-usbhost"
#define UH_CTL	(daemon_mode ? UH_CTL_FILE : HELPER_PROC "/1/root" UH_CTL_FILE)
#define UH_ACK	(daemon_mode ? UH_CTL_FILE ".ufp" : HELPER_PROC "/1/root" UH_CTL_FILE ".ufp")

static int usbhost_wanted(void)
{
	char c = 0;
	int fd;

	if (!usbhost || usbhost->tethered)
		return -1;
	/* a service of the running system is in its root already */
	if (daemon_mode)
		goto read;
	/*
	 * The way into init's root is a mount of proc that nobody has made unless a
	 * command came in over the serial port (helper_proc()), and that must not
	 * exist while init switches root. This process was started before the
	 * handover and does not know when that was: well into the boot is late enough.
	 */
	if (access(HELPER_PROC "/1/root", F_OK) != 0) {
		if (mono_now() < 45)
			return -1;
		mkdir(HELPER_PROC, 0555);
		if (mount("proc", HELPER_PROC, "proc", 0, NULL) < 0)
			return -1;
	}
read:
	fd = open(UH_CTL, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	if (read(fd, &c, 1) != 1)
		c = 0;
	close(fd);
	return c == '1';
}

/* in a child of the command server; tty is only for the first answer */
static int usbhost_window(int tty, int seconds, int restart_if_lost)
{
	char role_path[200], udc[200], path[260], role[16], last_role[16] = "";
	char id[9], b1[8], b2[8], b3[8], snap[400], last_snap[400] = "";
	int fd, r9, ra, st, last_st = -1, i, errors = 0, lone_src = 0, lone_host = 0, ok;

	setsid();
	signal(SIGHUP, SIG_IGN);
	signal(SIGINT, SIG_IGN);
	signal(SIGTERM, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	uh_root = android_mode ? HELPER_PROC "/1/root" : "";
	usbhost->pid = getpid();

	/* everything that is needed to get back, before anything is changed */
	if (uh_class_dev("/sys/class/usb_role", role_path, sizeof(role_path) - 8) < 0) {
		dprintf(tty, "usb-host: no role switch in this kernel (CONFIG_USB_MTU3_DUAL_ROLE, dr_mode otg); nothing changed\n");
		usbhost->pid = 0;
		return 1;
	}
	strcat(role_path, "/role");
	uh_class_dev("/sys/class/udc", udc, sizeof(udc));
	fd = uh_tusb_open();
	ra = fd < 0 ? -1 : i2c_rd(fd, TUSB320_ADDR, 0x0a);
	if (ra < 0) {
		dprintf(tty, "usb-host: cannot reach the TUSB320; nothing changed\n");
		usbhost->pid = 0;
		return 1;
	}
	if (strcmp(uh_get(role_path, role, sizeof(role)), "device")) {
		dprintf(tty, "usb-host: the role is \"%s\", not \"device\"; nothing changed\n", role);
		usbhost->pid = 0;
		return 1;
	}
	uh_logfd = uh_open(android_mode ? UH_LOG : "/tmp/usb-host.log", O_WRONLY | O_CREAT | O_APPEND);
	/*
	 * No sleep with the window open: the deadline is on a clock that stands still
	 * while the system sleeps. The lock runs out by itself (nanoseconds) should this
	 * process not live to release it.
	 */
	snprintf(path, sizeof(path), "cappu-usb-host %d000000000", seconds + 150);
	uh_put("/sys/power/wake_lock", path);
	dprintf(tty, "usb-host: open for %d s%s; the link drops for a moment now, and again at the end. Log: %s\n",
		seconds, restart_if_lost ? ", restart if the host is not back after it" : "",
		android_mode ? UH_LOG : "/tmp/usb-host.log");
	close(tty);

	for (i = 0; i < 8; i++) {	/* "TUSB320" backwards from register 7 */
		int c = i2c_rd(fd, TUSB320_ADDR, 7 - i);

		id[i] = c >= 0x20 && c < 0x7f ? c : '.';
	}
	id[8] = 0;
	uh_log("window of %d s%s: chip \"%s\" reg8=%#04x reg9=%#04x regA=%#04x reg45=%#04x, boost limit bit %s",
	       seconds, restart_if_lost ? " (restart)" : "", id, i2c_rd(fd, TUSB320_ADDR, 0x08),
	       i2c_rd(fd, TUSB320_ADDR, 0x09), ra, i2c_rd(fd, TUSB320_ADDR, 0x45),
	       uh_get(CHARGER "f_boost_lim", b1, sizeof(b1)));

	ok = uh_tusb_mode(fd, UH_MODE_DRP);
	if (ok < 0) {
		uh_log("could not select DRP (%d)", ok);
		goto close_window;
	}
	uh_log("DRP selected%s", ok ? ", WITHOUT Try.SNK (the bits did not take): against another dual-role port the role is a toss-up" :
	       " with Try.SNK");

	while (mono_now() < usbhost->deadline && !usbhost->cancelled) {
		usleep(500000);
		r9 = i2c_rd(fd, TUSB320_ADDR, 0x09);
		if (r9 < 0) {
			if (++errors < 10)
				continue;
			uh_log("the TUSB320 does not answer (%s)", strerror(-r9));
			break;
		}
		errors = 0;
		st = r9 >> 6;
		uh_get(role_path, role, sizeof(role));
		if (st != last_st || strcmp(role, last_role)) {
			uh_log("%s, role %s (reg8=%#04x reg9=%#04x); charger vbus_stat %s chg_config %s boost_fault %s",
			       st == 1 ? "attached as a SOURCE" : st == 2 ? "attached as a sink" :
			       st == 3 ? "accessory" : "nothing attached", role,
			       i2c_rd(fd, TUSB320_ADDR, 0x08), r9, uh_get(CHARGER "f_vbus_stat", b1, sizeof(b1)),
			       uh_get(CHARGER "f_chg_config", b2, sizeof(b2)),
			       uh_get(CHARGER "f_boost_fault", b3, sizeof(b3)));
			i2c_wr(fd, TUSB320_ADDR, 0x09, (r9 & 0x07) | 0x10);
			last_st = st;
			snprintf(last_role, sizeof(last_role), "%s", role);
			lone_src = lone_host = 0;
		}
		/* the kernel is to follow the chip within a moment, both ways (3 s here) */
		if (st == 1 && strcmp(role, "host") && ++lone_src == 6)
			uh_log("the role did NOT follow the attach as a source: is GPIO16 the chip's ID line, is usb-conn-gpio bound?");
		if (st != 1 && !strcmp(role, "host") && ++lone_host == 6) {
			ok = uh_put(role_path, "device");
			uh_log("role host with no sink attached: wrote \"device\" (%d)", ok);
			uh_boost_off();
		}
		if (!strcmp(role, "host")) {
			uh_snapshot(snap, sizeof(snap));
			if (strcmp(snap, last_snap)) {
				uh_log("on the bus:%s", snap[0] ? snap : " nothing");
				snprintf(last_snap, sizeof(last_snap), "%s", snap);
			}
		}
	}

close_window:
	uh_log("closing%s", usbhost->cancelled ? " (asked to)" : "");
	for (i = 0; i < 30 && (ok = uh_tusb_mode(fd, UH_MODE_UFP)) < 0; i++)
		sleep(1);
	if (ok < 0)
		uh_log("could NOT put the TUSB320 back to UFP in 30 s (%d): it stays a dual-role port until the next boot", ok);
	for (i = 0; i < 30 && strcmp(uh_get(role_path, role, sizeof(role)), "device"); i++)
		usleep(100000);
	if (strcmp(role, "device")) {
		ok = uh_put(role_path, "device");
		uh_log("role still \"%s\" 3 s after UFP: wrote \"device\" (%d)", role, ok);
		sleep(1);
		uh_get(role_path, role, sizeof(role));
	}
	uh_boost_off();

	for (i = 0; i < 50 && atoi(uh_get(CHARGER "f_pg_stat", b1, sizeof(b1))) != 1; i++)
		usleep(100000);		/* a USB-C host puts VBUS back once it sees Rd again */
	r9 = i2c_rd(fd, TUSB320_ADDR, 0x09);
	if (i == 50) {
		uh_log("closed: role %s, reg9=%#04x, no VBUS on the port (no host there to wait for)", role, r9 & 0xff);
		uh_put("/sys/power/wake_unlock", "cappu-usb-host");
		usbhost->pid = 0;
		return 0;
	}
	ok = udc[0] && uh_wait_configured(udc, 30);
	if (!ok && udc[0]) {
		int off, on;

		snprintf(path, sizeof(path), "%.200s/soft_connect", udc);
		off = uh_put(path, "disconnect");
		sleep(1);
		on = uh_put(path, "connect");
		uh_log("VBUS but no host on the gadget after 30 s: disconnect (%d), connect (%d)", off, on);
		ok = uh_wait_configured(udc, 30);
	}
	uh_log("closed: role %s, reg9=%#04x, gadget %s", role, r9 & 0xff, ok ? "configured by the host" : "NOT configured");
	uh_put("/sys/power/wake_unlock", "cappu-usb-host");
	usbhost->pid = 0;
	if (!ok && restart_if_lost) {
		uh_log("restarting, as asked");
		restart();
	}
	return 0;
}

static void usbhost_command(int tty, const char *arg)
{
	int seconds = -1, alive;
	char opt[16] = "";
	pid_t pid;

	usbhost_init();
	if (!usbhost) {
		dprintf(tty, "usb-host: mmap: %s\n", strerror(errno));
		return;
	}
	/* 0: still running; the pid: just ended; -1: ended and collected by run_line() */
	if (usbhost->pid > 0 && waitpid(usbhost->pid, NULL, WNOHANG) != 0)
		usbhost->pid = 0;
	alive = usbhost->pid > 0;
	sscanf(arg, "%d %15s", &seconds, opt);
	if (seconds < 0) {
		if (alive)
			dprintf(tty, "usb-host: window open, %lld s left\n",
				(long long)(usbhost->deadline - mono_now()));
		else if (usbhost_wanted() > 0)
			dprintf(tty, "usb-host: host mode is on (persist.vendor.cappu.usbhost=1): DRP with Try.SNK, no window\n");
		else
			dprintf(tty, "usb-host: no window open (UFP, the port is a device)\n");
	} else if (seconds == 0) {
		if (alive)
			usbhost->cancelled = 1;
		dprintf(tty, "usb-host: %s\n", alive ? "closing" : "no window open");
	} else if (alive) {
		dprintf(tty, "usb-host: a window is open (%lld s left); \"@usb-host 0\" closes it\n",
			(long long)(usbhost->deadline - mono_now()));
	} else if (seconds < 10 || seconds > 3600 || (opt[0] && strcmp(opt, "restart"))) {
		dprintf(tty, "usb-host: usage: @usb-host [SECONDS [restart]]   (10 to 3600; 0 closes)\n");
	} else if (nbd_root) {
		dprintf(tty, "usb-host: refused, the root filesystem comes over this port\n");
	} else if (usbhost_wanted() > 0) {
		dprintf(tty, "usb-host: host mode is on (persist.vendor.cappu.usbhost=1), no window needed\n");
	} else if (host_seen && host_seen->limit && seconds + 120 > host_seen->limit) {
		dprintf(tty, "usb-host: refused, the host-silence watchdog (%lld s) would restart the tablet first; \"@watchdog N\"\n",
			(long long)host_seen->limit);
	} else if (android_mode && !helper_proc()) {
		dprintf(tty, "usb-host: not yet, try again in a few seconds\n");
	} else {
		usbhost->cancelled = 0;
		usbhost->deadline = mono_now() + seconds;
		pid = fork();
		if (pid == 0)
			_exit(usbhost_window(tty, seconds, !strcmp(opt, "restart")));
		if (pid < 0)
			dprintf(tty, "usb-host: fork: %s\n", strerror(errno));
		else
			usbhost->pid = pid;
	}
}

/*
 * The charge guard's part, at every round of its loop (15 s, or sooner on a power
 * supply event, and every change of the role is one): the port's state when no window
 * is open. A window counts as open until 150 s after its deadline (closing takes at
 * most about 120 s); after that its process is taken for dead.
 *
 * Without host mode (usbhost_wanted() below 1) the chip is in UFP mode, the role is
 * "device" and the boost is off, whatever changed that.
 *
 * With host mode on, the chip is a dual-role port that prefers the sink side, the
 * kernel follows its ID line, and this only checks that the two agree: role "host"
 * and the boost belong to a chip that is attached as a source, and to nothing else.
 * While something is hosted the tablet does not sleep (the wakelock
 * "cappu-usb-hosting"): suspending with a device on the bus is untried here, and the
 * boost would stay on through it.
 *
 * The change back to UFP is acknowledged with the file UH_ACK, which init.cappu.rc
 * waits for before it lets a shutdown or restart go on: the chip keeps its mode
 * through a reset, and what runs next (the preloader, LK, fastboot) is to find the
 * port the way it always was.
 *
 * The descriptors are opened at the first call, which is before the handover, while
 * this program still has /sys and /dev; kmsg too, klog() is mute after it.
 */
/*
 * A hub that passes a charger's power through. To the USB-C controller that is a
 * source: the tablet is attached as a sink, the ID line stays high and the kernel
 * stays a device, exactly as on a computer. Only USB Power Delivery could swap the
 * data role, and there is none here. So, with host mode on and the chip attached as
 * a sink: if no host has started to talk to the gadget three seconds after that was
 * first seen, the port is made a host for a moment. A hub answers (a device shows up
 * on the bus) and the port stays a host until the cable goes; a charger does not, and
 * neither does a computer that is slow, and the port goes back to being a device and
 * stays one until the next attach. VBUS comes from the hub: the charger's boost is
 * asked for by the kernel as for every host role, and the charger driver leaves it
 * off, and the battery charging, while the port has a supply.
 */
enum { UH_HUB_NEW, UH_HUB_PROBE, UH_HUB_HOST, UH_HUB_NO };

static int usbhost_default(int tusb, int temp)
{
	static int role = -2, otg = -1, kmsg = -1, lock = -1, unlock = -1;
	static int udc = -1, pg = -1, bus = -1;
	static int tries, lone, hosting, last_want = -1;
	static int hub = UH_HUB_NEW;
	static int64_t hub_since;
	char buf[200] = "";
	int want, mode, ra, r9 = -1, ok, t, fd, host, src = 0, snk = 0, next = 15;

	if (role == -2) {
		role = uh_class_dev("/sys/class/usb_role", buf, sizeof(buf) - 8) < 0 ? -1 :
		       uh_open(strcat(buf, "/role"), O_RDWR);
		otg = uh_open(CHARGER "f_chg_config", O_RDWR);
		kmsg = uh_open("/dev/kmsg", O_WRONLY);
		lock = uh_open("/sys/power/wake_lock", O_WRONLY);
		unlock = uh_open("/sys/power/wake_unlock", O_WRONLY);
		udc = uh_class_dev("/sys/class/udc", buf, sizeof(buf) - 8) < 0 ? -1 :
		      uh_open(strcat(buf, "/state"), O_RDONLY);
		pg = uh_open(CHARGER "f_pg_stat", O_RDONLY);
		bus = uh_open("/sys/bus/usb/devices", O_RDONLY | O_DIRECTORY);
		buf[0] = 0;
	}
	if (usbhost && usbhost->pid && mono_now() < usbhost->deadline + 150)
		return next;
	want = usbhost_wanted();
	mode = want > 0 ? UH_MODE_DRP : UH_MODE_UFP;
	if (want != last_want)
		tries = 0;
	last_want = want;
	if (want > 0)
		unlink(UH_ACK);		/* not in UFP mode, or about to leave it */
	/*
	 * Every try takes the terminations away for a moment, which a USB-C host sees as
	 * a detach: three in a row and no more, should the mode not stay.
	 */
	ra = tusb < 0 ? -1 : i2c_rd(tusb, TUSB320_ADDR, 0x0a);
	if (ra >= 0 && (ra & (want > 0 ? 0x37 : 0x31)) == mode) {
		tries = 0;
	} else if (ra >= 0 && tries < 3) {
		ok = uh_tusb_mode(tusb, mode);
		if (want > 0)
			dprintf(kmsg, "cappu-helper[%d]: usb-host: guard: host mode is on: DRP with Try.SNK selected (regA was %#04x) (%d)%s\n",
				getpid(), ra, ok, ++tries == 3 ? "; third time in a row, leaving it alone now" : "");
		else
			dprintf(kmsg, "cappu-helper[%d]: usb-host: guard: no window open and the TUSB320 not in UFP mode (regA=%#04x): put back (%d)%s\n",
				getpid(), ra, ok, ++tries == 3 ? "; third time in a row, leaving it alone now" : "");
		ra = i2c_rd(tusb, TUSB320_ADDR, 0x0a);
	}
	if (want == 0 && ra >= 0 && (ra & 0x31) == UH_MODE_UFP) {
		fd = open(UH_ACK, O_WRONLY | O_CREAT | O_CLOEXEC, 0644);
		if (fd >= 0)
			close(fd);
	}
	if (want > 0 && tusb >= 0) {
		r9 = i2c_rd(tusb, TUSB320_ADDR, 0x09);
		src = r9 >= 0 && (r9 >> 6) == 1;
		snk = r9 >= 0 && (r9 >> 6) == 2 && pg >= 0 && attr_get(pg) > 0;
	}

	/* attached as a sink: a computer, a charger, or a hub with a charger behind it? */
	if (!snk) {
		hub = UH_HUB_NEW;
		hub_since = 0;
	} else if (role >= 0 && udc >= 0 && bus >= 0) {
		int64_t now = mono_now();

		buf[0] = 0;
		switch (hub) {
		case UH_HUB_NEW:
			if (pread(udc, buf, 15, 0) > 0 && strncmp(buf, "not attached", 12) &&
			    strncmp(buf, "attached", 8) && strncmp(buf, "powered", 7)) {
				hub = UH_HUB_NO;	/* a host is talking to the gadget */
			} else if (!hub_since) {
				hub_since = now;
				next = 1;
			} else if (now - hub_since < 3) {
				next = 1;
			} else {
				ok = pwrite(role, "host", 4, 0) < 0 ? -errno : 0;
				dprintf(kmsg, "cappu-helper[%d]: usb-host: guard: attached as a sink and no host on the gadget for %d s: trying the port as a host (%d)\n",
					getpid(), (int)(now - hub_since), ok);
				hub = UH_HUB_PROBE;
				hub_since = now;
				next = 1;
			}
			break;
		case UH_HUB_PROBE:
			if (!faccessat(bus, "1-1", F_OK, 0)) {
				dprintf(kmsg, "cappu-helper[%d]: usb-host: guard: a device answered: host on a hub that brings its own power\n", getpid());
				hub = UH_HUB_HOST;
			} else if (now - hub_since < 4) {
				next = 1;
			} else {
				ok = pwrite(role, "device", 6, 0) < 0 ? -errno : 0;
				dprintf(kmsg, "cappu-helper[%d]: usb-host: guard: nothing answered in %d s (a charger): device again (%d)\n",
					getpid(), (int)(now - hub_since), ok);
				hub = UH_HUB_NO;
			}
			break;
		}
	}

	/*
	 * Role host without a sink on the cable. Without host mode that is wrong at
	 * once; with it, the kernel may be a moment behind the chip, so only when the
	 * next round finds the same (a change of the role starts a round by itself).
	 */
	buf[0] = 0;
	host = role >= 0 && pread(role, buf, 15, 0) > 0 && !strncmp(buf, "host", 4);
	if (host && !src && (hub == UH_HUB_PROBE || hub == UH_HUB_HOST)) {
		lone = 0;	/* host by the rule above, VBUS from the other side */
	} else if (host && !src && (want <= 0 || ++lone >= 2)) {
		ok = pwrite(role, "device", 6, 0) < 0 ? -errno : 0;
		dprintf(kmsg, "cappu-helper[%d]: usb-host: guard: %s and the role is host: wrote \"device\" (%d)\n",
			getpid(), want > 0 ? "nothing attached as a sink" : "no window open", ok);
		host = lone = 0;
	} else if (!host || src) {
		lone = 0;
	}
	if (!src && !host && otg >= 0 && attr_get(otg) >= 2) {
		t = attr_get(temp);
		ok = pwrite(otg, t > 0 && t < 450 ? "1" : "0", 1, 0) < 0 ? -errno : 0;
		dprintf(kmsg, "cappu-helper[%d]: usb-host: guard: %s and the charger's boost on: switched off (%d)\n",
			getpid(), want > 0 ? "nothing attached as a sink" : "no window open", ok);
	}
	src = src || hub == UH_HUB_HOST;
	if (src != hosting && lock >= 0 && unlock >= 0) {
		ok = pwrite(src ? lock : unlock, "cappu-usb-hosting", 17, 0) < 0 ? -errno : 0;
		dprintf(kmsg, "cappu-helper[%d]: usb-host: guard: %s (%d)\n", getpid(),
			src ? "something is hosted: awake for as long as it is" :
			"nothing hosted any more: free to sleep", ok);
		hosting = src;
	}
	return next;
}

/*
 * The guard's pause between two looks: up to SECONDS, cut short by a change of a
 * power supply (the kernel's uevents). The socket is in the epoll set with
 * EPOLLWAKEUP, so from such an event until this is called again the system does not
 * suspend: a charger plugged into a sleeping tablet wakes it (the charger's
 * interrupt), the driver reports the change, and the guard has taken its wakelock
 * before Android can go back to sleep. Every resume reports a change as well.
 */
static volatile sig_atomic_t guard_signal;

static void guard_on_signal(int sig)
{
	guard_signal = sig;
}

static void guard_wait(int ep, int nl, int seconds)
{
	int64_t end = mono_now() + seconds;
	static char msg[4096];

	if (ep < 0 || nl < 0) {
		sleep(seconds);
		return;
	}
	while (!guard_signal) {
		int64_t left = end - mono_now();
		struct epoll_event ev;
		int changed = 0;
		ssize_t n;

		if (left <= 0 || epoll_wait(ep, &ev, 1, left * 1000) <= 0)
			return;		/* time is up, or a signal */
		for (;;) {
			n = recv(nl, msg, sizeof(msg) - 1, MSG_DONTWAIT);
			if (n < 0 && errno == ENOBUFS) {	/* messages were dropped: look */
				changed = 1;
				continue;
			}
			if (n <= 0)
				break;
			msg[n] = 0;
			/* "change@/devices/...\0ACTION=change\0...SUBSYSTEM=power_supply\0..." */
			for (char *q = msg; q < msg + n; q += strlen(q) + 1)
				if (!strcmp(q, "SUBSYSTEM=power_supply"))
					changed = 1;
		}
		if (changed)
			return;
	}
}

/*
 * Nothing else here watches the battery temperature (the stock kernel does it in
 * software). Stop charging outside 0..45 C by the gauge, resume inside 2..42 C.
 *
 * And nothing else keeps the charger's limits right after the first setting:
 * - the tablet is plugged into something else (a 3 A charger after a computer);
 * - the port was not attached yet when init looked: coming from LineageOS 19.1 the
 *   controller has its CC terminations off (the stock driver's shutdown race), and
 *   after switching them on the attach took longer than init waits, which left the
 *   500 mA of a plain USB port for the whole session;
 * - the charger detects its input again after a dip of VBUS and goes back to the
 *   500 mA its own detection says.
 *
 * All of this stops when the system sleeps, so the guard holds the wakelock
 * "cappu-charging" for as long as the charger has a good input: a tablet on a charger
 * or a computer does not suspend (the stock kernel's battery_suspend_lock does the
 * same), and the USB link to a host stays up. SIGUSR1 makes the guard let go of the
 * lock until SIGUSR2, for a test of Android's own suspend with the cable in; the
 * process is called "cappu-charge".
 */
static int charge_guard(int applied)
{
	int pg = open(CHARGER "f_pg_stat", O_RDONLY | O_CLOEXEC);
	int lock = open("/sys/power/wake_lock", O_WRONLY | O_CLOEXEC);
	int unlock = open("/sys/power/wake_unlock", O_WRONLY | O_CLOEXEC);
	struct sockaddr_nl snl = { .nl_family = AF_NETLINK, .nl_groups = 1 };
	struct epoll_event ev = { .events = EPOLLIN | EPOLLWAKEUP };
	struct sigaction sa = { .sa_handler = guard_on_signal };
	int nl = socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC, NETLINK_KOBJECT_UEVENT);
	int ep = epoll_create1(EPOLL_CLOEXEC);
	int hold = 1, held = 0;
	int temp = open(GAUGE "temp", O_RDONLY | O_CLOEXEC);
	int type = open(CHARGER "charge_type", O_WRONLY | O_CLOEXEC);
	int iin = open(CHARGER "input_current_limit", O_RDWR | O_CLOEXEC);
	int ichg = open(CHARGER "constant_charge_current", O_WRONLY | O_CLOEXEC);
	int vindpm = open(CHARGER "f_vindpm", O_WRONLY | O_CLOEXEC);
	int bus = i2c_bus_for("/i2c@11013000"), tusb = -1;
	int stopped = 0, redone = 0;
	char dev[32];

	if (bus >= 0) {
		snprintf(dev, sizeof(dev), "/dev/i2c-%d", bus);
		tusb = open(dev, O_RDWR | O_CLOEXEC);
	}
	if (temp < 0 || type < 0 || iin < 0 || ichg < 0 || tusb < 0)
		klog("charger: guard is missing something (temp %d type %d iin %d ichg %d tusb %d)",
		     temp, type, iin, ichg, tusb);
	if (nl < 0 || ep < 0 || bind(nl, (struct sockaddr *)&snl, sizeof(snl)) < 0 ||
	    epoll_ctl(ep, EPOLL_CTL_ADD, nl, &ev) < 0) {
		klog("charger: no power supply events (%s): looking every 15 s only", strerror(errno));
		ep = -1;
	}
	if (lock < 0 || unlock < 0)
		klog("charger: no wakelock files (%d %d): the tablet may sleep while it charges", lock, unlock);
	else if (pg < 0)
		klog("charger: the input state cannot be read: holding the wakelock as if on a charger");
	prctl(PR_SET_NAME, "cappu-charge");
	sigaction(SIGUSR1, &sa, NULL);
	sigaction(SIGUSR2, &sa, NULL);

	for (;;) {
		int t = attr_get(temp);		/* tenths of a degree C */
		int want;

		if (guard_signal) {
			hold = guard_signal == SIGUSR2;
			klog("charger: %s the wakelock while charging", hold ? "holding" : "not holding");
			guard_signal = 0;
		}
		/* an input that cannot be read counts as present: awake is the safe side */
		want = hold && (pg < 0 || attr_get(pg) != 0);
		if (want != held && lock >= 0 && unlock >= 0) {
			attr_put(want ? lock : unlock, "cappu-charging");
			held = want;
		}

		if (t != -1 && !stopped && (t > 450 || t < 0)) {
			attr_put(type, "None");
			klog("charger: battery at %d.%d C, charging stopped", t / 10, abs(t % 10));
			stopped = 1;
		} else if (t != -1 && stopped && t < 420 && t > 20) {
			attr_put(type, "Fast");
			klog("charger: battery at %d.%d C, charging resumed", t / 10, t % 10);
			stopped = 0;
		}

		if (tusb >= 0) {
			int adv = usbc_advertised(tusb), now = attr_get(iin);
			const char *in, *chg;

			if (adv != applied) {		/* twice the same before acting on it */
				usleep(500000);
				if (usbc_advertised(tusb) != adv)
					adv = applied;
			}
			in = adv == 3 ? "2000000" : adv == 1 ? "1500000" : "500000";
			chg = adv == 3 ? "2048000" : adv == 1 ? "1536000" : "512000";
			if (adv != applied) {
				attr_put(vindpm, VINDPM_4V36);
				attr_put(iin, in);
				attr_put(ichg, chg);
				klog("charger: port now advertises %s; input limit %s uA, charge current %s uA",
				     adv == 3 ? "3 A" : adv == 1 ? "1.5 A" :
				     adv < 0 ? "nothing (not attached as a sink)" : "default USB current",
				     in, chg);
				applied = adv;
			} else if (now != -1 && now != atoi(in)) {
				attr_put(vindpm, VINDPM_4V36);
				attr_put(iin, in);
				attr_put(ichg, chg);
				if (redone++ < 20)
					klog("charger: input limit was at %d uA, back to %s", now, in);
			}
		}
		guard_wait(ep, nl, usbhost_default(tusb, temp));
	}
	return 0;
}

/*
 * Display checks that do not need anyone to look at the panel.
 *
 * vblank: time N vertical blanks on the mediatek-drm CRTC. The DSI host is the timing
 * master of the whole pipeline, so vblanks arriving at a steady rate mean frames are
 * leaving both links; the period is the real refresh rate.
 */
static int vblank(int frames)
{
	struct timespec t0, t1;
	char dev[32], name[32];
	int fd = -1, i;
	double dt;

	for (i = 0; i < 4 && fd < 0; i++) {
		struct drm_version v = { .name = name, .name_len = sizeof(name) - 1 };

		snprintf(dev, sizeof(dev), "/dev/dri/card%d", i);
		fd = open(dev, O_RDWR);
		if (fd < 0)
			continue;
		memset(name, 0, sizeof(name));
		if (ioctl(fd, DRM_IOCTL_VERSION, &v) < 0 || strcmp(name, "mediatek")) {
			close(fd);
			fd = -1;
		}
	}
	if (fd < 0) {
		printf("vblank: no mediatek DRM device\n");
		return 1;
	}

	for (i = 0; i <= frames; i++) {
		union drm_wait_vblank w = {
			.request = { .type = _DRM_VBLANK_RELATIVE, .sequence = 1 },
		};

		if (ioctl(fd, DRM_IOCTL_WAIT_VBLANK, &w) < 0) {
			printf("vblank: wait %d on %s: %s\n", i, dev, strerror(errno));
			return 1;
		}
		if (i == 0)
			clock_gettime(CLOCK_MONOTONIC, &t0);
	}
	clock_gettime(CLOCK_MONOTONIC, &t1);
	dt = (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) / 1e9;
	printf("vblank: %d frames in %.4f s on %s = %.3f Hz (%.2f us per frame)\n",
	       frames, dt, dev, frames / dt, dt / frames * 1e6);
	close(fd);
	return 0;
}

/*
 * pattern: a picture for one look at the glass. Left half blue, right half green (so
 * swapped links show), a white frame one pixel inside the edge (so a shifted or cropped
 * half shows), a white diagonal from top left to bottom right (so the seam between the
 * two halves shows), and red, green, blue and white squares in the top left corner.
 */
static int pattern(const char *dev)
{
	struct fb_var_screeninfo v;
	struct fb_fix_screeninfo f;
	uint32_t red, green, blue, white, *row;
	unsigned int x, y;
	uint8_t *map;
	int fd = open(dev, O_RDWR);

	if (fd < 0 || ioctl(fd, FBIOGET_VSCREENINFO, &v) < 0 ||
	    ioctl(fd, FBIOGET_FSCREENINFO, &f) < 0) {
		printf("pattern: %s: %s\n", dev, strerror(errno));
		return 1;
	}
	if (v.bits_per_pixel != 32) {
		printf("pattern: %s is %u bpp, need 32\n", dev, v.bits_per_pixel);
		return 1;
	}
	map = mmap(NULL, f.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (map == MAP_FAILED) {
		printf("pattern: mmap %s: %s\n", dev, strerror(errno));
		return 1;
	}
	red = ((1u << v.red.length) - 1) << v.red.offset;
	green = ((1u << v.green.length) - 1) << v.green.offset;
	blue = ((1u << v.blue.length) - 1) << v.blue.offset;
	white = red | green | blue;

	for (y = 0; y < v.yres; y++) {
		row = (uint32_t *)(map + (size_t)(y + v.yoffset) * f.line_length);
		for (x = 0; x < v.xres; x++) {
			uint32_t c = x < v.xres / 2 ? blue >> 1 & blue : green >> 1 & green;
			unsigned int d = (unsigned int)((uint64_t)y * v.xres / v.yres);

			if (x == 1 || y == 1 || x == v.xres - 2 || y == v.yres - 2)
				c = white;
			else if (x + 3 > d && x < d + 3)
				c = white;
			else if (y >= 64 && y < 192 && x >= 64 && x < 576)
				c = x < 192 ? red : x < 320 ? green : x < 448 ? blue : white;
			row[x] = c;
		}
	}
	printf("pattern: %ux%u on %s (%s), line %u bytes\n", v.xres, v.yres, dev, f.id,
	       f.line_length);
	munmap(map, f.smem_len);
	close(fd);
	return 0;
}

/*
 * disptrace: follow the DSI0 video state machine for a while and print one line per
 * change of vertical period (sync, back porch, active, front porch), with the DSI line
 * counter and the number of pixels the SPLIT has taken in. Shows the real DSI frame
 * period and how much of a source frame each DSI frame consumes.
 */
static int disptrace(int ms)
{
	static const char *const name[16] = {
		[0] = "-", [1] = "VFP", [2] = "VACT", [4] = "VBP", [8] = "VSA",
	};
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	volatile uint32_t *dsi, *dsi1, *split, *ovl, *rdma;
	struct timespec t0, t;
	unsigned int last = 0xff, n = 0, last1 = 0xff;
	double vsa1 = -1;
	uint32_t split_last = 0;
	double last_vsa = -1;

	if (fd < 0) {
		printf("disptrace: /dev/mem: %s\n", strerror(errno));
		return 1;
	}
	dsi = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0x1401b000);
	split = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0x14019000);
	ovl = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x1400c000);
	rdma = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x1400e000);
	dsi1 = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0x1401c000);
	if (dsi == MAP_FAILED || split == MAP_FAILED || ovl == MAP_FAILED || rdma == MAP_FAILED ||
	    dsi1 == MAP_FAILED) {
		printf("disptrace: mmap: %s\n", strerror(errno));
		return 1;
	}
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		unsigned int period = (dsi[0x164 / 4] >> 12) & 0xf;
		unsigned int period1 = (dsi1[0x164 / 4] >> 12) & 0xf;
		double us;

		clock_gettime(CLOCK_MONOTONIC, &t);
		us = (t.tv_sec - t0.tv_sec) * 1e6 + (t.tv_nsec - t0.tv_nsec) / 1e3;
		if (us > ms * 1000.0 || n > 200)
			break;
		/* the second link: when its frame starts, relative to the first one's */
		if (period1 != last1) {
			last1 = period1;
			if (period1 == 8)
				vsa1 = us;
		}
		if (period == last)
			continue;
		last = period;
		n++;
		{
			uint32_t sp = split[0x08 / 4] & 0xffffff;

			printf("%9.0f us  %-4s line %7u  split in-pixels %8u (+%u)", us,
			       name[period] ? name[period] : "?", dsi[0x16c / 4] & 0x3fffff,
			       sp, (sp - split_last) & 0xffffff);
			split_last = sp;
		}
		if (period == 8) {
			if (last_vsa >= 0)
				printf("   frame %.0f us", us - last_vsa);
			last_vsa = us;
			printf("  dsi1 now %s, its last VSA %.0f us ago",
			       name[period1] ? name[period1] : "?", vsa1 < 0 ? -1.0 : us - vsa1);
			/* what the overlay and the read-DMA did during that frame */
			printf("  ovl sta %#x intsta %#x  rdma intsta %#x", ovl[0], ovl[0x08 / 4],
			       rdma[0x04 / 4]);
			ovl[0x08 / 4] = 0;
			rdma[0x04 / 4] = 0;
		}
		printf("\n");
	}
	return 0;
}

/*
 * dispcurve: sample the pipeline every STEP microseconds for MS milliseconds: where the
 * DSI is in its frame, which line the overlay and the overdrive block are on, and how
 * many pixels the SPLIT has taken in. Shows when a source frame starts and ends
 * relative to the DSI frame, and where the stream stalls.
 */
static int dispcurve(int ms, int step_us, int edges_only)
{
	double vact_since = -1;
	unsigned int prev_period = 0xff;
	static const char *const name[16] = {
		[0] = "-", [1] = "VFP", [2] = "VACT", [4] = "VBP", [8] = "VSA",
	};
	int fd = open("/dev/mem", O_RDONLY | O_SYNC);
	volatile uint32_t *dsi, *split, *ovl, *od, *rdma;
	struct timespec t0, t;
	double next = 0;

	if (fd < 0)
		return 1;
	dsi = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0x1401b000);
	split = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0x14019000);
	ovl = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0x1400c000);
	od = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0x14023000);
	rdma = mmap(NULL, 0x1000, PROT_READ, MAP_SHARED, fd, 0x1400e000);
	if (dsi == MAP_FAILED || split == MAP_FAILED || ovl == MAP_FAILED ||
	    od == MAP_FAILED || rdma == MAP_FAILED)
		return 1;
	printf("   t(us) dsi   ovl y,x     od-in y,x    od-out y,x   split-in px (lines)  rdma-int ovl-flow\n");
	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		double us;

		clock_gettime(CLOCK_MONOTONIC, &t);
		us = (t.tv_sec - t0.tv_sec) * 1e6 + (t.tv_nsec - t0.tv_nsec) / 1e3;
		if (us > ms * 1000.0)
			break;
		if (us < next)
			continue;
		next += step_us;
		{
			unsigned int period = (dsi[0x164 / 4] >> 12) & 0xf;
			uint32_t o = ovl[0x244 / 4], i = od[0x24 / 4], q = od[0x28 / 4];
			uint32_t sp = split[0x08 / 4] & 0xffffff;

			if (period == 2 && prev_period != 2)
				vact_since = us;
			prev_period = period;
			/* edges only: the vertical blanking and the first 1.2 ms after it */
			if (edges_only && period == 2 && us - vact_since > 1200)
				continue;

			printf("%8.0f %-4s %5u,%-5u %5u,%-5u %5u,%-5u %8u (%6.1f)  %#04x  %08x\n", us,
			       name[period] ? name[period] : "?",
			       (o >> 16) & 0x1fff, o & 0x1fff, (i >> 16) & 0x1fff, i & 0x1fff,
			       (q >> 16) & 0x1fff, q & 0x1fff, sp, sp / 1536.0,
			       rdma[0x04 / 4], ovl[0x240 / 4]);
		}
	}
	return 0;
}

/*
 * dsirestart: stop the two DSI links and start them again with one of several
 * sequences, at register-write speed, to find out what the pairing needs.
 * FLAGS: 1 reset both engines before pairing, 2 drop and set DUAL_EN again,
 *        4 set the second link's start bit as well, 8 second link's mode first,
 *        16 wait DELAY_US after every step instead of only before the start.
 */
static int dsirestart(int flags, int delay_us)
{
	int fd = open("/dev/mem", O_RDWR | O_SYNC);
	volatile uint32_t *m, *s;
	int i;

	if (fd < 0)
		return 1;
	m = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x1401b000);
	s = mmap(NULL, 0x1000, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0x1401c000);
	if (m == MAP_FAILED || s == MAP_FAILED)
		return 1;
#define STEP() do { if (flags & 16) usleep(delay_us); } while (0)
	/* video off: command mode, wait until both engines are idle */
	m[0x14 / 4] = 0;
	s[0x14 / 4] = 0;
	for (i = 0; i < 100000 && ((m[0x0c / 4] | s[0x0c / 4]) & 0x80000000); i++)
		usleep(10);
	m[0x00] = 0;
	s[0x00] = 0;
	STEP();
	if (flags & 2) {
		m[0x10 / 4] &= ~0x10;
		s[0x10 / 4] &= ~0x10;
		STEP();
	}
	if (flags & 1) {
		m[0x10 / 4] |= 1;
		m[0x10 / 4] &= ~1;
		s[0x10 / 4] |= 1;
		s[0x10 / 4] &= ~1;
		STEP();
	}
	m[0x10 / 4] |= 0x10;
	s[0x10 / 4] |= 0x10;
	STEP();
	if (flags & 8) {
		s[0x14 / 4] = 3;
		m[0x14 / 4] = 3;
	} else {
		m[0x14 / 4] = 3;
		s[0x14 / 4] = 3;
	}
	usleep(delay_us);
	m[0x00] = 1;
	if (flags & 4)
		s[0x00] = 1;
#undef STEP
	printf("dsirestart flags %d delay %d us: idle after %d polls\n", flags, delay_us, i);
	return 0;
}

/*
 * Android handover.
 *
 * With /init.real in the ramdisk (Android's first-stage init, renamed by the boot image
 * packer) this program does not serve a shell but prepares what Android's init cannot:
 * the system, vendor and data images are not on the eMMC, they are network block
 * devices served by the host over a USB network link. So: put up a USB gadget with a
 * serial port and an NCM network function, configure the link, attach the NBD devices
 * named in /android-boot.conf, and exec /init.real as PID 1.
 *
 * A child process stays behind with the serial shell: it runs its commands inside
 * init's root (through a private mount of proc), which is the Android system once init
 * has switched to it.
 */

static int write_str(const char *path, const char *val)
{
	int fd = open(path, O_WRONLY), ret = -1;

	if (fd < 0) {
		klog("android: open %s: %s", path, strerror(errno));
		return -1;
	}
	if (write(fd, val, strlen(val)) == (ssize_t)strlen(val))
		ret = 0;
	else
		klog("android: write %s to %s: %s", val, path, strerror(errno));
	close(fd);
	return ret;
}

/*
 * The USB gadget is the only way into the tablet, so every change to it must be able
 * to undo itself: on 2026-11-22 a switch to the composite gadget that did not
 * enumerate left the tablet running with no USB function, and only the Power key got
 * it back. gadget_revert() puts the built-in serial gadget back.
 */
static char gadget_unbound[64];	/* the gadget device taken from g_serial */

/* has a host configured whatever gadget is bound? */
static int udc_configured(void)
{
	char path[320], state[32] = "";
	struct dirent *e;
	DIR *d = opendir("/sys/class/udc");
	int ok = 0;

	while (d && (e = readdir(d))) {
		FILE *f;

		if (e->d_name[0] == '.')
			continue;
		snprintf(path, sizeof(path), "/sys/class/udc/%.200s/state", e->d_name);
		f = fopen(path, "r");
		if (f) {
			if (fgets(state, sizeof(state), f) && !strncmp(state, "configured", 10))
				ok = 1;
			fclose(f);
		}
	}
	if (d)
		closedir(d);
	return ok;
}

static void gadget_revert(const char *why)
{
	int i;

	klog("gadget: %s: back to the serial gadget", why);
	write_str("/sys/kernel/config/usb_gadget/cappu/UDC", "\n");
	if (gadget_unbound[0])
		write_str("/sys/bus/gadget/drivers/g_serial/bind", gadget_unbound);
	/* a service of a running system does not restart it for the sake of a host */
	if (daemon_mode)
		return;
	/* and if not even that comes back, a restart does (it lands in fastboot) */
	for (i = 0; i < 200; i++) {
		if (udc_configured())
			return;
		usleep(100000);
	}
	klog("gadget: no host on the serial gadget either, restarting");
	restart();
}

/* release the UDC from the built-in legacy serial gadget, then build ACM + NCM in configfs */
static int gadget_setup(const char *dev_mac, const char *host_mac)
{
	static const char *g = "/sys/kernel/config/usb_gadget/cappu";
	char path[256], udc[256] = "";
	struct dirent *e;
	DIR *d;

	d = opendir("/sys/bus/gadget/drivers/g_serial");
	while (d && (e = readdir(d)))
		if (!strncmp(e->d_name, "gadget", 6)) {
			klog("android: unbinding %s from g_serial", e->d_name);
			snprintf(gadget_unbound, sizeof(gadget_unbound), "%.60s", e->d_name);
			write_str("/sys/bus/gadget/drivers/g_serial/unbind", e->d_name);
		}
	if (d)
		closedir(d);

	/* a running system has it mounted already */
	mkdir("/sys/kernel/config", 0755);
	if (access("/sys/kernel/config/usb_gadget", F_OK) != 0 &&
	    mount("none", "/sys/kernel/config", "configfs", 0, NULL) < 0 && errno != EBUSY)
		klog("android: mount configfs: %s", strerror(errno));
	if (mkdir(g, 0755) < 0 && errno != EEXIST) {
		klog("android: mkdir %s: %s", g, strerror(errno));
		gadget_revert("no configfs gadget");
		return -1;
	}
#define G(sub) (snprintf(path, sizeof(path), "%s/%s", g, sub), path)
	write_str(G("idVendor"), "0x0525");	/* the host tools look for this vendor */
	write_str(G("idProduct"), "0xa4aa");	/* CDC composite: Ethernet and ACM */
	mkdir(G("strings/0x409"), 0755);
	write_str(G("strings/0x409/manufacturer"), "Linux mainline");
	write_str(G("strings/0x409/product"), "Mi Pad 3 serial and network");
	mkdir(G("functions/acm.GS0"), 0755);
	mkdir(G("functions/ncm.usb0"), 0755);
	write_str(G("functions/ncm.usb0/dev_addr"), dev_mac);
	write_str(G("functions/ncm.usb0/host_addr"), host_mac);
	mkdir(G("configs/c.1"), 0755);
	mkdir(G("configs/c.1/strings/0x409"), 0755);
	write_str(G("configs/c.1/strings/0x409/configuration"), "serial and network");
	if (symlink("/sys/kernel/config/usb_gadget/cappu/functions/acm.GS0", G("configs/c.1/acm.GS0")) < 0 &&
	    errno != EEXIST)
		klog("android: link acm: %s", strerror(errno));
	if (symlink("/sys/kernel/config/usb_gadget/cappu/functions/ncm.usb0", G("configs/c.1/ncm.usb0")) < 0 &&
	    errno != EEXIST)
		klog("android: link ncm: %s", strerror(errno));

	d = opendir("/sys/class/udc");
	while (d && (e = readdir(d)))
		if (e->d_name[0] != '.')
			snprintf(udc, sizeof(udc), "%s", e->d_name);
	if (d)
		closedir(d);
	if (!udc[0]) {
		gadget_revert("no UDC");
		return -1;
	}
	if (write_str(G("UDC"), udc) < 0) {
		gadget_revert("binding the composite gadget failed");
		return -1;
	}
#undef G
	klog("android: gadget bound to %s (ACM on ttyGS0, NCM on usb0)", udc);
	return 0;
}

static int if_config(const char *ifname, const char *addr, const char *mask)
{
	struct ifreq ifr = { 0 };
	struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
	int s = socket(AF_INET, SOCK_DGRAM, 0), ret = -1;

	if (s < 0)
		return -1;
	snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "%s", ifname);
	sin->sin_family = AF_INET;
	if (inet_pton(AF_INET, addr, &sin->sin_addr) != 1 || ioctl(s, SIOCSIFADDR, &ifr) < 0)
		goto out;
	if (inet_pton(AF_INET, mask, &sin->sin_addr) != 1 || ioctl(s, SIOCSIFNETMASK, &ifr) < 0)
		goto out;
	if (ioctl(s, SIOCGIFFLAGS, &ifr) < 0)
		goto out;
	ifr.ifr_flags |= IFF_UP | IFF_RUNNING;
	if (ioctl(s, SIOCSIFFLAGS, &ifr) < 0)
		goto out;
	ret = 0;
out:
	if (ret)
		klog("android: configuring %s: %s", ifname, strerror(errno));
	close(s);
	return ret;
}

/*
 * Keep the link's subnet routed once Android's netd runs. netd deletes every routing
 * policy rule except those at priority 0 and ends its own list with "from all
 * unreachable", so the main table, where the kernel put usb0's connected route, is no
 * longer looked at: replies to the host stop, and with them the block devices that
 * /system is mounted from (2026-11-23: init, zygote and netd itself all stuck in
 * __wait_on_buffer from the second netd started). A rule at priority 0 survives.
 */
static int rule_subnet_to_main(const char *addr, const char *mask)
{
	struct {
		struct nlmsghdr nh;
		struct fib_rule_hdr frh;
		char attrs[64];
	} req = { 0 };
	struct {
		struct nlmsghdr nh;
		struct nlmsgerr err;
		char pad[64];
	} ack = { 0 };
	struct sockaddr_nl nl = { .nl_family = AF_NETLINK };
	struct in_addr a, m;
	struct rtattr *rta;
	uint32_t prio = 0, net;
	int s, ret = -1;

	if (inet_pton(AF_INET, addr, &a) != 1 || inet_pton(AF_INET, mask, &m) != 1)
		return -1;
	net = a.s_addr & m.s_addr;

	req.nh.nlmsg_len = NLMSG_LENGTH(sizeof(req.frh));
	req.nh.nlmsg_type = RTM_NEWRULE;
	req.nh.nlmsg_flags = NLM_F_REQUEST | NLM_F_CREATE | NLM_F_EXCL | NLM_F_ACK;
	req.frh.family = AF_INET;
	req.frh.dst_len = __builtin_popcount(m.s_addr);
	req.frh.table = RT_TABLE_MAIN;
	req.frh.action = FR_ACT_TO_TBL;

	rta = (struct rtattr *)((char *)&req + NLMSG_ALIGN(req.nh.nlmsg_len));
	rta->rta_type = FRA_DST;
	rta->rta_len = RTA_LENGTH(sizeof(net));
	memcpy(RTA_DATA(rta), &net, sizeof(net));
	req.nh.nlmsg_len = NLMSG_ALIGN(req.nh.nlmsg_len) + RTA_ALIGN(rta->rta_len);

	rta = (struct rtattr *)((char *)&req + NLMSG_ALIGN(req.nh.nlmsg_len));
	rta->rta_type = FRA_PRIORITY;
	rta->rta_len = RTA_LENGTH(sizeof(prio));
	memcpy(RTA_DATA(rta), &prio, sizeof(prio));
	req.nh.nlmsg_len = NLMSG_ALIGN(req.nh.nlmsg_len) + RTA_ALIGN(rta->rta_len);

	s = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, NETLINK_ROUTE);
	if (s < 0)
		goto out;
	if (sendto(s, &req, req.nh.nlmsg_len, 0, (struct sockaddr *)&nl, sizeof(nl)) < 0)
		goto out;
	if (recv(s, &ack, sizeof(ack), 0) < (ssize_t)NLMSG_LENGTH(sizeof(struct nlmsgerr)) ||
	    ack.nh.nlmsg_type != NLMSG_ERROR) {
		errno = EPROTO;
		goto out;
	}
	if (ack.err.error && ack.err.error != -EEXIST) {
		errno = -ack.err.error;
		goto out;
	}
	ret = 0;
out:
	if (ret)
		klog("android: policy rule for %s/%d: %s", addr, req.frh.dst_len, strerror(errno));
	if (s >= 0)
		close(s);
	return ret;
}

/* has the host enumerated the composite gadget? (usb0 has carrier once NCM is configured) */
static int gadget_wait_host(int seconds)
{
	int i;

	for (i = 0; i < seconds * 10; i++) {
		if (read_int_file("/sys/class/net/usb0/carrier") == 1)
			return 0;
		usleep(100000);
	}
	return -1;
}

static int read_full(int fd, void *buf, size_t n)
{
	size_t got = 0;

	while (got < n) {
		ssize_t r = read(fd, (char *)buf + got, n - got);

		if (r < 0 && errno == EINTR)
			continue;
		if (r <= 0)
			return -1;
		got += r;
	}
	return 0;
}

static uint64_t be64(const unsigned char *p)
{
	uint64_t v = 0;
	int i;

	for (i = 0; i < 8; i++)
		v = v << 8 | p[i];
	return v;
}

/*
 * NBD "fixed newstyle" negotiation for the default export, as far as the kernel needs
 * it: returns the connected socket, the export size and the transmission flags.
 */
static int nbd_negotiate(const char *host, int port, uint64_t *size, unsigned int *flags)
{
	static const unsigned char opt_export_name[] = {
		'I', 'H', 'A', 'V', 'E', 'O', 'P', 'T', 0, 0, 0, 1, 0, 0, 0, 0 };
	struct sockaddr_in sa = { .sin_family = AF_INET, .sin_port = htons(port) };
	unsigned char buf[152], cflags[4] = { 0, 0, 0, 1 };	/* fixed newstyle */
	struct timeval tmo = { .tv_sec = 4 }, none = { 0 };
	unsigned int hflags;
	int s, one = 1;

	if (inet_pton(AF_INET, host, &sa.sin_addr) != 1)
		return -1;
	s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0)
		return -1;
	/*
	 * Nothing here may wait for ever: once an attach sat in this function until the
	 * dead-man timer fired, with the first device already attached.
	 */
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tmo, sizeof(tmo));
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tmo, sizeof(tmo));
	if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0)
		goto fail;
	setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
	if (read_full(s, buf, 18) || memcmp(buf, "NBDMAGICIHAVEOPT", 16)) {
		errno = EPROTO;
		goto fail;
	}
	hflags = buf[16] << 8 | buf[17];
	if (hflags & 2)
		cflags[3] |= 2;				/* no zeroes after the export data */
	if (write(s, cflags, 4) != 4 ||
	    write(s, opt_export_name, sizeof(opt_export_name)) != sizeof(opt_export_name))
		goto fail;
	if (read_full(s, buf, 10) || (!(hflags & 2) && read_full(s, buf + 10, 124))) {
		errno = EPROTO;
		goto fail;
	}
	*size = be64(buf);
	*flags = buf[8] << 8 | buf[9];
	/* the kernel's NBD client has timeouts of its own */
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &none, sizeof(none));
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &none, sizeof(none));
	return s;
fail:
	close(s);
	return -1;
}

/* attach one export to /dev/nbdN; a child process stays in NBD_DO_IT for its lifetime */
static int nbd_attach(const char *dev, const char *host, int port)
{
	unsigned int flags;
	uint64_t size;
	int s, fd;
	pid_t pid;

	s = nbd_negotiate(host, port, &size, &flags);
	if (s < 0)
		return -1;
	fd = open(dev, O_RDWR);
	if (fd < 0) {
		klog("android: open %s: %s", dev, strerror(errno));
		close(s);
		return -1;
	}
	if (ioctl(fd, NBD_SET_BLKSIZE, 4096UL) < 0 ||
	    ioctl(fd, NBD_SET_SIZE_BLOCKS, (unsigned long)(size / 4096)) < 0 ||
	    ioctl(fd, NBD_CLEAR_SOCK) < 0 ||
	    ioctl(fd, NBD_SET_FLAGS, (unsigned long)flags) < 0 ||
	    ioctl(fd, NBD_SET_SOCK, s) < 0) {
		klog("android: setting up %s: %s", dev, strerror(errno));
		close(fd);
		close(s);
		return -1;
	}
	pid = fork();
	if (pid == 0) {
		int nul = open("/dev/null", O_RDWR);

		/*
		 * This process is the connection for as long as it lives. Its own session and
		 * no file of the caller's: a shell that started it must not wait for it, and
		 * a Ctrl-C for the shell's command must not take the block device away.
		 */
		setsid();
		if (nul >= 0) {
			dup2(nul, 0);
			dup2(nul, 1);
			dup2(nul, 2);
			if (nul > 2)
				close(nul);
		}
		close(s);
		ioctl(fd, NBD_DO_IT);
		klog("android: %s: connection to %s:%d ended: %s", dev, host, port, strerror(errno));
		_exit(1);
	}
	klog("android: %s is %s:%d, %llu MiB, flags %#x%s", dev, host, port,
	     (unsigned long long)(size >> 20), flags, flags & 2 ? " (read-only)" : "");
	close(fd);
	close(s);
	return pid < 0 ? -1 : 0;
}

/* the gadget switch of the Android handover on its own, for testing */
/*
 * A dm-crypt device on top of a network block device, so that what crosses the USB
 * link is ciphertext. Not for secrecy (the key is in the boot image): the tablet's
 * high-speed receiver cannot take certain bit patterns. One 1448-byte segment of the
 * system image, three quarters of it 0xCC (ARM code padding), was never received, in
 * any number of retransmissions, and stopped the fourth LineageOS boot for good
 * (2026-11-23). TCP retransmits the same bytes; dm-crypt makes sure they are never
 * such a pattern, in either direction. AES-XTS, 4096-byte sectors, the sector number
 * as tweak: the host encrypts the read-only images the same way (nbd-encrypt.py).
 */
static int dm_crypt(const char *name, const char *backing, const char *cipher, const char *key)
{
	union {
		struct dm_ioctl io;
		char raw[1024];
	} b;
	struct dm_target_spec *spec;
	uint64_t bytes = 0;
	int ctl, fd, n, ret = -1;

	fd = open(backing, O_RDONLY | O_CLOEXEC);
	if (fd < 0 || ioctl(fd, BLKGETSIZE64, &bytes) < 0 || bytes < 4096) {
		klog("android: size of %s: %s", backing, strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	close(fd);
	ctl = open("/dev/mapper/control", O_RDWR | O_CLOEXEC);
	if (ctl < 0) {
		klog("android: /dev/mapper/control: %s", strerror(errno));
		return -1;
	}

#define DM_INIT()							\
	do {								\
		memset(&b, 0, sizeof(b));				\
		b.io.version[0] = 4;					\
		b.io.data_size = sizeof(b);				\
		b.io.data_start = sizeof(struct dm_ioctl);		\
		snprintf(b.io.name, sizeof(b.io.name), "%s", name);	\
	} while (0)

	DM_INIT();
	if (ioctl(ctl, DM_DEV_CREATE, &b.io) < 0) {
		klog("android: dm create %s: %s", name, strerror(errno));
		goto out;
	}
	DM_INIT();
	b.io.target_count = 1;
	spec = (struct dm_target_spec *)(b.raw + b.io.data_start);
	spec->sector_start = 0;
	spec->length = (bytes / 4096) * 8;
	if (cipher && cipher[0]) {
		snprintf(spec->target_type, sizeof(spec->target_type), "crypt");
		n = snprintf((char *)(spec + 1), sizeof(b) - b.io.data_start - sizeof(*spec),
			     "%s %s 0 %s 0 2 sector_size:4096 iv_large_sectors", cipher, key,
			     backing);
	} else {
		/*
		 * No cipher: the same device name and number over a plain image. Two
		 * targets, not one, because device-mapper hands the ioctls of a
		 * single-target table through to the device below, and toybox umount
		 * sends LOOP_CLR_FD to the device of whatever it has just unmounted.
		 * Through one linear target that reached the loop device with dm as
		 * its only opener, which puts it in rundown: every read and write of
		 * the image fails from then on, and ext4 panics. One umount of a bind
		 * mount of a file on /data was enough.
		 */
		uint64_t half = (spec->length / 2) & ~7ull;
		struct dm_target_spec *second;

		cipher = "linear";
		snprintf(spec->target_type, sizeof(spec->target_type), "linear");
		n = snprintf((char *)(spec + 1), sizeof(b) - b.io.data_start - sizeof(*spec),
			     "%s 0", backing);
		if (half) {
			spec->next = (sizeof(*spec) + n + 1 + 7) & ~7u;
			second = (struct dm_target_spec *)((char *)spec + spec->next);
			second->sector_start = half;
			second->length = spec->length - half;
			spec->length = half;
			snprintf(second->target_type, sizeof(second->target_type), "linear");
			n = snprintf((char *)(second + 1),
				     sizeof(b) - ((char *)(second + 1) - b.raw), "%s %llu",
				     backing, (unsigned long long)half);
			b.io.target_count = 2;
			spec = second;
		}
	}
	spec->next = (sizeof(*spec) + n + 1 + 7) & ~7u;
	if (ioctl(ctl, DM_TABLE_LOAD, &b.io) < 0) {
		klog("android: dm table for %s: %s", name, strerror(errno));
		goto remove;
	}
	DM_INIT();
	if (ioctl(ctl, DM_DEV_SUSPEND, &b.io) < 0) {	/* without the suspend flag: resume */
		klog("android: dm resume %s: %s", name, strerror(errno));
		goto remove;
	}
	klog("android: %s is %s on %s, %llu MiB", name, cipher, backing,
	     (unsigned long long)(bytes >> 20));
	ret = 0;
	goto out;
remove:
	DM_INIT();
	ioctl(ctl, DM_DEV_REMOVE, &b.io);
#undef DM_INIT
out:
	close(ctl);
	return ret;
}

/*
 * A loop device over an image file, with 4096-byte blocks and direct I/O, so that the
 * file's pages are not cached twice. Returns the device's name in dev.
 */
static int loop_attach(const char *path, int ro, char *dev, size_t devlen)
{
	struct loop_config cfg;
	int ctl, fd, lfd, n;

	fd = open(path, (ro ? O_RDONLY : O_RDWR) | O_CLOEXEC);
	if (fd < 0) {
		klog("android: %s: %s", path, strerror(errno));
		return -1;
	}
	ctl = open("/dev/loop-control", O_RDWR | O_CLOEXEC);
	n = ctl >= 0 ? ioctl(ctl, LOOP_CTL_GET_FREE) : -1;
	if (ctl >= 0)
		close(ctl);
	if (n < 0) {
		klog("android: no free loop device: %s", strerror(errno));
		close(fd);
		return -1;
	}
	snprintf(dev, devlen, "/dev/loop%d", n);
	lfd = open(dev, O_RDWR | O_CLOEXEC);
	if (lfd < 0) {
		klog("android: %s: %s", dev, strerror(errno));
		close(fd);
		return -1;
	}
	memset(&cfg, 0, sizeof(cfg));
	cfg.fd = fd;
	cfg.block_size = 4096;
	cfg.info.lo_flags = LO_FLAGS_DIRECT_IO | (ro ? LO_FLAGS_READ_ONLY : 0);
	snprintf((char *)cfg.info.lo_file_name, sizeof(cfg.info.lo_file_name), "%.63s", path);
	if (ioctl(lfd, LOOP_CONFIGURE, &cfg) < 0) {
		/* without direct I/O, if the file system under it will not have it */
		cfg.info.lo_flags &= ~LO_FLAGS_DIRECT_IO;
		if (ioctl(lfd, LOOP_CONFIGURE, &cfg) < 0) {
			klog("android: LOOP_CONFIGURE %s on %s: %s", path, dev, strerror(errno));
			close(lfd);
			close(fd);
			return -1;
		}
	}
	close(lfd);
	close(fd);
	return 0;
}

/*
 * Android from image files on a partition of the tablet itself, no host needed: mount
 * the partition, put a loop device on each image, and let go of the mount point again
 * (the loop devices keep the file system; Android's init would stop at a mount it
 * cannot move into its new root). A missing image with a size is created empty and
 * sparse, which is how the data and metadata images start: Android formats a device
 * whose first block reads as zeros.
 */
static const char *local_mnt = "/host";
struct local_image { char name[64]; long mb; int ro; };

static int local_images(const char *part, const char *dir, const struct local_image *img,
			int count, const char *cipher, const char *key)
{
	char path[320], dev[32], name[32];
	int i, tries;

	mkdir(local_mnt, 0700);
	/* the eMMC is probed in the background */
	for (tries = 0; tries < 100 && access(part, F_OK) < 0; tries++)
		usleep(100000);
	if (mount(part, local_mnt, "ext4", MS_NOATIME, NULL) < 0) {
		klog("android: mount %s: %s", part, strerror(errno));
		return -1;
	}
	for (i = 0; i < count; i++) {
		snprintf(path, sizeof(path), "%s/%.63s/%.63s", local_mnt, dir, img[i].name);
		if (access(path, F_OK) < 0 && img[i].mb > 0) {
			int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);

			if (fd < 0 || ftruncate(fd, (off_t)img[i].mb << 20) < 0) {
				klog("android: create %s: %s", path, strerror(errno));
				if (fd >= 0)
					close(fd);
				goto fail;
			}
			close(fd);
			klog("android: created %s, %ld MiB, empty", path, img[i].mb);
		}
		if (loop_attach(path, img[i].ro, dev, sizeof(dev)) < 0)
			goto fail;
		snprintf(name, sizeof(name), "cappu-crypt%d", i);
		if (dm_crypt(name, dev, cipher, key) < 0)
			goto fail;
	}
	umount2(local_mnt, MNT_DETACH);
	return 0;
fail:
	umount2(local_mnt, MNT_DETACH);
	return -1;
}

/*
 * Give the blocks of a file that hold only zeros back to the file system (the image
 * tools on Android write them out). The file reads the same afterwards.
 */
static int dig_holes(const char *path)
{
	static char buf[1 << 20], zero[1 << 20];
	long long off = 0, freed = 0;
	int fd = open(path, O_RDWR | O_CLOEXEC);
	ssize_t n;

	if (fd < 0) {
		perror(path);
		return 1;
	}
	while ((n = pread(fd, buf, sizeof(buf), off)) > 0) {
		if (n == sizeof(buf) && !memcmp(buf, zero, sizeof(buf))) {
			if (fallocate(fd, FALLOC_FL_PUNCH_HOLE | FALLOC_FL_KEEP_SIZE, off, n) < 0) {
				perror("fallocate");
				close(fd);
				return 1;
			}
			freed += n;
		}
		off += n;
	}
	fsync(fd);
	close(fd);
	printf("%s: %lld MiB of zeros released\n", path, freed >> 20);
	return n < 0;
}

static int gadget_net_test(void)
{
	int tries;

	if (gadget_setup("02:77:00:00:00:02", "02:77:00:00:00:01") < 0)
		return 1;
	for (tries = 0; tries < 50 && if_config("usb0", "10.77.0.2", "255.255.255.0") < 0; tries++)
		usleep(100000);
	if (tries == 50 || gadget_wait_host(30) < 0) {
		gadget_revert("the host did not take up the network link");
		return 1;
	}
	klog("gadget: the host is on the network link");
	return 0;
}

static int nbdprobe(const char *host, int port)
{
	unsigned int flags;
	uint64_t size;
	int s = nbd_negotiate(host, port, &size, &flags);

	if (s < 0) {
		printf("nbdprobe: %s:%d: %s\n", host, port, strerror(errno));
		return 1;
	}
	printf("nbdprobe: %s:%d: %llu bytes, flags %#x\n", host, port, (unsigned long long)size, flags);
	close(s);
	return 0;
}

/*
 * /android-boot.conf, one setting per line:
 *   ip TABLET_ADDR NETMASK HOST_ADDR
 *   mac TABLET_MAC HOST_MAC
 *   nbd /dev/nbdN PORT
 *   crypt CIPHER HEXKEY	(dm-crypt on every nbd device, in their order: dm-0, dm-1, ...)
 *   sleep on		(standalone boot only: do not take the "cappu-bringup" wakelock)
 *   local PARTITION DIR	(standalone: image files in DIR on PARTITION, see "image")
 *   image NAME ro|MiB
 *   lvm PARTITION VG	(standalone: logical volumes; PARTITION is a device path or the
 *			 name of a GPT partition)
 *   volume NAME [ro]	(Android's volumes in the order of its fstab: dm-0, dm-1, ...)
 *   linux LV [INIT]	(a volume with a Linux root file system, for the boot menu)
 *   menu SECONDS [android|linux|rescue|stock]
 *			(show the boot menu; start the default after SECONDS, 0 = wait)
 *   loader LV		(the menu lists the boot entries on this volume of the "lvm" group
 *			 and starts them with kexec; the built-in Android and Linux entries
 *			 are what it shows when the volume cannot be read; see loader_boot())
 *   shell TTY		(where the command shell listens; default /dev/ttyGS0, the USB
 *			 serial gadget)
 *   gadget off		(standalone boots: leave the USB gadget alone, for a system
 *			 that sets up its own)
 */
struct volume { char name[64]; int ro; };

static struct boot_conf {
	int read;
	char ip[32], mask[32], host[32], dev_mac[32], host_mac[32];
	char cipher[48], key[260], local_part[64], local_dir[64], sleep_conf[8];
	struct local_image img[8];
	struct { char dev[32]; int port; } nbd[8];
	int n_nbd, n_img;
	char lvm_part[64], lvm_vg[64];
	struct volume vol[8];
	int n_vol;
	char linux_lv[64], linux_init[64], loader_lv[64];
	int menu, menu_seconds;
	char menu_default[16];
	char shell_tty[64], gadget[8];
} bc = {
	.shell_tty = "/dev/ttyGS0",
	.ip = "10.77.0.2", .mask = "255.255.255.0", .host = "10.77.0.1",
	.dev_mac = "02:77:00:00:00:02", .host_mac = "02:77:00:00:00:01",
};

static const char *conf_path = ANDROID_CONF;	/* "daemon" reads another file */

static void conf_read(void)
{
	static char line[400];
	FILE *f;

	if (bc.read)
		return;
	bc.read = 1;
	f = fopen(conf_path, "r");
	while (f && fgets(line, sizeof(line), f)) {
		if (sscanf(line, "ip %31s %31s %31s", bc.ip, bc.mask, bc.host) == 3 ||
		    sscanf(line, "mac %31s %31s", bc.dev_mac, bc.host_mac) == 2 ||
		    sscanf(line, "crypt %47s %259s", bc.cipher, bc.key) == 2 ||
		    sscanf(line, "sleep %7s", bc.sleep_conf) == 1 ||
		    sscanf(line, "local %63s %63s", bc.local_part, bc.local_dir) == 2 ||
		    sscanf(line, "lvm %63s %63s", bc.lvm_part, bc.lvm_vg) == 2 ||
		    sscanf(line, "shell %63s", bc.shell_tty) == 1 ||
		    sscanf(line, "loader %63s", bc.loader_lv) == 1 ||
		    sscanf(line, "gadget %7s", bc.gadget) == 1)
			continue;
		if (!strncmp(line, "menu ", 5)) {
			bc.menu = 1;
			sscanf(line, "menu %d %15s", &bc.menu_seconds, bc.menu_default);
			continue;
		}
		if (!strncmp(line, "linux ", 6)) {
			sscanf(line, "linux %63s %63s", bc.linux_lv, bc.linux_init);
			continue;
		}
		if (bc.n_vol < 8 && !strncmp(line, "volume ", 7)) {
			char mode[16] = "";

			if (sscanf(line, "volume %63s %15s", bc.vol[bc.n_vol].name, mode) >= 1) {
				bc.vol[bc.n_vol].ro = !strcmp(mode, "ro");
				bc.n_vol++;
			}
			continue;
		}
		if (bc.n_img < 8 && !strncmp(line, "image ", 6)) {
			char mode[16] = "";

			bc.img[bc.n_img].mb = 0;
			if (sscanf(line, "image %63s %15s", bc.img[bc.n_img].name, mode) >= 1) {
				bc.img[bc.n_img].ro = !strcmp(mode, "ro");
				if (!bc.img[bc.n_img].ro)
					bc.img[bc.n_img].mb = atol(mode);
				bc.n_img++;
			}
			continue;
		}
		if (bc.n_nbd < 8 &&
		    sscanf(line, "nbd %31s %d", bc.nbd[bc.n_nbd].dev, &bc.nbd[bc.n_nbd].port) == 2)
			bc.n_nbd++;
	}
	if (f)
		fclose(f);
}

/* Run a program and wait for it. What it prints goes to the kernel log, line by line. */
static int run_tool(char *const argv[])
{
	const char *base = strrchr(argv[0], '/');
	char line[400];
	int p[2], status = 0;
	pid_t pid;
	FILE *f;

	base = base ? base + 1 : argv[0];
	if (pipe(p) < 0) {
		klog("%s: pipe: %s", base, strerror(errno));
		return -1;
	}
	pid = fork();
	if (pid < 0) {
		klog("%s: fork: %s", base, strerror(errno));
		close(p[0]);
		close(p[1]);
		return -1;
	}
	if (pid == 0) {
		int nul = open("/dev/null", O_RDONLY);

		close(p[0]);
		dup2(nul, 0);
		dup2(p[1], 1);
		dup2(p[1], 2);
		if (nul > 2)
			close(nul);
		if (p[1] > 2)
			close(p[1]);
		execv(argv[0], argv);
		dprintf(2, "exec %s: %s\n", argv[0], strerror(errno));
		_exit(127);
	}
	close(p[1]);
	f = fdopen(p[0], "r");
	while (f && fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\n")] = 0;
		if (line[0])
			klog("%s: %s", base, line);
	}
	if (f)
		fclose(f);
	else
		close(p[0]);
	while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
		;
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

/*
 * Logical volumes. One partition of the eMMC is an LVM physical volume, and every
 * system but LineageOS 19.1 lives in volumes of its group: they can be made, grown and
 * removed without touching the partition table again, and no system's files sit inside
 * another system's file system. The lvm tool in the initramfs does the work (settings
 * in /etc/lvm/lvm.conf: no udev, only the eMMC's partitions are looked at).
 */
#define LVM	"/bin/lvm"

/* dm-N of the device-mapper device called NAME, or -1 */
static int dm_minor_of(const char *name)
{
	char path[64], have[160];
	int n;

	for (n = 0; n < 32; n++) {
		FILE *f;

		snprintf(path, sizeof(path), "/sys/block/dm-%d/dm/name", n);
		f = fopen(path, "r");
		if (!f)
			continue;
		if (!fgets(have, sizeof(have), f))
			have[0] = 0;
		fclose(f);
		have[strcspn(have, "\n")] = 0;
		if (!strcmp(have, name))
			return n;
	}
	return -1;
}

static int lvm_wait_part(void)
{
	char dev[300];
	int tries;

	/* the eMMC is probed in the background */
	for (tries = 0; tries < 100; tries++) {
		if (bc.lvm_part[0] == '/' ? access(bc.lvm_part, F_OK) == 0 :
		    partition_by_name("", bc.lvm_part, dev, sizeof(dev)))
			return 0;
		usleep(100000);
	}
	klog("lvm: no partition %s", bc.lvm_part);
	return -1;
}

/* Activate one volume; returns the number of its dm device, or -1. */
static int lvm_activate(const char *lv, int ro)
{
	static char target[140], config[220], name[140];
	char *argv[8];
	int n = 0, ret;

	if (strchr(lv, '-') || strchr(bc.lvm_vg, '-')) {
		/* device-mapper doubles them in the device's name; keep to underscores */
		klog("lvm: no '-' in the names of volumes and groups (%s/%s)", bc.lvm_vg, lv);
		return -1;
	}
	mkdir("/run", 0755);
	mkdir("/run/lock", 0755);
	mkdir("/run/lock/lvm", 0700);
	snprintf(target, sizeof(target), "%s/%s", bc.lvm_vg, lv);
	snprintf(name, sizeof(name), "%s-%s", bc.lvm_vg, lv);
	argv[n++] = LVM;
	argv[n++] = "lvchange";
	argv[n++] = "-ay";
	argv[n++] = "--sysinit";
	if (ro) {
		/* read-only for this activation; the volume's own flag is not changed */
		snprintf(config, sizeof(config), "activation{read_only_volume_list=[\"%s\"]}",
			 target);
		argv[n++] = "--config";
		argv[n++] = config;
	}
	argv[n++] = target;
	argv[n] = NULL;
	ret = run_tool(argv);
	if (ret != 0) {
		klog("lvm: activating %s: exit %d", target, ret);
		return -1;
	}
	ret = dm_minor_of(name);
	if (ret < 0)
		klog("lvm: %s is not there after its activation", name);
	return ret;
}

/*
 * Android's volumes, in the order of the configuration. Its fstab knows them by
 * number (dm-0, dm-1, ...), so a volume that comes up under another number stops the
 * boot here: better no Android than one with /data mounted from the wrong device.
 */
static int lvm_volumes(void)
{
	int i, minor;

	if (lvm_wait_part() < 0)
		return -1;
	for (i = 0; i < bc.n_vol; i++) {
		minor = lvm_activate(bc.vol[i].name, bc.vol[i].ro);
		if (minor < 0)
			return -1;
		if (minor != i) {
			klog("lvm: %s is dm-%d, the fstab expects dm-%d", bc.vol[i].name, minor, i);
			return -1;
		}
		klog("lvm: dm-%d is %s/%s%s", i, bc.lvm_vg, bc.vol[i].name,
		     bc.vol[i].ro ? " (read-only)" : "");
	}
	return 0;
}

static void standalone_gadget(void)
{
	int tries;

	if (!strcmp(bc.gadget, "off"))
		return;
	if (gadget_setup(bc.dev_mac, bc.host_mac) == 0) {
		for (tries = 0; tries < 50 && if_config("usb0", bc.ip, bc.mask) < 0; tries++)
			usleep(100000);
		rule_subnet_to_main(bc.ip, bc.mask);
	}
}

static int android_boot(void)
{
	const char *ip = bc.ip, *mask = bc.mask, *host = bc.host;
	const char *dev_mac = bc.dev_mac, *host_mac = bc.host_mac;
	const char *cipher = bc.cipher, *key = bc.key;
	const char *local_part = bc.local_part, *local_dir = bc.local_dir;
	const char *sleep_conf = bc.sleep_conf;
	int n_nbd, n_img, i, tries, standalone;
	pid_t pid;

	conf_read();
	n_nbd = bc.n_nbd;
	n_img = bc.n_img;
	standalone = local_part[0] || bc.lvm_vg[0];

	if (bc.lvm_vg[0]) {
		/* standing alone, as below, with volumes in the place of image files */
		standalone_gadget();
		if (lvm_volumes() < 0)
			return -1;
		if (host_seen)
			host_seen->limit = 0;
		klog("android: %d volumes of %s on %s", bc.n_vol, bc.lvm_vg, bc.lvm_part);
		goto handover;
	}

	if (local_part[0]) {
		/*
		 * Standing alone. The gadget and its address are there for a host that
		 * may be plugged in (adb on the network link, the serial shell), and
		 * nothing waits for one: no restart when the host stays silent.
		 */
		standalone_gadget();
		if (local_images(local_part, local_dir, bc.img, n_img, cipher, key) < 0)
			return -1;
		if (host_seen)
			host_seen->limit = 0;
		/*
		 * The fastboot flag stays set (cappu_spike.fastboot would take it
		 * back): a reset from this kernel straight into the stock one ends in
		 * a restart loop every 16 s, seen twice. So every exit from here goes
		 * to LK's fastboot, and from there "fastboot reboot" or a long press
		 * of the power key starts the regular system.
		 */
		klog("android: %d images from %s on %s", n_img, local_dir, local_part);
		goto handover;
	}

	nbd_root = 1;		/* from here on the port is the root filesystem: no "@usb-host" */
	if (usbhost)
		usbhost->tethered = 1;
	if (gadget_setup(dev_mac, host_mac) < 0)
		return -1;
	/* usb0 exists once the function is bound; the host needs a moment to enumerate */
	for (tries = 0; tries < 50 && if_config("usb0", ip, mask) < 0; tries++)
		usleep(100000);
	if (tries == 50 || gadget_wait_host(30) < 0) {
		gadget_revert("the host did not take up the network link");
		return -1;
	}
	if (rule_subnet_to_main(ip, mask) < 0) {
		gadget_revert("no routing policy rule for the link");
		return -1;
	}
	klog("android: usb0 is %s, host %s, %d block devices to attach", ip, host, n_nbd);

	for (i = 0; i < n_nbd; i++) {
		/* the host brings its side up and starts serving when it sees the link */
		for (tries = 0; tries < 300 && nbd_attach(bc.nbd[i].dev, host, bc.nbd[i].port) < 0; tries++)
			usleep(200000);
		if (tries == 300) {
			klog("android: no answer from %s:%d for %s", host, bc.nbd[i].port, bc.nbd[i].dev);
			gadget_revert("no block device server on the host");
			return -1;
		}
	}

	for (i = 0; cipher[0] && i < n_nbd; i++) {
		char name[32];

		snprintf(name, sizeof(name), "cappu-crypt%d", i);
		if (dm_crypt(name, bc.nbd[i].dev, cipher, key) < 0) {
			gadget_revert("no dm-crypt device");
			return -1;
		}
	}

handover:
	/*
	 * Android suspends when nothing holds a wakelock, and a suspended tablet drops
	 * the link its root filesystem comes over: that boot has a lock of its own,
	 * which nothing ever releases. "cappu-bringup" is the lock of both boots and
	 * the one that may go: Android's init.cappu.rc releases it once the system is
	 * up if persist.vendor.cappu.sleep is 1, and a standalone boot whose
	 * configuration says "sleep on" does not take it at all. Without either the
	 * tablet never suspends, as before.
	 */
	if (!standalone)
		write_file("/sys/power/wake_lock", "cappu-netroot");
	if (standalone && !strcmp(sleep_conf, "on"))
		klog("android: \"sleep on\": no bring-up wakelock, Android may suspend");
	else
		write_file("/sys/power/wake_lock", "cappu-bringup");

	/* the host is there, and /tmp with the flag file is about to go */
	if (deadman_pid > 0) {
		kill(deadman_pid, SIGKILL);
		waitpid(deadman_pid, NULL, 0);
	}

	/* the shell stays, in a child, and enters init's root for each command */
	android_handover = mono_now();
	pid = fork();
	if (pid == 0) {
		android_mode = 1;
		_exit(serve(bc.shell_tty));
	}

	/*
	 * Errors and worse only on the consoles from here on. In permissive mode every
	 * SELinux denial is a kernel log line (thousands during a boot), and at the
	 * spike's loglevel 8 each one is drawn on the framebuffer console and sent down
	 * the serial gadget, in between the replies to the host's shell commands. A
	 * console line is also written with interrupts off, and a repeating driver
	 * warning was a steady source of late interrupts under Android. Everything is
	 * still in dmesg.
	 */
	write_file("/proc/sys/kernel/printk", "4");

	/* Android's init mounts these itself and takes a second mount of proc or sysfs as an error */
	sync();
	umount2("/tmp", MNT_DETACH);
	umount2("/sys/kernel/config", MNT_DETACH);
	umount2("/sys/kernel/debug", MNT_DETACH);
	umount2("/sys/fs/pstore", MNT_DETACH);
	umount2("/sys", MNT_DETACH);
	umount2("/proc", MNT_DETACH);
	umount2("/dev", MNT_DETACH);
	execl(ANDROID_INIT, "init", (char *)NULL);
	return -1;
}

/*
 * The kernel's messages off the panel (on = 1) or back on it. The VT console prints on
 * whichever terminal is in front unless told another one; the second terminal exists
 * once it has been opened, and nobody looks at it. The log itself is not touched: it
 * is still in dmesg, in ramoops and on the serial gadget. What the panel showed before
 * this ran (a second or two of boot messages) is wiped.
 */
static void screen_quiet(int on)
{
	char arg[2] = { TIOCL_SETKMSGREDIRECT, on ? 2 : 0 };
	static const char wipe[] = "\033[2J\033[H\033[?25l";
	int fd = open(on ? "/dev/tty2" : "/dev/tty1", O_RDWR | O_NOCTTY | O_CLOEXEC);

	if (fd < 0) {
		klog("screen: open: %s", strerror(errno));
		return;
	}
	if (ioctl(fd, TIOCLINUX, arg) < 0)
		klog("screen: TIOCL_SETKMSGREDIRECT %d: %s", arg[1], strerror(errno));
	close(fd);
	if (!on)
		return;
	fd = open("/dev/tty1", O_WRONLY | O_NOCTTY | O_CLOEXEC);
	if (fd >= 0) {
		if (write(fd, wipe, sizeof(wipe) - 1) < 0)
			klog("screen: write tty1: %s", strerror(errno));
		close(fd);
	}
}

/*
 * The keys the boot menu takes: the volume keys (the keypad matrix) and the power key
 * (the PMIC), each an input device of its own, and the arrow keys and Enter of a USB
 * keyboard. The devices come up while the menu is already on the panel, so the caller
 * opens them again until it has seen them.
 */
#define MENU_KEYDEVS	8

static int key_wanted(int code)
{
	return code == KEY_VOLUMEUP || code == KEY_VOLUMEDOWN || code == KEY_POWER ||
	       code == KEY_UP || code == KEY_DOWN || code == KEY_ENTER;
}

static int keys_open(int *fds)
{
	static const int want[] = { KEY_VOLUMEUP, KEY_VOLUMEDOWN, KEY_POWER, KEY_ENTER };
	unsigned long bits[KEY_MAX / (8 * sizeof(long)) + 1];
	int n = 0, i;
	unsigned int k;

	for (i = 0; i < 16 && n < MENU_KEYDEVS; i++) {
		char path[32];
		int fd, has = 0;

		snprintf(path, sizeof(path), "/dev/input/event%d", i);
		fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		memset(bits, 0, sizeof(bits));
		if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) >= 0)
			for (k = 0; k < sizeof(want) / sizeof(want[0]); k++)
				has |= !!(bits[want[k] / (8 * sizeof(long))] &
					  (1ul << (want[k] % (8 * sizeof(long)))));
		if (has)
			fds[n++] = fd;
		else
			close(fd);
	}
	return n;
}

/* The code of the next key pressed on any of the devices, 0 after MS milliseconds. */
static int key_wait(int *fds, int n, int ms)
{
	struct pollfd p[MENU_KEYDEVS];
	struct timespec t0, t;
	int i, left = ms;

	clock_gettime(CLOCK_MONOTONIC, &t0);
	for (;;) {
		for (i = 0; i < n; i++) {
			p[i].fd = fds[i];
			p[i].events = POLLIN;
		}
		if (poll(p, n, left) > 0) {
			for (i = 0; i < n; i++) {
				struct input_event ev;

				while (read(fds[i], &ev, sizeof(ev)) == sizeof(ev))
					if (ev.type == EV_KEY && ev.value == 1 && key_wanted(ev.code))
						return ev.code;
			}
		}
		clock_gettime(CLOCK_MONOTONIC, &t);
		left = ms - (int)((t.tv_sec - t0.tv_sec) * 1000 + (t.tv_nsec - t0.tv_nsec) / 1000000);
		if (left <= 0)
			return 0;
	}
}

/* The restart that waits for a host session, not needed once somebody is there. */
static void deadman_stop(void)
{
	if (deadman_pid > 0) {
		kill(deadman_pid, SIGKILL);
		waitpid(deadman_pid, NULL, 0);
		deadman_pid = 0;
	}
}

/*
 * Boot entries. The volume of the "loader" line is laid out as the Boot Loader
 * Specification's boot partition: /loader/entries/NAME.conf holds one type #1 entry
 * ("title", "version", "sort-key", "machine-id", "linux", any number of "initrd" and
 * "options" lines, the latter joined), and /loader/loader.conf has "default GLOB",
 * matched against the entry names, and "timeout SECONDS" (0 waits for a key, unlike
 * systemd-boot, where it means no menu). The file /loader/oneshot names the entry for
 * the next start only and is removed once read. Ubuntu writes its entries with
 * kernel-install (layout=bls); LineageOS 24's is installed by
 * tools/multiboot/install-boot-entry.sh.
 *
 * kexec_file_load() hands the next kernel the device tree this one was started with
 * (LK's, with its /chosen), so a "devicetree" line is not used.
 */
#define LOADER_MNT	"/boot"	/* where init mounts the volume; "entries" reads any directory */
#define LOADER_MAX	32

struct bls_entry {
	char id[128], title[128], version[64], sort_key[64], machine_id[40];
	char linux_path[192], initrd[4][192], options[2048];
	int n_initrd;
};

static struct bls_entry bls[LOADER_MAX];
static int n_bls, loader_timeout = -1;
static const char *loader_root = LOADER_MNT;
static char loader_default[128], loader_oneshot[128];

static char *trim(char *s)
{
	char *e;

	while (*s == ' ' || *s == '\t')
		s++;
	e = s + strlen(s);
	while (e > s && strchr(" \t\r\n", e[-1]))
		*--e = 0;
	return s;
}

/* A file named by an entry: on the loader volume, with no way out of it. */
static int bls_file_ok(const char *entry, const char *p)
{
	char path[256];

	if (p[0] != '/' || strstr(p, "..")) {
		klog("loader: %s: path \"%s\" not taken (must start with / and have no ..)", entry, p);
		return 0;
	}
	snprintf(path, sizeof(path), "%s%s", loader_root, p);
	if (access(path, R_OK) < 0) {
		klog("loader: %s: %s: %s", entry, p, strerror(errno));
		return 0;
	}
	return 1;
}

static int bls_read(const char *file, struct bls_entry *e)
{
	static char line[2304];
	char path[320], *k, *v;
	size_t n;
	FILE *f;
	int i;

	memset(e, 0, sizeof(*e));
	snprintf(e->id, sizeof(e->id), "%.*s", (int)(strlen(file) - 5), file);
	snprintf(path, sizeof(path), "%s/loader/entries/%s", loader_root, file);
	f = fopen(path, "re");
	if (!f) {
		klog("loader: %s: %s", path, strerror(errno));
		return -1;
	}
	while (fgets(line, sizeof(line), f)) {
		k = trim(line);
		if (!*k || *k == '#')
			continue;
		v = k + strcspn(k, " \t");
		if (*v)
			*v++ = 0;
		v = trim(v);
		if (!strcmp(k, "title"))
			snprintf(e->title, sizeof(e->title), "%s", v);
		else if (!strcmp(k, "version"))
			snprintf(e->version, sizeof(e->version), "%s", v);
		else if (!strcmp(k, "sort-key"))
			snprintf(e->sort_key, sizeof(e->sort_key), "%s", v);
		else if (!strcmp(k, "machine-id"))
			snprintf(e->machine_id, sizeof(e->machine_id), "%s", v);
		else if (!strcmp(k, "linux"))
			snprintf(e->linux_path, sizeof(e->linux_path), "%s", v);
		else if (!strcmp(k, "initrd") && e->n_initrd < 4)
			snprintf(e->initrd[e->n_initrd++], sizeof(e->initrd[0]), "%s", v);
		else if (!strcmp(k, "initrd"))
			klog("loader: %s: more than 4 initrd lines, \"%s\" left out", e->id, v);
		else if (!strcmp(k, "options")) {
			n = strlen(e->options);
			snprintf(e->options + n, sizeof(e->options) - n, "%s%s", n ? " " : "", v);
		} else if (!strcmp(k, "devicetree") || !strcmp(k, "devicetree-overlay"))
			klog("loader: %s: \"%s\" not used: the next kernel gets this kernel's device tree",
			     e->id, k);
		else if (!strcmp(k, "efi") || !strcmp(k, "uki") || !strcmp(k, "uki-url")) {
			klog("loader: %s: \"%s\" entries cannot be started here", e->id, k);
			fclose(f);
			return -1;
		}
	}
	fclose(f);
	if (!e->linux_path[0]) {
		klog("loader: %s: no \"linux\" line", e->id);
		return -1;
	}
	if (!bls_file_ok(e->id, e->linux_path))
		return -1;
	for (i = 0; i < e->n_initrd; i++)
		if (!bls_file_ok(e->id, e->initrd[i]))
			return -1;
	return 0;
}

/*
 * The specification's order: entries with a sort key first, by sort key, machine ID
 * and then version, newest first; the others after them, by name, newest first.
 */
static int bls_cmp(const void *a, const void *b)
{
	const struct bls_entry *x = a, *y = b;
	int r;

	if (!x->sort_key[0] != !y->sort_key[0])
		return x->sort_key[0] ? -1 : 1;
	if (x->sort_key[0]) {
		r = strcmp(x->sort_key, y->sort_key);
		if (!r)
			r = strcmp(x->machine_id, y->machine_id);
		if (!r)
			r = strverscmp(y->version, x->version);
		if (r)
			return r;
	}
	return strverscmp(y->id, x->id);
}

/*
 * Read the loader directory: loader.conf, the one-shot file (removed when TAKE is set,
 * as it is at boot) and the entries, sorted.
 */
static void loader_scan(int take)
{
	char path[320], line[256], *k, *v;
	struct dirent *de;
	FILE *f;
	DIR *d;

	snprintf(path, sizeof(path), "%s/loader/loader.conf", loader_root);
	f = fopen(path, "re");
	while (f && fgets(line, sizeof(line), f)) {
		k = trim(line);
		v = k + strcspn(k, " \t");
		if (*v)
			*v++ = 0;
		v = trim(v);
		if (!strcmp(k, "default"))
			snprintf(loader_default, sizeof(loader_default), "%s", v);
		else if (!strcmp(k, "timeout"))
			loader_timeout = atoi(v);
	}
	if (f)
		fclose(f);
	snprintf(path, sizeof(path), "%s/loader/oneshot", loader_root);
	f = fopen(path, "re");
	if (f) {
		if (fgets(line, sizeof(line), f))
			snprintf(loader_oneshot, sizeof(loader_oneshot), "%s", trim(line));
		fclose(f);
		if (take) {
			if (unlink(path) < 0)
				klog("loader: removing the one-shot file: %s", strerror(errno));
			sync();
		}
		klog("loader: one-shot entry \"%s\"", loader_oneshot);
	}
	snprintf(path, sizeof(path), "%s/loader/entries", loader_root);
	d = opendir(path);
	while (d && (de = readdir(d))) {
		size_t l = strlen(de->d_name);

		if (de->d_name[0] == '.' || l <= 5 || strcmp(de->d_name + l - 5, ".conf"))
			continue;
		if (n_bls == LOADER_MAX) {
			klog("loader: more than %d entries, %s and later ones left out", LOADER_MAX,
			     de->d_name);
			break;
		}
		if (bls_read(de->d_name, &bls[n_bls]) == 0)
			n_bls++;
	}
	if (d)
		closedir(d);
	qsort(bls, n_bls, sizeof(bls[0]), bls_cmp);
}

/* Mount the loader volume and read it; it stays mounted until an entry is started. */
static int loader_open(void)
{
	char dev[160];

	if (!bc.lvm_vg[0]) {
		klog("loader: no \"lvm\" line for the volume %s", bc.loader_lv);
		return -1;
	}
	if (lvm_wait_part() < 0 || lvm_activate(bc.loader_lv, 0) < 0)
		return -1;
	snprintf(dev, sizeof(dev), "/dev/mapper/%s-%s", bc.lvm_vg, bc.loader_lv);
	mkdir(LOADER_MNT, 0755);
	if (mount(dev, LOADER_MNT, "ext4", MS_NOATIME | MS_NODEV | MS_NOSUID, NULL) < 0) {
		klog("loader: mount %s: %s", dev, strerror(errno));
		return -1;
	}
	loader_scan(1);
	klog("loader: %d entries on %s, default \"%s\", timeout %d", n_bls, dev,
	     loader_default, loader_timeout);
	if (!n_bls) {
		umount2(LOADER_MNT, MNT_DETACH);
		return -1;
	}
	return 0;
}

/* The first entry, in the menu's order, whose name matches PATTERN; -1 if none. */
static int loader_find(const char *pattern)
{
	int i;

	for (i = 0; pattern[0] && i < n_bls; i++)
		if (!fnmatch(pattern, bls[i].id, 0))
			return i;
	return -1;
}

/* An entry's line in the menu: its title, and its version where titles repeat. */
static void loader_label(int i, char *buf, size_t len)
{
	const struct bls_entry *e = &bls[i];
	int j, twin = 0;

	for (j = 0; j < n_bls; j++)
		twin |= j != i && !strcmp(bls[j].title, e->title);
	if (!e->title[0])
		snprintf(buf, len, "%.60s", e->id);
	else if (twin)
		snprintf(buf, len, "%.40s (%.20s)", e->title, e->version[0] ? e->version : e->id);
	else
		snprintf(buf, len, "%.60s", e->title);
}

/* What toybox's zcat makes of SRC, into DST. */
static int gunzip_to(const char *src, const char *dst)
{
	pid_t pid = fork();
	int st;

	if (pid == 0) {
		int fd = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);

		if (fd < 0 || dup2(fd, 1) < 0)
			_exit(126);
		execl("/bin/toybox", "zcat", src, (char *)NULL);
		_exit(127);
	}
	if (pid < 0 || waitpid(pid, &st, 0) < 0 || !WIFEXITED(st) || WEXITSTATUS(st)) {
		klog("loader: unpacking %s failed", src);
		unlink(dst);
		return -1;
	}
	return 0;
}

/* Several initrds are one: cpio archives can follow each other. */
static int initrd_join(const struct bls_entry *e, const char *dst)
{
	static char buf[1 << 16];
	char path[256];
	int out = open(dst, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600), in, i;
	ssize_t n;

	if (out < 0) {
		klog("loader: %s: %s", dst, strerror(errno));
		return -1;
	}
	for (i = 0; i < e->n_initrd; i++) {
		snprintf(path, sizeof(path), "%s%s", loader_root, e->initrd[i]);
		in = open(path, O_RDONLY | O_CLOEXEC);
		if (in < 0)
			goto fail;
		while ((n = read(in, buf, sizeof(buf))) > 0)
			if (write(out, buf, n) != n)
				break;
		close(in);
		if (n != 0)
			goto fail;
	}
	if (close(out) == 0)
		return 0;
	out = -1;
fail:
	klog("loader: joining the initrds of %s: %s", e->id, strerror(errno));
	if (out >= 0)
		close(out);
	unlink(dst);
	return -1;
}

/*
 * Start an entry: its kernel (unpacked first if it is gzip; kexec_file_load takes an
 * arm64 Image as it is), its initrds joined into one, its options as the command line.
 * The kernel loads the next one and checks it before anything else happens; then the
 * restart timer goes, the loader volume is unmounted, and reboot(2) jumps, through
 * every driver's shutdown hook (the panel goes dark) and PSCI's CPU_OFF for the other
 * cores. The hardware watchdog keeps running: the next kernel's mtk-wdt driver takes
 * it over some ten seconds in, well inside its half minute. Returns only on failure.
 */
static int loader_boot(const struct bls_entry *e)
{
	char kpath[256], ipath[256];
	unsigned char magic[2] = { 0 };
	unsigned long flags = 0;
	int kfd, ifd = -1, fd, err;
	long ret;

	snprintf(kpath, sizeof(kpath), "%s%s", loader_root, e->linux_path);
	fd = open(kpath, O_RDONLY | O_CLOEXEC);
	if (fd < 0 || read(fd, magic, 2) != 2) {
		klog("loader: reading %s: %s", kpath, strerror(errno));
		if (fd >= 0)
			close(fd);
		return -1;
	}
	close(fd);
	if (magic[0] == 0x1f && magic[1] == 0x8b) {
		if (gunzip_to(kpath, "/tmp/kexec-linux") < 0)
			return -1;
		snprintf(kpath, sizeof(kpath), "/tmp/kexec-linux");
	}
	if (e->n_initrd == 1) {
		snprintf(ipath, sizeof(ipath), "%s%s", loader_root, e->initrd[0]);
	} else if (e->n_initrd > 1) {
		if (initrd_join(e, "/tmp/kexec-initrd") < 0)
			return -1;
		snprintf(ipath, sizeof(ipath), "/tmp/kexec-initrd");
	} else {
		flags |= KEXEC_FILE_NO_INITRAMFS;
	}
	kfd = open(kpath, O_RDONLY | O_CLOEXEC);
	if (e->n_initrd)
		ifd = open(ipath, O_RDONLY | O_CLOEXEC);
	if (kfd < 0 || (e->n_initrd && ifd < 0)) {
		klog("loader: opening the kernel or initrd of %s: %s", e->id, strerror(errno));
		ret = -1;
		err = errno;
	} else {
		ret = syscall(SYS_kexec_file_load, kfd, ifd, strlen(e->options) + 1, e->options, flags);
		err = errno;
	}
	if (kfd >= 0)
		close(kfd);
	if (ifd >= 0)
		close(ifd);
	unlink("/tmp/kexec-linux");
	unlink("/tmp/kexec-initrd");
	if (ret < 0) {
		klog("loader: kexec_file_load of %s: %s", e->id, strerror(err));
		return -1;
	}
	klog("loader: %s loaded, starting it: %s", e->id, e->options);
	deadman_stop();
	sync();
	if (umount2(LOADER_MNT, 0) < 0)
		klog("loader: umount %s: %s", LOADER_MNT, strerror(errno));
	syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, LINUX_REBOOT_CMD_KEXEC, NULL);
	err = errno;
	klog("loader: reboot(KEXEC): %s", strerror(err));
	syscall(SYS_kexec_file_load, -1, -1, 0, NULL, KEXEC_FILE_UNLOAD);
	return -1;
}

/*
 * The boot menu, on the panel's text console: the boot entries of the loader volume,
 * or, when there is none, what the menu's own kernel can start by itself (Android
 * or a Linux from their volumes); then the helper's own shell for a host on the USB
 * port (the place to repair or resize volumes from), LineageOS 19.1 by a restart into
 * the recovery slot, and power off. Volume keys move, the power key starts; the default
 * starts by itself after SECONDS, and a key stops that clock and the restart that
 * waits for a host. A menu nobody touches for IDLE seconds ends as well (*idled set),
 * so that a tablet woken in a bag does not sit there with the panel lit.
 */
enum { BOOT_ANDROID, BOOT_LINUX, BOOT_RESCUE, BOOT_STOCK, BOOT_OFF, BOOT_ENTRY };

struct menu_item {
	int kind, entry;
	char label[64];
};

static int boot_menu(const struct menu_item *item, int n, int sel, int seconds, int idle_limit,
		     int *idled)
{
	int i, left = seconds > 0 ? seconds : -1, idle = 0;
	int fds[MENU_KEYDEVS], nfd = 0;
	int tty = open("/dev/tty1", O_WRONLY | O_NOCTTY | O_CLOEXEC);

	*idled = 0;
	klog("menu: %d entries, default \"%s\", %d s", n, item[sel].label, seconds);
	for (;;) {
		int key;

		if (tty >= 0) {
			dprintf(tty, "\033[2J\033[H\033[?25l\n\n\n     Mi Pad 3\n\n\n");
			for (i = 0; i < n; i++)
				dprintf(tty, "   %s  %-44s\033[0m\n\n", i == sel ? "\033[7m >" : "  ",
					item[i].label);
			if (left >= 0)
				dprintf(tty, "\n     starts in %d s\n", left);
			dprintf(tty, "\n     Volume keys: move     Power key: start\n");
		}
		if (nfd < 2) {
			while (nfd > 0)
				close(fds[--nfd]);
			nfd = keys_open(fds);
		}
		key = key_wait(fds, nfd, 1000);
		if (!key) {
			if (left > 0 && --left == 0)
				break;
			if (left < 0 && ++idle >= idle_limit) {
				*idled = 1;
				break;
			}
			continue;
		}
		deadman_stop();
		left = -1;
		idle = 0;
		if (key == KEY_VOLUMEDOWN || key == KEY_DOWN)
			sel = (sel + 1) % n;
		else if (key == KEY_VOLUMEUP || key == KEY_UP)
			sel = (sel + n - 1) % n;
		else
			break;
	}
	while (nfd > 0)
		close(fds[--nfd]);
	if (tty >= 0) {
		dprintf(tty, "\033[2J\033[H\n\n\n     %s ...\n", item[sel].label);
		close(tty);
	}
	klog("menu: \"%s\"%s", item[sel].label, *idled ? " (nobody there)" : "");
	return sel;
}

/*
 * LK's boot mode, the third word of /chosen/atag,boot ({size 3, tag 0x41000802, mode}
 * in LK's little-endian byte order), or -1. 8 is KPOC: the start LK makes when a
 * charger is plugged into a tablet that is off, into the boot slot.
 */
#define LK_MODE_KPOC	8

static int lk_boot_mode(void)
{
	unsigned char b[12];
	int fd = open("/proc/device-tree/chosen/atag,boot", O_RDONLY | O_CLOEXEC);
	ssize_t n = fd >= 0 ? read(fd, b, sizeof(b)) : -1;

	if (fd >= 0)
		close(fd);
	if (n != (ssize_t)sizeof(b))
		return -1;
	return (int)(b[8] | b[9] << 8 | b[10] << 16 | (unsigned int)b[11] << 24);
}

/* The panel off (the console's blanking, which turns the display pipe off) or on. */
static void screen_blank(int blank)
{
	char arg = blank ? TIOCL_BLANKSCREEN : TIOCL_UNBLANKSCREEN;
	int fd = open("/dev/tty1", O_RDWR | O_NOCTTY | O_CLOEXEC);

	if (fd < 0)
		return;
	if (ioctl(fd, TIOCLINUX, &arg) < 0)
		klog("screen: %s: %s", blank ? "blank" : "unblank", strerror(errno));
	close(fd);
}

/*
 * A start to charge (LK's KPOC mode): a charger plugged into a tablet that was off, or
 * a power-off with the cable in, which the kernel turns into a restart. The panel shows
 * the battery level for 30 s and then goes dark; a key lights it again, and the power
 * key while it is lit goes on to the boot menu. Without the charger for two readings a
 * second apart the tablet powers off. No restart timers meanwhile: a charge takes hours.
 */
#define CHARGING_LIT	30

static void charging_wait(void)
{
	int pg = open(CHARGER "f_pg_stat", O_RDONLY | O_CLOEXEC);
	int cap = open(GAUGE "capacity", O_RDONLY | O_CLOEXEC);
	int fds[MENU_KEYDEVS], nfd = 0, lit = CHARGING_LIT, gone = 0;

	deadman_stop();
	if (host_seen)
		host_seen->limit = 0;
	klog("charging: LK started the tablet to charge (battery %d %%)", attr_get(cap));
	for (;;) {
		int key;

		if (pg >= 0 && attr_get(pg) == 0) {
			if (++gone >= 2) {
				klog("charging: the charger is gone, power off");
				sync();
				reboot(RB_POWER_OFF);
			}
		} else {
			gone = 0;
		}
		if (lit > 0) {
			int tty = open("/dev/tty1", O_WRONLY | O_NOCTTY | O_CLOEXEC);

			if (tty >= 0) {
				dprintf(tty, "\033[2J\033[H\033[?25l\n\n\n     Mi Pad 3\n\n\n"
					"     Charging: %d %%\n\n\n     Power key: boot menu\n",
					attr_get(cap));
				close(tty);
			}
			if (--lit == 0)
				screen_blank(1);
		}
		if (nfd < 2) {
			while (nfd > 0)
				close(fds[--nfd]);
			nfd = keys_open(fds);
		}
		key = key_wait(fds, nfd, 1000);
		if (!key)
			continue;
		if ((key == KEY_POWER || key == KEY_ENTER) && lit > 0)
			break;
		if (lit == 0)
			screen_blank(0);
		lit = CHARGING_LIT;
	}
	while (nfd > 0)
		close(fds[--nfd]);
	if (pg >= 0)
		close(pg);
	if (cap >= 0)
		close(cap);
	klog("charging: power key, on to the boot menu");
}

/* A line on the panel under the menu's place, for a start that failed. */
static void menu_say(const char *fmt, ...)
{
	int tty = open("/dev/tty1", O_WRONLY | O_NOCTTY | O_CLOEXEC);
	va_list ap;

	if (tty < 0)
		return;
	va_start(ap, fmt);
	dprintf(tty, "\n     ");
	vdprintf(tty, fmt, ap);
	dprintf(tty, "\n");
	va_end(ap);
	close(tty);
}

/*
 * The menu's lines and the default: the one-shot entry, loader.conf's default, the
 * configuration's word (android, linux, rescue, stock, off), the first line.
 */
static int menu_build(struct menu_item *item, int *sel, int *seconds)
{
	static const char *const word[] = { "android", "linux", "rescue", "stock", "off" };
	int n = 0, i, d = -1;

	*seconds = bc.menu_seconds;
	if (bc.loader_lv[0] && loader_open() == 0) {
		for (i = 0; i < n_bls; i++) {
			item[n].kind = BOOT_ENTRY;
			item[n].entry = i;
			loader_label(i, item[n].label, sizeof(item[n].label));
			n++;
		}
		d = loader_find(loader_oneshot);
		if (d < 0)
			d = loader_find(loader_default);
		if (loader_timeout >= 0)
			*seconds = loader_timeout;
	} else {
		if (bc.loader_lv[0])
			klog("loader: no boot entries, the built-in ones instead");
		if (access(ANDROID_INIT, X_OK) == 0 && (bc.lvm_vg[0] || bc.local_part[0] || bc.n_nbd))
			item[n++] = (struct menu_item){ BOOT_ANDROID, -1, "LineageOS 24" };
		if (bc.lvm_vg[0] && bc.linux_lv[0])
			item[n++] = (struct menu_item){ BOOT_LINUX, -1, "Linux" };
	}
	item[n++] = (struct menu_item){ BOOT_RESCUE, -1, "Rescue shell (USB)" };
	item[n++] = (struct menu_item){ BOOT_STOCK, -1, "LineageOS 19.1 (restart)" };
	item[n++] = (struct menu_item){ BOOT_OFF, -1, "Power off" };
	for (i = 0; d < 0 && i < n; i++)
		if (item[i].kind != BOOT_ENTRY && !strcmp(bc.menu_default, word[item[i].kind]))
			d = i;
	*sel = d < 0 ? 0 : d;
	return n;
}

/*
 * "cappu-helper entries [DIR]": what the boot menu would show from the loader
 * directory DIR (default /boot, where Ubuntu mounts the volume), changing nothing.
 */
static int entries_show(const char *root)
{
	char label[64];
	int i, d;

	klog_stderr = 1;
	loader_root = root ? root : LOADER_MNT;
	loader_scan(0);
	d = loader_find(loader_oneshot);
	if (d < 0)
		d = loader_find(loader_default);
	if (d < 0 && n_bls)
		d = 0;
	printf("%s: %d entries, default \"%s\", one-shot \"%s\", timeout %d\n", loader_root,
	       n_bls, loader_default, loader_oneshot, loader_timeout);
	for (i = 0; i < n_bls; i++) {
		const struct bls_entry *e = &bls[i];
		int j;

		loader_label(i, label, sizeof(label));
		printf("%c %-44s %s\n    linux %s\n", i == d ? '*' : ' ', label, e->id, e->linux_path);
		for (j = 0; j < e->n_initrd; j++)
			printf("    initrd %s\n", e->initrd[j]);
		printf("    options %s\n", e->options);
	}
	return n_bls ? 0 : 1;
}

/* A restart with a word for the kernel: "recovery" is LineageOS 19.1, in either slot. */
static int restart_to(const char *arg)
{
	sync();
	klog("restart: to \"%s\"", arg);
	syscall(SYS_reboot, LINUX_REBOOT_MAGIC1, LINUX_REBOOT_MAGIC2, LINUX_REBOOT_CMD_RESTART2, arg);
	klog("restart: reboot(2) failed: %s", strerror(errno));
	return restart();
}

/*
 * The helper's shell is what somebody chose, or all that is left: nothing restarts the
 * tablet behind a file system check or a resize that takes its time. The hardware
 * watchdog stays (a hung kernel is still reset).
 */
static void rescue_mode(void)
{
	deadman_stop();
	if (host_seen)
		host_seen->limit = 0;
	screen_quiet(0);
	klog("rescue: shell on the USB serial port, no restart timers");
}

/*
 * A Linux system from a volume: mount it, hand /dev, /proc and /sys over as an
 * initramfs does, and start its init in the place of this process. The serial shell
 * stays in a child, as under Android, and runs its commands in the new root.
 */
static int linux_boot(void)
{
	static const char *const inits[] = { "/sbin/init", "/usr/lib/systemd/systemd",
					     "/lib/systemd/systemd", "/init" };
	static const char *const fstypes[] = { "ext4", "f2fs" };
	static const char *const moved[] = { "dev", "proc", "sys" };
	const char *init = NULL;
	char dev[160], path[160];
	struct stat st;
	unsigned int i;
	pid_t pid;

	if (!bc.lvm_vg[0] || !bc.linux_lv[0]) {
		klog("linux: no \"lvm\" and \"linux\" lines in the configuration");
		return -1;
	}
	standalone_gadget();
	if (lvm_wait_part() < 0 || lvm_activate(bc.linux_lv, 0) < 0)
		return -1;
	snprintf(dev, sizeof(dev), "/dev/mapper/%s-%s", bc.lvm_vg, bc.linux_lv);
	mkdir("/newroot", 0755);
	for (i = 0; i < sizeof(fstypes) / sizeof(fstypes[0]); i++)
		if (mount(dev, "/newroot", fstypes[i], 0, NULL) == 0)
			break;
	if (i == sizeof(fstypes) / sizeof(fstypes[0])) {
		klog("linux: no ext4 or f2fs file system on %s: %s", dev, strerror(errno));
		return -1;
	}
	klog("linux: %s mounted (%s)", dev, fstypes[i]);
	/* lstat: an absolute link (/sbin/init to systemd) only resolves in the new root */
	if (bc.linux_init[0]) {
		snprintf(path, sizeof(path), "/newroot%s", bc.linux_init);
		if (lstat(path, &st) == 0)
			init = bc.linux_init;
	}
	for (i = 0; !init && i < sizeof(inits) / sizeof(inits[0]); i++) {
		snprintf(path, sizeof(path), "/newroot%s", inits[i]);
		if (lstat(path, &st) == 0)
			init = inits[i];
	}
	if (!init) {
		klog("linux: no init in %s", dev);
		umount2("/newroot", MNT_DETACH);
		return -1;
	}
	if (host_seen)
		host_seen->limit = 0;
	deadman_stop();
	android_handover = mono_now();
	pid = fork();
	if (pid == 0) {
		android_mode = 1;
		_exit(serve(bc.shell_tty));
	}
	screen_quiet(0);
	klog("linux: starting %s", init);
	sync();
	umount2("/tmp", MNT_DETACH);
	for (i = 0; i < sizeof(moved) / sizeof(moved[0]); i++) {
		char from[16];

		snprintf(from, sizeof(from), "/%s", moved[i]);
		snprintf(path, sizeof(path), "/newroot/%s", moved[i]);
		mkdir(path, 0755);
		if (mount(from, path, NULL, MS_MOVE, NULL) < 0) {
			klog("linux: moving %s: %s", from, strerror(errno));
			umount2(from, MNT_DETACH);
		}
	}
	if (chdir("/newroot") < 0 || mount(".", "/", NULL, MS_MOVE, NULL) < 0 ||
	    chroot(".") < 0 || chdir("/") < 0) {
		klog("linux: switching root: %s", strerror(errno));
		return -1;
	}
	execl(init, init, (char *)NULL);
	klog("linux: exec %s: %s", init, strerror(errno));
	return -1;
}

/*
 * ext4size DEVICE: the size of the ext4 file system on it, from its superblock, as
 * "BLOCKS BLOCKSIZE BYTES". What a partition must not be made smaller than.
 */
static int ext4_size(const char *dev, uint64_t *bytes)
{
	unsigned char sb[1024];
	uint64_t blocks;
	uint32_t bs;
	int fd = open(dev, O_RDONLY | O_CLOEXEC);

	if (fd < 0 || pread(fd, sb, sizeof(sb), 1024) != sizeof(sb)) {
		if (fd >= 0)
			close(fd);
		return -1;
	}
	close(fd);
	if (sb[56] != 0x53 || sb[57] != 0xef) {
		errno = EINVAL;
		return -1;
	}
	blocks = sb[4] | sb[5] << 8 | sb[6] << 16 | (uint64_t)sb[7] << 24;
	if (sb[96] & 0x80)	/* INCOMPAT_64BIT */
		blocks |= (uint64_t)(sb[0x150] | sb[0x151] << 8 | sb[0x152] << 16 |
				     (uint64_t)sb[0x153] << 24) << 32;
	bs = 1024u << (sb[24] | sb[25] << 8);
	*bytes = blocks * bs;
	printf("%llu %u %llu\n", (unsigned long long)blocks, bs, (unsigned long long)*bytes);
	return 0;
}

/*
 * gptwrite DISK PRIMARY BACKUP [write]
 *
 * Replace the partition table of DISK with one made on the host: PRIMARY is the image
 * of sectors 0-33 (protective MBR, header, 128 entries), BACKUP that of the last 33
 * sectors (entries, header). Nothing is written before every check has passed, and
 * nothing at all without the word "write":
 *   - both images are complete tables for a disk of exactly this size, with correct
 *     checksums, and say the same;
 *   - no entry reaches outside the usable area and no two overlap;
 *   - at most 31 entries are in use (the bootloader of the Mi Pad 3 stops at a 32nd);
 *   - an entry that starts where it started before and holds an ext4 file system is
 *     not made smaller than that file system.
 * The changes against the table on the disk are printed. The backup table is written
 * first, then the primary; both are read back, and the kernel is asked to read the new
 * table (which it refuses while a partition of the disk is in use: restart then).
 */
#define GPT_SECTOR	512
#define GPT_ENTRIES	128
#define GPT_ENTRY_SIZE	128
#define GPT_PRIMARY_LEN	(34 * GPT_SECTOR)
#define GPT_BACKUP_LEN	(33 * GPT_SECTOR)
#define GPT_MAX_USED	31

static uint32_t rd32(const unsigned char *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t rd64(const unsigned char *p)
{
	return rd32(p) | (uint64_t)rd32(p + 4) << 32;
}

static uint32_t crc32_of(const unsigned char *p, size_t n)
{
	return crc32_update(0, p, n);
}

/* hdr: one header sector; returns 0 when it is a sound header for a disk of SECTORS */
static int gpt_header_ok(const char *what, unsigned char *hdr, const unsigned char *entries,
			 uint64_t sectors, uint64_t my_lba, uint64_t alt_lba, uint64_t entries_lba)
{
	unsigned char copy[92];
	uint32_t size = rd32(hdr + 12);

	if (memcmp(hdr, "EFI PART", 8) || rd32(hdr + 8) != 0x00010000 || size != 92) {
		printf("gptwrite: %s: not a GPT header\n", what);
		return -1;
	}
	memcpy(copy, hdr, 92);
	memset(copy + 16, 0, 4);
	if (crc32_of(copy, 92) != rd32(hdr + 16)) {
		printf("gptwrite: %s: header checksum wrong\n", what);
		return -1;
	}
	if (rd64(hdr + 24) != my_lba || rd64(hdr + 32) != alt_lba || rd64(hdr + 72) != entries_lba) {
		printf("gptwrite: %s: made for another disk size or place (this disk: %llu sectors)\n",
		       what, (unsigned long long)sectors);
		return -1;
	}
	if (rd32(hdr + 80) != GPT_ENTRIES || rd32(hdr + 84) != GPT_ENTRY_SIZE) {
		printf("gptwrite: %s: not %d entries of %d bytes\n", what, GPT_ENTRIES, GPT_ENTRY_SIZE);
		return -1;
	}
	if (crc32_of(entries, GPT_ENTRIES * GPT_ENTRY_SIZE) != rd32(hdr + 88)) {
		printf("gptwrite: %s: entry array checksum wrong\n", what);
		return -1;
	}
	if (rd64(hdr + 40) < 34 || rd64(hdr + 48) > sectors - 34 || rd64(hdr + 40) > rd64(hdr + 48)) {
		printf("gptwrite: %s: usable area outside the disk\n", what);
		return -1;
	}
	return 0;
}

static void gpt_name(const unsigned char *e, char *out)
{
	int i;

	for (i = 0; i < 36 && e[56 + 2 * i]; i++)
		out[i] = e[56 + 2 * i + 1] || e[56 + 2 * i] > 126 ? '?' : e[56 + 2 * i];
	out[i] = 0;
}

static int gpt_used(const unsigned char *e)
{
	static const unsigned char zero[16];

	return memcmp(e, zero, 16) != 0;
}

static int read_whole(const char *path, unsigned char *buf, size_t len)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	struct stat st;
	int ok;

	if (fd < 0)
		return -1;
	ok = fstat(fd, &st) == 0 && (size_t)st.st_size == len &&
	     read_full(fd, buf, len) == 0;
	close(fd);
	return ok ? 0 : -1;
}

static int gpt_write(const char *disk, const char *pfile, const char *bfile, int do_write)
{
	static unsigned char pri[GPT_PRIMARY_LEN], bak[GPT_BACKUP_LEN], cur[GPT_PRIMARY_LEN];
	static unsigned char back[GPT_PRIMARY_LEN];
	unsigned char *pe = pri + 2 * GPT_SECTOR, *ph = pri + GPT_SECTOR;
	unsigned char *be = bak, *bh = bak + 32 * GPT_SECTOR;
	uint64_t bytes = 0, sectors, first_usable, last_usable;
	int fd, i, j, used = 0, changes = 0, ret = 1;
	char name[40], old[40];

	if (read_whole(pfile, pri, sizeof(pri)) < 0 || read_whole(bfile, bak, sizeof(bak)) < 0) {
		printf("gptwrite: %s must be %d bytes and %s %d bytes\n", pfile, GPT_PRIMARY_LEN,
		       bfile, GPT_BACKUP_LEN);
		return 1;
	}
	fd = open(disk, (do_write ? O_RDWR : O_RDONLY) | O_CLOEXEC);
	if (fd < 0 || ioctl(fd, BLKGETSIZE64, &bytes) < 0 || bytes % GPT_SECTOR) {
		printf("gptwrite: %s: %s\n", disk, strerror(errno));
		goto out;
	}
	sectors = bytes / GPT_SECTOR;
	if (gpt_header_ok("primary", ph, pe, sectors, 1, sectors - 1, 2) < 0 ||
	    gpt_header_ok("backup", bh, be, sectors, sectors - 1, 1, sectors - 33) < 0)
		goto out;
	if (memcmp(pe, be, GPT_ENTRIES * GPT_ENTRY_SIZE) || memcmp(ph + 56, bh + 56, 16) ||
	    rd64(ph + 40) != rd64(bh + 40) || rd64(ph + 48) != rd64(bh + 48)) {
		printf("gptwrite: the two images do not hold the same table\n");
		goto out;
	}
	if (pri[510] != 0x55 || pri[511] != 0xaa) {
		printf("gptwrite: primary: no protective MBR\n");
		goto out;
	}
	first_usable = rd64(ph + 40);
	last_usable = rd64(ph + 48);
	for (i = 0; i < GPT_ENTRIES; i++) {
		const unsigned char *e = pe + i * GPT_ENTRY_SIZE;

		if (!gpt_used(e))
			continue;
		used++;
		gpt_name(e, name);
		if (rd64(e + 32) < first_usable || rd64(e + 40) > last_usable || rd64(e + 32) > rd64(e + 40)) {
			printf("gptwrite: entry %d (%s) is outside the usable area\n", i + 1, name);
			goto out;
		}
		for (j = 0; j < i; j++) {
			const unsigned char *o = pe + j * GPT_ENTRY_SIZE;

			if (gpt_used(o) && rd64(e + 32) <= rd64(o + 40) && rd64(o + 32) <= rd64(e + 40)) {
				printf("gptwrite: entries %d and %d (%s) overlap\n", j + 1, i + 1, name);
				goto out;
			}
		}
	}
	if (used > GPT_MAX_USED) {
		printf("gptwrite: %d entries in use, the bootloader takes %d at most\n", used, GPT_MAX_USED);
		goto out;
	}
	if (pread(fd, cur, sizeof(cur), 0) != sizeof(cur) || memcmp(cur + GPT_SECTOR, "EFI PART", 8)) {
		printf("gptwrite: no GPT on %s to compare with\n", disk);
		goto out;
	}
	if (memcmp(cur + GPT_SECTOR + 56, ph + 56, 16)) {
		printf("gptwrite: the images are for a disk with another identifier\n");
		goto out;
	}
	for (i = 0; i < GPT_ENTRIES; i++) {
		const unsigned char *e = pe + i * GPT_ENTRY_SIZE;
		const unsigned char *c = cur + 2 * GPT_SECTOR + i * GPT_ENTRY_SIZE;

		if (!memcmp(e, c, GPT_ENTRY_SIZE))
			continue;
		changes++;
		gpt_name(e, name);
		gpt_name(c, old);
		printf("gptwrite: entry %d: %s %llu-%llu -> %s %llu-%llu\n", i + 1,
		       gpt_used(c) ? old : "(unused)", (unsigned long long)rd64(c + 32),
		       (unsigned long long)rd64(c + 40), gpt_used(e) ? name : "(unused)",
		       (unsigned long long)rd64(e + 32), (unsigned long long)rd64(e + 40));
		/* the same start, smaller: whatever file system is there must fit */
		if (gpt_used(e) && gpt_used(c) && rd64(e + 32) == rd64(c + 32) &&
		    rd64(e + 40) < rd64(c + 40)) {
			unsigned char sb[1024];
			uint64_t fs = 0, room = (rd64(e + 40) - rd64(e + 32) + 1) * GPT_SECTOR;

			if (pread(fd, sb, sizeof(sb), rd64(e + 32) * GPT_SECTOR + 1024) != sizeof(sb)) {
				printf("gptwrite: cannot read entry %d's superblock\n", i + 1);
				goto out;
			}
			if (sb[56] == 0x53 && sb[57] == 0xef) {
				fs = rd32(sb + 4);
				if (sb[96] & 0x80)
					fs |= (uint64_t)rd32(sb + 0x150) << 32;
				fs *= 1024u << rd32(sb + 24);
				printf("gptwrite: entry %d: ext4 of %llu bytes, new room %llu bytes\n",
				       i + 1, (unsigned long long)fs, (unsigned long long)room);
				if (fs > room) {
					printf("gptwrite: STOP: the file system does not fit; shrink it first\n");
					goto out;
				}
			} else {
				printf("gptwrite: STOP: entry %d shrinks and holds no ext4 that could be checked\n",
				       i + 1);
				goto out;
			}
		}
	}
	printf("gptwrite: %d entries in use, %d changed, checks passed\n", used, changes);
	if (!do_write) {
		printf("gptwrite: nothing written (no \"write\")\n");
		ret = 0;
		goto out;
	}
	if (!changes && !memcmp(cur, pri, sizeof(pri))) {
		printf("gptwrite: the disk has this table already\n");
		ret = 0;
		goto out;
	}
	if (pwrite(fd, bak, sizeof(bak), (off_t)(sectors - 33) * GPT_SECTOR) != sizeof(bak) || fsync(fd) < 0) {
		printf("gptwrite: writing the backup table: %s\n", strerror(errno));
		goto out;
	}
	/* sectors 1 to 33: the protective MBR stays as it is */
	if (pwrite(fd, pri + GPT_SECTOR, sizeof(pri) - GPT_SECTOR, GPT_SECTOR) !=
	    (ssize_t)(sizeof(pri) - GPT_SECTOR) || fsync(fd) < 0) {
		printf("gptwrite: writing the primary table: %s (the backup table is the new one)\n",
		       strerror(errno));
		goto out;
	}
	posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED);
	if (pread(fd, back, sizeof(pri), 0) != sizeof(pri) ||
	    memcmp(back + GPT_SECTOR, pri + GPT_SECTOR, sizeof(pri) - GPT_SECTOR) ||
	    pread(fd, back, sizeof(bak), (off_t)(sectors - 33) * GPT_SECTOR) != sizeof(bak) ||
	    memcmp(back, bak, sizeof(bak))) {
		printf("gptwrite: STOP: the table does not read back as written\n");
		goto out;
	}
	printf("gptwrite: written and read back\n");
	sync();
	if (ioctl(fd, BLKRRPART) < 0)
		printf("gptwrite: the kernel keeps the old table for now (%s): restart\n", strerror(errno));
	else
		printf("gptwrite: the kernel has read the new table\n");
	ret = 0;
out:
	if (fd >= 0)
		close(fd);
	return ret;
}

/*
 * "cappu-helper daemon": what init's children do for the system they hand over to
 * (the charger and its guard, the USB gadget with its network address, the command
 * server), for a system that was started on its own, by kexec from the boot menu, and
 * runs this as a service. No restart timers: the system's service manager holds the
 * hardware watchdog.
 */
static int daemon_main(const char *conf)
{
	char udc[64] = "";
	pid_t pid;
	int adv, fd;

	daemon_mode = 1;
	conf_path = conf ? conf : "/etc/cappu/helper.conf";
	conf_read();
	adv = usbc_sink();
	charger_setup(adv);
	usbhost_init();
	pid = fork();
	if (pid == 0)
		_exit(charge_guard(adv));
	if (pid < 0)
		klog("daemon: fork: %s", strerror(errno));
	/* started again: the gadget from the last time is still bound */
	fd = open("/sys/kernel/config/usb_gadget/cappu/UDC", O_RDONLY | O_CLOEXEC);
	if (fd >= 0) {
		if (read(fd, udc, sizeof(udc) - 1) < 0)
			udc[0] = 0;
		close(fd);
	}
	if (udc[0] && udc[0] != '\n') {
		if_config("usb0", bc.ip, bc.mask);
		klog("daemon: the gadget is bound already");
	} else {
		standalone_gadget();
	}
	return serve(bc.shell_tty);
}

/* "cappu-helper alone": 0 unless another process is a charge guard */
static int alone(void)
{
	char path[300], comm[32];
	struct dirent *e;
	DIR *d = opendir("/proc");
	int found = 0;
	ssize_t n;

	while (d && !found && (e = readdir(d))) {
		int fd;

		if (e->d_name[0] < '1' || e->d_name[0] > '9' || atoi(e->d_name) == getpid())
			continue;
		snprintf(path, sizeof(path), "/proc/%s/comm", e->d_name);
		fd = open(path, O_RDONLY | O_CLOEXEC);
		if (fd < 0)
			continue;
		n = read(fd, comm, sizeof(comm) - 1);
		close(fd);
		comm[n > 0 ? n : 0] = 0;
		found = !strcmp(comm, "cappu-charge\n");
	}
	if (d)
		closedir(d);
	if (found)
		printf("a charge guard runs already (this system was started by the helper as init)\n");
	return found;
}

static int init_main(void)
{
	static const struct { const char *src, *dir, *type; } fs[] = {
		{ "devtmpfs", "/dev", "devtmpfs" }, { "proc", "/proc", "proc" },
		{ "sysfs", "/sys", "sysfs" }, { "pstore", "/sys/fs/pstore", "pstore" },
		{ "debugfs", "/sys/kernel/debug", "debugfs" }, { "tmpfs", "/tmp", "tmpfs" },
	};
	unsigned int i;
	pid_t pid;
	int adv;

	for (i = 0; i < sizeof(fs) / sizeof(fs[0]); i++)
		if (mount(fs[i].src, fs[i].dir, fs[i].type, 0, NULL) < 0)
			klog("init: mount %s: %s", fs[i].dir, strerror(errno));
	setenv("PATH", "/bin:/usr/bin", 1);
	write_file("/proc/sys/kernel/sysrq", "1");
	screen_quiet(1);

	watchdog_start();

	/* restart, into fastboot, unless a host session touches the flag file in time */
	pid = fork();
	if (pid == 0)
		_exit(deadman(120, "/tmp/host-attached"));
	deadman_pid = pid;

	adv = usbc_sink();
	charger_setup(adv);
	usbhost_init();
	pid = fork();
	if (pid == 0)
		_exit(charge_guard(adv));
	conf_read();
	if (bc.menu) {
		struct menu_item item[LOADER_MAX + 5];
		int n, sel, seconds, idled, failed = 0, kind;

		if (lk_boot_mode() == LK_MODE_KPOC)
			charging_wait();
		n = menu_build(item, &sel, &seconds);
		for (;;) {
			/*
			 * After an entry that did not start the menu waits for a key, and
			 * nobody pressing one for two minutes means power off rather than
			 * the same failure again.
			 */
			sel = boot_menu(item, n, sel, failed ? 0 : seconds, 120, &idled);
			kind = failed && idled ? BOOT_OFF : item[sel].kind;
			if (kind != BOOT_ENTRY)
				break;
			loader_boot(&bls[item[sel].entry]);
			menu_say("%s did not start (dmesg has why)", item[sel].label);
			sleep(3);
			failed = 1;
		}
		switch (kind) {
		case BOOT_STOCK:
			restart_to("recovery");
			break;
		case BOOT_OFF:
			sync();
			klog("init: power off");
			reboot(RB_POWER_OFF);
			break;
		case BOOT_LINUX:
			linux_boot();
			klog("init: Linux did not start, serving the shell instead");
			break;
		case BOOT_ANDROID:
			klog("init: handing over to Android");
			android_boot();
			klog("init: Android handover failed, serving the shell instead");
			break;
		}
		rescue_mode();
	} else if (access(ANDROID_INIT, X_OK) == 0) {
		klog("init: %s present, handing over to Android", ANDROID_INIT);
		android_boot();
		/* only reached on failure, with the serial gadget back: serve the shell */
		screen_quiet(0);
		klog("init: Android handover failed, serving the shell instead");
	}
	klog("init: userspace up, serving %s", bc.shell_tty);
	return serve(bc.shell_tty);
}

int main(int argc, char **argv)
{
	if (getpid() == 1)
		return init_main();
	if (argc == 4 && !strcmp(argv[1], "deadman"))
		return deadman(atoi(argv[2]), argv[3]);
	if ((argc == 2 || argc == 3) && !strcmp(argv[1], "daemon"))
		return daemon_main(argc == 3 ? argv[2] : NULL);
	if (argc == 2 && !strcmp(argv[1], "alone"))
		return alone();
	if ((argc == 2 || argc == 3) && !strcmp(argv[1], "entries"))
		return entries_show(argc == 3 ? argv[2] : NULL);
	if (argc == 4 && !strcmp(argv[1], "dump"))
		return dump(strtoul(argv[2], NULL, 0), strtoul(argv[3], NULL, 0));
	if (argc >= 2 && !strcmp(argv[1], "vblank"))
		return vblank(argc > 2 ? atoi(argv[2]) : 120);
	if (argc >= 4 && !strcmp(argv[1], "dsirestart"))
		return dsirestart(atoi(argv[2]), atoi(argv[3]));
	if (argc >= 2 && !strcmp(argv[1], "dispcurve"))
		return dispcurve(argc > 2 ? atoi(argv[2]) : 36, argc > 3 ? atoi(argv[3]) : 500,
				 argc > 4);
	if (argc >= 2 && !strcmp(argv[1], "disptrace"))
		return disptrace(argc > 2 ? atoi(argv[2]) : 150);
	if (argc >= 2 && !strcmp(argv[1], "pattern"))
		return pattern(argc > 2 ? argv[2] : "/dev/fb0");
	if (argc == 2 && !strcmp(argv[1], "usbc")) {
		charger_setup(usbc_sink());
		return 0;
	}
	if (argc == 2 && !strcmp(argv[1], "restart"))
		return restart();
	/* restartto recovery: LineageOS 19.1 (the recovery slot); restartto bootloader: fastboot */
	if (argc == 3 && !strcmp(argv[1], "restartto"))
		return restart_to(argv[2]);
	if (argc == 4 && !strcmp(argv[1], "nbdprobe"))
		return nbdprobe(argv[2], atoi(argv[3]));
	/* the pieces of the Android handover one by one, for testing them from the shell */
	if (argc == 6 && !strcmp(argv[1], "dmcrypt"))
		return dm_crypt(argv[2], argv[3], argv[4], argv[5]) < 0;
	if (argc == 4 && !strcmp(argv[1], "rule"))
		return rule_subnet_to_main(argv[2], argv[3]) < 0;
	if (argc == 3 && !strcmp(argv[1], "digholes"))
		return dig_holes(argv[2]);
	if (argc == 3 && !strcmp(argv[1], "ext4size")) {
		uint64_t bytes;

		if (ext4_size(argv[2], &bytes) < 0) {
			printf("ext4size: %s: %s\n", argv[2], strerror(errno));
			return 1;
		}
		return 0;
	}
	/*
	 * run FILE: run the one command line that FILE holds, as the serial shell runs a
	 * line (sh -c). The host sends a command as a file, which arrives with a checksum,
	 * and starts it with this: toybox sh crashes on a script file (sh FILE).
	 */
	if (argc == 3 && !strcmp(argv[1], "run")) {
		static char line[8192];
		int fd = open(argv[2], O_RDONLY | O_CLOEXEC);
		ssize_t n = fd < 0 ? -1 : read(fd, line, sizeof(line) - 1);

		if (n <= 0) {
			printf("run: %s: %s\n", argv[2], n < 0 ? strerror(errno) : "empty");
			return 126;
		}
		close(fd);
		line[n] = 0;
		line[strcspn(line, "\n")] = 0;
		execl("/bin/sh", "sh", "-c", line, (char *)NULL);
		printf("run: exec /bin/sh: %s\n", strerror(errno));
		return 127;
	}
	/* minsize DEVICE MiB: exit 0 when the block device is at least that large */
	if (argc == 4 && !strcmp(argv[1], "minsize")) {
		uint64_t bytes = 0;
		int fd = open(argv[2], O_RDONLY | O_CLOEXEC);

		if (fd < 0 || ioctl(fd, BLKGETSIZE64, &bytes) < 0) {
			printf("minsize: %s: %s\n", argv[2], strerror(errno));
			return 2;
		}
		close(fd);
		printf("%s: %llu MiB\n", argv[2], (unsigned long long)(bytes >> 20));
		return (bytes >> 20) >= strtoull(argv[3], NULL, 0) ? 0 : 1;
	}
	if ((argc == 5 || argc == 6) && !strcmp(argv[1], "gptwrite"))
		return gpt_write(argv[2], argv[3], argv[4], argc == 6 && !strcmp(argv[5], "write"));
	/* localimages MOUNTPOINT PARTITION DIR NAME[:ro|:MiB]...  (no cipher) */
	if (argc >= 6 && !strcmp(argv[1], "localimages")) {
		static struct local_image img[8];
		int n;

		local_mnt = argv[2];
		for (n = 0; n < 8 && n + 5 < argc; n++) {
			char *mode = strchr(argv[n + 5], ':');

			if (mode)
				*mode++ = 0;
			snprintf(img[n].name, sizeof(img[n].name), "%s", argv[n + 5]);
			img[n].ro = mode && !strcmp(mode, "ro");
			img[n].mb = mode && !img[n].ro ? atol(mode) : 0;
		}
		return local_images(argv[3], argv[4], img, n, NULL, NULL) < 0;
	}
	if (argc == 2 && !strcmp(argv[1], "gadget-net"))
		return gadget_net_test();	/* only works if nobody has ttyGS0 open */
	if (argc == 5 && !strcmp(argv[1], "nbdattach"))
		return nbd_attach(argv[2], argv[3], atoi(argv[4])) < 0;
	if (argc == 3 && !strcmp(argv[1], "serve"))
		return serve(argv[2]);
	if (argc >= 4 && !strcmp(argv[1], "console"))
		return console(argv[2], &argv[3]);
	dprintf(2, "usage: %s deadman SECONDS FLAGFILE | restart | usbc | vblank [FRAMES] | disptrace [MS] | dsirestart FLAGS DELAY_US | dispcurve [MS [STEP_US [edges]]] | pattern [FBDEV] | dump ADDR LEN | serve TTY | console TTY PROGRAM [ARG...]\n", argv[0]);
	return 2;
}
