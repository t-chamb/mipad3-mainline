/*
 * ashmem-test: unit test of the ashmem driver and of libcutils' use of it, meant to run as
 * root on the tablet; so far it has run only in a virtual machine (x86-64, KVM) with the
 * cappu-ashmem kernel.
 *
 *   ashmem-test basic     create, name, size, prot mask, mmap rules (read-only shared
 *                         mappings after SET_PROT_MASK, VM_MAYWRITE gone for mprotect and
 *                         userfaultfd, MAP_PRIVATE copy-on-write of the region's data, no
 *                         direct remap of the backing file), read/llseek, file id, fdinfo
 *   ashmem-test pass      the fd sent to a child over a unix socket (SCM_RIGHTS): the child
 *                         maps it, sees the parent's data, writes back; same file id
 *   ashmem-test purge     pin/unpin bookkeeping and purging of unpinned pages by
 *                         drop_caches=2 (shrink_slab) and ASHMEM_PURGE_ALL_CACHES
 *   ashmem-test pressure MB  the same, purged by real memory pressure: a child touches
 *                         anonymous memory in 32 MiB steps (at most MB) until the unpinned
 *                         range is gone (mincore) or MemAvailable falls under 700 MiB
 *                         (ASHMEM_TEST_FLOOR_MB overrides the 700, for a small test VM)
 *   ashmem-test ndk       ASharedMemory_create/getSize/setProt (libandroid -> libcutils):
 *                         the region must be an ashmem fd of /dev/ashmem<boot_id>
 *                         (Android builds only; without __ANDROID__ the test also builds
 *                         as a static Linux binary for a test VM)
 *
 * Every check prints "ok" or "FAIL"; the exit status is the number of failures.
 */
#define _GNU_SOURCE
#ifdef __ANDROID__
#include <android/sharedmem.h>
#endif
#include <errno.h>
#include <linux/userfaultfd.h>
#ifndef UFFD_USER_MODE_ONLY
#define UFFD_USER_MODE_ONLY 1	/* 5.11 uapi; older NDK headers lack it */
#endif
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/sysmacros.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

/* uapi/ashmem.h of the driver */
#define ASHMEM_NAME_LEN 256
#define ASHMEM_NOT_PURGED 0
#define ASHMEM_WAS_PURGED 1
#define ASHMEM_IS_UNPINNED 0
#define ASHMEM_IS_PINNED 1
struct ashmem_pin { uint32_t offset, len; };
#define __ASHMEMIOC 0x77
#define ASHMEM_SET_NAME _IOW(__ASHMEMIOC, 1, char[ASHMEM_NAME_LEN])
#define ASHMEM_GET_NAME _IOR(__ASHMEMIOC, 2, char[ASHMEM_NAME_LEN])
#define ASHMEM_SET_SIZE _IOW(__ASHMEMIOC, 3, size_t)
#define ASHMEM_GET_SIZE _IO(__ASHMEMIOC, 4)
#define ASHMEM_SET_PROT_MASK _IOW(__ASHMEMIOC, 5, unsigned long)
#define ASHMEM_GET_PROT_MASK _IO(__ASHMEMIOC, 6)
#define ASHMEM_PIN _IOW(__ASHMEMIOC, 7, struct ashmem_pin)
#define ASHMEM_UNPIN _IOW(__ASHMEMIOC, 8, struct ashmem_pin)
#define ASHMEM_GET_PIN_STATUS _IO(__ASHMEMIOC, 9)
#define ASHMEM_PURGE_ALL_CACHES _IO(__ASHMEMIOC, 10)
#define ASHMEM_GET_FILE_ID _IOR(__ASHMEMIOC, 11, unsigned long)

static int fails;
static long pg;

#define CHECK(cond, ...) do { \
	int c_ = (cond); \
	printf("%s ", c_ ? "ok  " : "FAIL"); printf(__VA_ARGS__); printf("\n"); \
	if (!c_) fails++; \
} while (0)

static const char *node(void)
{
	static char path[96];
	char id[64] = "";
	int fd = open("/proc/sys/kernel/random/boot_id", O_RDONLY);
	ssize_t n = fd < 0 ? -1 : read(fd, id, sizeof(id) - 1);

	if (fd >= 0)
		close(fd);
	if (n > 0)
		id[n] = 0;
	id[strcspn(id, "\n")] = 0;
	snprintf(path, sizeof(path), "/dev/ashmem%s", id);
	return path;
}

static int create(const char *name, size_t size)
{
	int fd = open(node(), O_RDWR | O_CLOEXEC);

	if (fd < 0) {
		printf("FAIL open %s: %s\n", node(), strerror(errno));
		exit(1);
	}
	if (name && ioctl(fd, ASHMEM_SET_NAME, name))
		printf("FAIL SET_NAME: %s\n", strerror(errno)), fails++;
	if (ioctl(fd, ASHMEM_SET_SIZE, size))
		printf("FAIL SET_SIZE: %s\n", strerror(errno)), fails++;
	return fd;
}

static void fill(unsigned char *p, size_t n, unsigned seed)
{
	for (size_t i = 0; i < n; i++)
		p[i] = (unsigned char)(i * 31 + seed);
}

static int same(const unsigned char *p, size_t n, unsigned seed)
{
	for (size_t i = 0; i < n; i++)
		if (p[i] != (unsigned char)(i * 31 + seed))
			return 0;
	return 1;
}

static int zero(const unsigned char *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		if (p[i])
			return 0;
	return 1;
}

/*
 * Register [p, p+len) with a new userfaultfd (missing mode). Returns 0, an errno, or -1 if
 * userfaultfd itself is not available to this process (then the check is skipped).
 */
static int uffd_register(void *p, size_t len)
{
	struct uffdio_api api = { .api = UFFD_API };
	struct uffdio_register reg = { .range = { (unsigned long)p, len },
				       .mode = UFFDIO_REGISTER_MODE_MISSING };
	int u = syscall(__NR_userfaultfd, O_CLOEXEC | O_NONBLOCK | UFFD_USER_MODE_ONLY), e = 0;

	if (u < 0)
		return -1;
	if (ioctl(u, UFFDIO_API, &api))
		e = -1;
	else if (ioctl(u, UFFDIO_REGISTER, &reg))
		e = errno;
	close(u);
	return e;
}

/*
 * A MAP_PRIVATE mapping in a child (a kernel that hands out a mapping it cannot fault in
 * kills the child, not the test). Child exit codes: 0 sees the data and copy-on-write holds,
 * 1 mmap failed, 2 does not see the data, 3 mprotect to rw failed, 4 the write reached the
 * region.
 */
static void private_check(int fd, unsigned char *shared, int prot, const char *what)
{
	int st = 0;
	pid_t pid = fork();

	if (!pid) {
		unsigned char *c = mmap(NULL, pg, prot, MAP_PRIVATE, fd, 0);
		unsigned char was;

		if (c == MAP_FAILED)
			_exit(1);
		if (c[5] != shared[5] || c[pg - 1] != shared[pg - 1])
			_exit(2);
		if (!(prot & PROT_WRITE) && mprotect(c, pg, PROT_READ | PROT_WRITE))
			_exit(3);
		was = shared[5];
		c[5] ^= 0xff;
		_exit(shared[5] == was && c[5] == (unsigned char)(was ^ 0xff) ? 0 : 4);
	}
	waitpid(pid, &st, 0);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0,
	      "MAP_PRIVATE %s: sees the data, writes stay private (child %s %d)", what,
	      WIFSIGNALED(st) ? "signal" : "exit", WIFSIGNALED(st) ? WTERMSIG(st) : WEXITSTATUS(st));
}

static int maps_has(void *addr, const char *want)
{
	char line[512], key[32];
	FILE *f = fopen("/proc/self/maps", "r");
	int found = 0;

	snprintf(key, sizeof(key), "%lx-", (unsigned long)addr);
	while (f && fgets(line, sizeof(line), f))
		if (!strncmp(line, key, strlen(key)) && strstr(line, want))
			found = 1;
	if (f)
		fclose(f);
	return found;
}

static int basic(void)
{
	const size_t sz = 5 * pg + 123;	/* not page aligned on purpose */
	char name[ASHMEM_NAME_LEN];
	unsigned long id = 0;
	struct stat st, nst;
	int fd = create("sm-basic", sz);
	unsigned char *p, *q, buf[64];

	CHECK(fstat(fd, &st) == 0 && S_ISCHR(st.st_mode) && stat(node(), &nst) == 0 &&
	      st.st_rdev == nst.st_rdev, "fd is the misc device %s (%u:%u)", node(),
	      major(st.st_rdev), minor(st.st_rdev));
	memset(name, 0, sizeof(name));
	CHECK(ioctl(fd, ASHMEM_GET_NAME, name) == 0 && !strcmp(name, "sm-basic"), "GET_NAME \"%s\"", name);
	CHECK(ioctl(fd, ASHMEM_GET_SIZE) == (int)sz, "GET_SIZE %d", ioctl(fd, ASHMEM_GET_SIZE));
	CHECK(ioctl(fd, ASHMEM_GET_PROT_MASK) == (PROT_READ | PROT_WRITE | PROT_EXEC), "GET_PROT_MASK 0x%x",
	      ioctl(fd, ASHMEM_GET_PROT_MASK));
	CHECK(ioctl(fd, ASHMEM_GET_FILE_ID, &id) == -1 && errno == EINVAL, "GET_FILE_ID before mmap: EINVAL");
	CHECK(mmap(NULL, sz + 2 * pg, PROT_READ, MAP_SHARED, fd, 0) == MAP_FAILED && errno == EINVAL,
	      "mmap larger than the region: EINVAL");

	p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	CHECK(p != MAP_FAILED, "mmap %zu bytes rw shared", sz);
	if (p == MAP_FAILED)
		return 1;
	CHECK(zero(p, sz), "new region reads as zeros");
	fill(p, sz, 7);
	CHECK(maps_has(p, "/dev/ashmem/sm-basic"), "/proc/self/maps names it /dev/ashmem/sm-basic");
	CHECK(ioctl(fd, ASHMEM_GET_FILE_ID, &id) == 0 && id != 0, "GET_FILE_ID %lu", id);
	CHECK(ioctl(fd, ASHMEM_SET_NAME, "other") == -1 && errno == EINVAL, "SET_NAME after mmap: EINVAL");
	CHECK(ioctl(fd, ASHMEM_SET_SIZE, 2 * sz) == -1 && errno == EINVAL, "SET_SIZE after mmap: EINVAL");

	CHECK(lseek(fd, 100, SEEK_SET) == 100 && read(fd, buf, sizeof(buf)) == sizeof(buf) &&
	      !memcmp(buf, p + 100, sizeof(buf)), "lseek(100) + read() see the mapped data");
	{
		char fi[256] = "", path[64];
		snprintf(path, sizeof(path), "/proc/self/fdinfo/%d", fd);
		int f = open(path, O_RDONLY);
		ssize_t n = f < 0 ? -1 : read(f, fi, sizeof(fi) - 1);
		if (f >= 0)
			close(f);
		if (n > 0)
			fi[n] = 0;
		CHECK(strstr(fi, "name:\tsm-basic") && strstr(fi, "size:\t"), "fdinfo has name and size");
	}

	/*
	 * The backing shmem file may not be mapped by itself (remap_file_pages maps it).
	 * On a mapping of its own: a refused MAP_FIXED remap leaves its range unmapped.
	 */
	q = mmap(NULL, pg, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	CHECK(q != MAP_FAILED && syscall(__NR_remap_file_pages, q, pg, 0, 1, 0) == -1 && errno == EPERM,
	      "remap_file_pages on a mapping: EPERM (errno %d)", errno);
	if (q != MAP_FAILED)
		munmap(q, pg);
	{
		int e = uffd_register(p, pg);

		if (e < 0)
			printf("skip userfaultfd not available (%s)\n", strerror(errno));
		else
			CHECK(e == 0, "userfaultfd register of the rw shared mapping: ok (%s)", strerror(e));
	}
	private_check(fd, p, PROT_READ | PROT_WRITE, "rw");

	/* protection mask: remove PROT_WRITE, then the rules for new mappings */
	CHECK(ioctl(fd, ASHMEM_SET_PROT_MASK, PROT_READ) == 0, "SET_PROT_MASK PROT_READ");
	CHECK(ioctl(fd, ASHMEM_GET_PROT_MASK) == PROT_READ, "GET_PROT_MASK now 0x%x", ioctl(fd, ASHMEM_GET_PROT_MASK));
	CHECK(mmap(NULL, pg, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED && errno == EPERM,
	      "new rw shared mapping: EPERM");
	q = mmap(NULL, pg, PROT_READ, MAP_SHARED, fd, 0);
	CHECK(q != MAP_FAILED && same(q, pg, 7), "new read-only mapping sees the data");
	if (q != MAP_FAILED) {
		int e;

		CHECK(mprotect(q, pg, PROT_READ | PROT_WRITE) == -1 && errno == EACCES,
		      "mprotect of it to rw: EACCES (VM_MAYWRITE cleared)");
		e = uffd_register(q, pg);
		if (e >= 0)
			CHECK(e == EPERM, "userfaultfd register of it: EPERM (%s)", strerror(e));
		munmap(q, pg);
	}
	q = mmap(NULL, sz, PROT_READ, MAP_SHARED, fd, 0);
	CHECK(q != MAP_FAILED && same(q, 64, 7), "a second read-only mapping of the whole region");
	if (q != MAP_FAILED)
		munmap(q, sz);
	CHECK(ioctl(fd, ASHMEM_SET_PROT_MASK, PROT_READ | PROT_WRITE) == -1 && errno == EINVAL,
	      "SET_PROT_MASK cannot add PROT_WRITE back: EINVAL");
	p[1] = 0x55;
	CHECK(p[1] == 0x55, "the existing rw mapping stays writable");
	CHECK(mmap(NULL, pg, PROT_READ | PROT_WRITE, MAP_PRIVATE, fd, 0) == MAP_FAILED && errno == EPERM,
	      "new rw private mapping of the read-only region: EPERM");
	private_check(fd, p, PROT_READ, "read-only, then mprotect rw");
	munmap(p, sz);
	close(fd);
	return 0;
}

static int send_fd(int s, int fd)
{
	char c = 'F', cbuf[CMSG_SPACE(sizeof(int))];
	struct iovec iov = { &c, 1 };
	struct msghdr m = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cbuf,
			    .msg_controllen = sizeof(cbuf) };
	struct cmsghdr *cm = CMSG_FIRSTHDR(&m);

	cm->cmsg_level = SOL_SOCKET;
	cm->cmsg_type = SCM_RIGHTS;
	cm->cmsg_len = CMSG_LEN(sizeof(int));
	memcpy(CMSG_DATA(cm), &fd, sizeof(int));
	return sendmsg(s, &m, 0) == 1 ? 0 : -1;
}

static int recv_fd(int s)
{
	char c, cbuf[CMSG_SPACE(sizeof(int))];
	struct iovec iov = { &c, 1 };
	struct msghdr m = { .msg_iov = &iov, .msg_iovlen = 1, .msg_control = cbuf,
			    .msg_controllen = sizeof(cbuf) };
	struct cmsghdr *cm;
	int fd = -1;

	if (recvmsg(s, &m, 0) != 1)
		return -1;
	cm = CMSG_FIRSTHDR(&m);
	if (cm && cm->cmsg_type == SCM_RIGHTS)
		memcpy(&fd, CMSG_DATA(cm), sizeof(int));
	return fd;
}

static int pass(void)
{
	const size_t sz = 64 * pg;
	int sv[2], fd = create("sm-pass", sz), st;
	unsigned long id = 0;
	unsigned char *p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	pid_t pid;

	CHECK(p != MAP_FAILED, "parent maps %zu bytes", sz);
	fill(p, sz, 3);
	ioctl(fd, ASHMEM_GET_FILE_ID, &id);
	socketpair(AF_UNIX, SOCK_STREAM, 0, sv);
	pid = fork();
	if (!pid) {
		/* child: a new process with nothing of the parent's region but the fd it gets */
		int cfd, ok = 1;
		unsigned long cid = 0;
		unsigned char *c;
		char name[ASHMEM_NAME_LEN] = "";

		close(sv[0]);
		munmap(p, sz);
		close(fd);
		cfd = recv_fd(sv[1]);
		ok &= cfd >= 0;
		ok &= ioctl(cfd, ASHMEM_GET_SIZE) == (int)sz;
		ok &= ioctl(cfd, ASHMEM_GET_NAME, name) == 0 && !strcmp(name, "sm-pass");
		ok &= ioctl(cfd, ASHMEM_GET_FILE_ID, &cid) == 0 && cid == id;
		c = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, cfd, 0);
		ok &= c != MAP_FAILED && same(c, sz, 3);
		if (c != MAP_FAILED)
			fill(c, sz, 9);
		_exit(ok ? 0 : 1);
	}
	close(sv[1]);
	CHECK(send_fd(sv[0], fd) == 0, "fd sent over SCM_RIGHTS");
	waitpid(pid, &st, 0);
	CHECK(WIFEXITED(st) && WEXITSTATUS(st) == 0,
	      "child: same size, name and file id, maps it and sees the parent's data");
	CHECK(same(p, sz, 9), "parent sees the child's writes through its own mapping");
	munmap(p, sz);
	close(fd);
	close(sv[0]);
	return 0;
}

static long meminfo(const char *key)
{
	char line[256];
	long v = -1;
	FILE *f = fopen("/proc/meminfo", "r");

	while (f && fgets(line, sizeof(line), f))
		if (!strncmp(line, key, strlen(key)))
			v = atol(line + strlen(key) + 1);
	if (f)
		fclose(f);
	return v;	/* kB */
}

/* resident pages of [p, p+n) */
static long resident(unsigned char *p, size_t n)
{
	size_t pages = n / pg;
	unsigned char *v = malloc(pages);
	long r = 0;

	if (mincore(p, n, v))
		r = -1;
	else
		for (size_t i = 0; i < pages; i++)
			r += v[i] & 1;
	free(v);
	return r;
}

static int pinop(int fd, int op, size_t off, size_t len)
{
	struct ashmem_pin pin = { (uint32_t)off, (uint32_t)len };

	return ioctl(fd, op, &pin);
}

static void drop_caches(void)
{
	int f = open("/proc/sys/vm/drop_caches", O_WRONLY);

	if (f >= 0) {
		if (write(f, "2", 1) != 1)
			perror("drop_caches");
		close(f);
	}
}

/* way: 0 drop_caches=2, 1 ASHMEM_PURGE_ALL_CACHES, 2 memory pressure (limit MB) */
static int purge_round(int way, long limit_mb)
{
	static const char *wn[] = { "drop_caches=2", "PURGE_ALL_CACHES", "memory pressure" };
	const size_t mb = 1 << 20, sz = 32 * mb, ua = 8 * mb, ub = 24 * mb;
	int fd = create("sm-purge", sz);
	unsigned char *p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	long r;

	printf("-- purge by %s\n", wn[way]);
	CHECK(p != MAP_FAILED, "map 32 MiB");
	fill(p, sz, 5);
	CHECK(resident(p, sz) == (long)(sz / pg), "all %ld pages resident", resident(p, sz));
	CHECK(pinop(fd, ASHMEM_UNPIN, ua, ub - ua) == 0, "UNPIN [8 MiB, 24 MiB)");
	CHECK(pinop(fd, ASHMEM_GET_PIN_STATUS, ua, pg) == ASHMEM_IS_UNPINNED, "GET_PIN_STATUS in it: unpinned");
	CHECK(pinop(fd, ASHMEM_GET_PIN_STATUS, 0, ua) == ASHMEM_IS_PINNED, "GET_PIN_STATUS before it: pinned");
	CHECK(pinop(fd, ASHMEM_UNPIN, ua + pg, pg) == 0, "UNPIN of an already unpinned page: 0");

	if (way == 0) {
		drop_caches();
	} else if (way == 1) {
		r = ioctl(fd, ASHMEM_PURGE_ALL_CACHES);
		CHECK(r >= (long)((ub - ua) / pg), "PURGE_ALL_CACHES returns %ld pages on the LRU", r);
	} else {
		int sv[2];
		pid_t pid;
		long got = 0, avail0 = meminfo("MemAvailable");
		long floor_mb = getenv("ASHMEM_TEST_FLOOR_MB") ? atol(getenv("ASHMEM_TEST_FLOOR_MB")) : 700;
		char c = 0;

		if (pipe(sv)) {
			CHECK(0, "pipe: %s", strerror(errno));
			return 1;
		}
		pid = fork();
		if (!pid) {
			/* the hog: 32 MiB steps, each touched, until told to stop or at the limit */
			close(sv[1]);
			fcntl(sv[0], F_SETFL, O_NONBLOCK);
			for (long i = 0; i < limit_mb / 32; i++) {
				unsigned char *h = mmap(NULL, 32 * mb, PROT_READ | PROT_WRITE,
							MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
				if (h == MAP_FAILED)
					break;
				for (size_t j = 0; j < 32 * mb; j += pg)
					h[j] = (unsigned char)(j >> 12) | 1;
				if (read(sv[0], &c, 1) == 1)
					break;
				usleep(20000);
			}
			pause();
			_exit(0);
		}
		close(sv[0]);
		for (int t = 0; t < 600; t++) {
			usleep(100000);
			got = resident(p + ua, ub - ua);
			if (got < (long)((ub - ua) / pg) || meminfo("MemAvailable") < floor_mb * 1024)
				break;
		}
		if (write(sv[1], "x", 1) != 1)
			printf("     (could not tell the hog to stop: %s)\n", strerror(errno));
		printf("     MemAvailable %ld -> %ld MiB, unpinned pages still resident %ld of %ld\n",
		       avail0 >> 10, meminfo("MemAvailable") >> 10, got, (long)((ub - ua) / pg));
		kill(pid, SIGKILL);
		waitpid(pid, NULL, 0);
		close(sv[1]);
	}
	r = resident(p + ua, ub - ua);
	CHECK(r == 0, "unpinned range purged: %ld of %ld pages resident", r, (long)((ub - ua) / pg));
	if (way < 2)
		CHECK(resident(p, ua) == (long)(ua / pg) && resident(p + ub, sz - ub) == (long)((sz - ub) / pg),
		      "pinned ranges still resident");
	else	/* under pressure pinned shmem pages may go to swap (zram): only their data counts */
		printf("     pinned pages resident: %ld of %ld\n", resident(p, ua) + resident(p + ub, sz - ub),
		       (long)((sz - (ub - ua)) / pg));
	CHECK(same(p, ua, 5) && same(p + ub, sz - ub, 5) , "pinned ranges keep their data");
	if (r == 0) {
		CHECK(pinop(fd, ASHMEM_PIN, ua, ub - ua) == ASHMEM_WAS_PURGED, "PIN of the range: WAS_PURGED");
		CHECK(zero(p + ua, ub - ua), "purged range reads as zeros");
	} else {
		pinop(fd, ASHMEM_PIN, ua, ub - ua);
	}
	CHECK(pinop(fd, ASHMEM_PIN, 0, pg) == ASHMEM_NOT_PURGED, "PIN of a pinned page: NOT_PURGED");
	/* a range unpinned and pinned again before any purge keeps its data */
	fill(p + ua, ub - ua, 11);
	pinop(fd, ASHMEM_UNPIN, ua, ub - ua);
	CHECK(pinop(fd, ASHMEM_PIN, ua, ub - ua) == ASHMEM_NOT_PURGED && same(p + ua, ub - ua, 11),
	      "unpin + pin with no purge in between: NOT_PURGED, data kept");
	CHECK(pinop(fd, ASHMEM_UNPIN, 3, pg) == -1 && errno == EINVAL, "UNPIN of an unaligned offset: EINVAL");
	CHECK(pinop(fd, ASHMEM_UNPIN, 0, sz + pg) == -1 && errno == EINVAL, "UNPIN past the end: EINVAL");
	munmap(p, sz);
	close(fd);
	return 0;
}

#ifdef __ANDROID__
static int ndk(void)
{
	const size_t sz = 3 * pg;
	int fd = ASharedMemory_create("sm-ndk", sz);
	struct stat st, nst;
	char link[256] = "", path[64];
	unsigned char *p;

	CHECK(fd >= 0, "ASharedMemory_create(\"sm-ndk\", %zu): fd %d", sz, fd);
	if (fd < 0)
		return 1;
	snprintf(path, sizeof(path), "/proc/self/fd/%d", fd);
	readlink(path, link, sizeof(link) - 1);
	CHECK(fstat(fd, &st) == 0 && S_ISCHR(st.st_mode) && stat(node(), &nst) == 0 &&
	      st.st_rdev == nst.st_rdev, "it is an ashmem fd (%s)", link);
	CHECK(ASharedMemory_getSize(fd) == sz, "ASharedMemory_getSize %zu", ASharedMemory_getSize(fd));
	p = mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	CHECK(p != MAP_FAILED && maps_has(p, "/dev/ashmem/sm-ndk"), "mapped rw, maps name /dev/ashmem/sm-ndk");
	CHECK(ASharedMemory_setProt(fd, PROT_READ) == 0, "ASharedMemory_setProt(PROT_READ)");
	CHECK(mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0) == MAP_FAILED && errno == EPERM,
	      "then a rw shared mapping: EPERM");
	{
		unsigned char *r = mmap(NULL, sz, PROT_READ, MAP_SHARED, fd, 0);

		CHECK(r != MAP_FAILED, "then a read-only shared mapping: ok (%s)",
		      r == MAP_FAILED ? strerror(errno) : "mapped");
		if (r != MAP_FAILED)
			munmap(r, sz);
	}
	close(fd);
	return 0;
}
#else
static int ndk(void)
{
	printf("skip ndk: not an Android build\n");
	return 0;
}
#endif

int main(int argc, char **argv)
{
	const char *t = argc > 1 ? argv[1] : "basic";

	pg = sysconf(_SC_PAGESIZE);
	setvbuf(stdout, NULL, _IONBF, 0);	/* nothing is lost if a check kills us */
	printf("== %s (node %s, page %ld)\n", t, node(), pg);
	if (!strcmp(t, "basic"))
		basic();
	else if (!strcmp(t, "pass"))
		pass();
	else if (!strcmp(t, "purge")) {
		purge_round(0, 0);
		purge_round(1, 0);
	} else if (!strcmp(t, "pressure"))
		purge_round(2, argc > 2 ? atol(argv[2]) : 1024);
	else if (!strcmp(t, "ndk"))
		ndk();
	else
		return printf("unknown test %s\n", t), 2;
	printf("== %s: %d failure(s)\n", t, fails);
	return fails;
}
