/*
 * disk_test make SET COUNT | check SET COUNT | stress SECONDS: does a volume keep what is written to it?
 * disk_test sysctl NAME [NUMBER]: what it says (a number, a text, or so many bytes), after NUMBER is written to it
 * disk_test put PATH NAME=NUMBER...: a file of such lines; disk_test head PATH: its size, day and first 300 bytes
 * disk_test spin THREADS MS: so many processes that count for so long: what each of them got done
 *
 * For /private/var and the package manager's prefix as HFS+ volumes on the flash (var_disk=1, init.c), run in
 * QEMU against a disk file laid out like willow's (tools/willow-qemu-disk.sh). "make" writes a set of files in the ways
 * iOS writes its own: small ones, a big one, through a shared mapping, renamed into place, with extended
 * attributes, links of both kinds, other owners and modes. "check" says in a later boot whether all of it
 * is there and the same. What is in a file follows from the set's and the file's number alone.
 */
#include "mini.h"

#define VAR_AT  "/private/var/mobile/disk_test"
#define JB_AT   "/private/preboot/jb-rw/disk_test"
#define BIG     (48u << 20)

static unsigned char block[65536], back[65536];
static int wrong;

static void
number(char *to, unsigned n)
{
	char digits[12];
	int i = 0;

	do {
		digits[i++] = (char)('0' + n % 10);
	} while ((n /= 10) != 0);
	while (i > 0) {
		*to++ = digits[--i];
	}
	*to = 0;
}

static char *
name(char *to, const char *base, unsigned set, unsigned dir, const char *leaf, unsigned n)
{
	strcpy(to, base);
	strcpy(to + strlen(to), "/set");
	number(to + strlen(to), set);
	if (dir != ~0u) {
		strcpy(to + strlen(to), "/d");
		number(to + strlen(to), dir);
	}
	if (leaf != NULL) {
		strcpy(to + strlen(to), leaf);
		number(to + strlen(to), n);
	}
	return to;
}

static void
fill(unsigned char *to, size_t bytes, unsigned set, unsigned n, unsigned piece)
{
	uint32_t x = set * 2654435761u ^ n * 40503u ^ piece * 2246822519u ^ 0x9e3779b9u;

	for (size_t i = 0; i + 4 <= bytes; i += 4) {
		x ^= x << 13, x ^= x >> 17, x ^= x << 5;
		memcpy(to + i, &x, 4);
	}
}

static int
failed(const char *what, const char *path)
{
	if (wrong++ < 12) {
		printf("disk_test: %s %s: %s\n", what, path, strerror(errno));
	}
	return 0;
}

static unsigned
bytes_of(unsigned n)
{
	return n % 7 == 0 ? 0 : (n * 2221u) % 30000u & ~3u;
}

static int
write_file(const char *path, unsigned set, unsigned n)
{
	unsigned bytes = bytes_of(n);
	int fd = open(path, O_RDWR | O_CREAT | O_TRUNC, 0644);

	if (fd < 0) {
		return failed("create", path);
	}
	fill(block, bytes, set, n, 0);
	if (n % 11 == 5 && bytes > 0) {
		/* as sqlite writes its index: the file made long enough, then stored into through a mapping */
		unsigned char *at;

		if (ftruncate(fd, bytes) != 0 ||
		    (at = mmap(NULL, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) {
			close(fd);
			return failed("map", path);
		}
		memcpy(at, block, bytes);
		munmap(at, bytes);
	} else if (bytes > 0 && write(fd, block, bytes) != (ssize_t)bytes) {
		close(fd);
		return failed("write", path);
	}
	close(fd);
	return 1;
}

static int
same_file(const char *path, unsigned set, unsigned n)
{
	unsigned bytes = bytes_of(n);
	struct stat st;
	int fd = open(path, O_RDONLY, 0), ok;

	if (fd < 0) {
		return failed("open", path);
	}
	fill(block, bytes, set, n, 0);
	ok = fstat(fd, &st) == 0 && st.st_size == (off_t)bytes && read(fd, back, sizeof(back)) == (ssize_t)bytes &&
	    memcmp(block, back, bytes) == 0;
	close(fd);
	return ok ? 1 : failed("DIFFERENT", path);
}

/*
 * An access list with one entry, set the way var_store puts one back (chmod_extended) and read as the attribute it
 * is kept in: iOS's containers are mode 000 and open to their daemon through theirs alone.
 */
#define SYS_CHMOD_EXTENDED      282
#define UID_UNCHANGED           0xffffff9bL

static int
acl(const char *path, int set_it)
{
	uint8_t list[68], there[256];
	uint32_t head[2] = { 0x012cc16du, 1 }, entry[2] = { 1 /* permit */, 1u << 1 | 1u << 7 /* read, search */ };

	memset(list, 0, sizeof(list));
	memcpy(list, &head[0], 4);
	memcpy(list + 36, &head[1], 4);
	memset(list + 44, 0xa5, 16);
	memcpy(list + 60, entry, 8);
	if (set_it) {
		return mini_syscall(SYS_CHMOD_EXTENDED, (long)path, UID_UNCHANGED, UID_UNCHANGED, -1L, (long)list, 0) == 0;
	}
	memset(there, 0, sizeof(there));
	return getxattr(path, "com.apple.system.Security", there, sizeof(there), 0, 0) == (ssize_t)sizeof(list) &&
	    memcmp(there + 44, list + 44, 16) == 0 && there[39] == 1;
}

static void
make(const char *base, unsigned set, unsigned count)
{
	static const char value[] = "com.willow: an attribute";
	char path[256], other[256];
	int fd;

	mkdir(base, 0755);
	if (mkdir(name(path, base, set, ~0u, NULL, 0), 0755) != 0) {
		failed("mkdir", path);
		return;
	}
	for (unsigned n = 0; n < count; n++) {
		if (n % 100 == 0 && mkdir(name(path, base, set, n / 100, NULL, 0), 0750) != 0) {
			failed("mkdir", path);
		}
		if (n % 100 == 0 && !acl(path, 1)) {
			failed("access list onto", path);
		}
		if (n % 5 == 2) {       /* under another name first, then moved over an older file */
			write_file(name(path, base, set, n / 100, "/f", n), set, n + 1);
			write_file(name(other, base, set, n / 100, "/tmp", n), set, n);
			if (rename(other, path) != 0) {
				failed("rename", other);
			}
		} else {
			write_file(name(path, base, set, n / 100, "/f", n), set, n);
		}
		if (n % 10 == 3 && setxattr(path, "com.willow.test", value, sizeof(value), 0, 0) != 0) {
			failed("setxattr", path);
		}
		if (n % 10 == 4 && (chmod(path, 0600) != 0 || chown(path, 501, 501) != 0)) {
			failed("chown", path);
		}
		if (n % 50 == 6 && link(path, name(other, base, set, n / 100, "/hard", n)) != 0) {
			failed("link", other);
		}
		if (n % 50 == 7 && symlink(path, name(other, base, set, n / 100, "/soft", n)) != 0) {
			failed("symlink", other);
		}
		if (n % 50 == 8) {
			write_file(name(other, base, set, n / 100, "/gone", n), set, n);
			if (unlink(other) != 0) {
				failed("unlink", other);
			}
		}
	}
	fd = open(name(path, base, set, ~0u, "/big", 0), O_RDWR | O_CREAT | O_TRUNC, 0644);
	for (unsigned at = 0; fd >= 0 && at < BIG; at += sizeof(block)) {
		fill(block, sizeof(block), set, 1, at);
		if (write(fd, block, sizeof(block)) != (ssize_t)sizeof(block)) {
			failed("write", path);
			break;
		}
	}
	if (fd < 0 || fsync(fd) != 0) {
		failed("fsync", path);
	}
	close(fd);
}

static void
check(const char *base, unsigned set, unsigned count)
{
	char path[256], other[256], value[64];
	struct stat st, st2;
	ssize_t n_read;
	int fd;

	for (unsigned n = 0; n < count; n++) {
		if (set >= 4 && n % 100 == 0 && !acl(name(path, base, set, n / 100, NULL, 0), 0)) {
			failed("access list of", path);
		}
		same_file(name(path, base, set, n / 100, "/f", n), set, n);
		if (n % 10 == 3 && (getxattr(path, "com.willow.test", value, sizeof(value), 0, 0) != 25 ||
		    strcmp(value, "com.willow: an attribute") != 0)) {
			failed("attribute of", path);
		}
		if (n % 10 == 4 && (stat(path, &st) != 0 || st.st_uid != 501 || (st.st_mode & 0777) != 0600)) {
			failed("owner or mode of", path);
		}
		if (n % 50 == 6 && (stat(path, &st) != 0 || stat(name(other, base, set, n / 100, "/hard", n), &st2) != 0 ||
		    st.st_ino != st2.st_ino || st.st_nlink != 2)) {
			failed("hard link", other);
		}
		if (n % 50 == 7 && ((n_read = readlink(name(other, base, set, n / 100, "/soft", n), value, 1)) != 1 ||
		    !same_file(other, set, n))) {
			failed("symbolic link", other);
		}
		if (n % 50 == 8 && lstat(name(other, base, set, n / 100, "/gone", n), &st) == 0) {
			failed("still there:", other);
		}
	}
	fd = open(name(path, base, set, ~0u, "/big", 0), O_RDONLY, 0);
	for (unsigned at = 0; at < BIG; at += sizeof(block)) {
		fill(block, sizeof(block), set, 1, at);
		if (read(fd, back, sizeof(back)) != (ssize_t)sizeof(back) || memcmp(block, back, sizeof(back)) != 0) {
			failed("DIFFERENT", path);
			break;
		}
	}
	close(fd);
}

static long
milliseconds(void)
{
	struct timeval now;

	gettimeofday(&now, NULL);
	return now.tv_sec * 1000 + now.tv_usec / 1000;
}

static unsigned
parse(const char *s)
{
	unsigned n = 0;

	while (*s >= '0' && *s <= '9') {
		n = n * 10 + (unsigned)(*s++ - '0');
	}
	return n;
}

int
main(int argc, char **argv, char **envp)
{
	char type[16] = "?", jb_type[16] = "none";
	struct stat st;
	long start = milliseconds();
	unsigned set, count;
	int jb;

	(void)envp;
	if (argc > 2 && strcmp(argv[1], "sysctl") == 0) {
		static char value[2 << 20];
		size_t size = sizeof(value) - 1;
		int number = argc > 3 ? (int)parse(argv[3]) : 0;

		if (argc > 3 && sysctlbyname(argv[2], NULL, NULL, &number, sizeof(number)) != 0) {
			printf("disk_test: %s=%d: %s\n", argv[2], number, strerror(errno));
		}
		if (sysctlbyname(argv[2], value, &size, NULL, 0) != 0) {
			printf("disk_test: %s: %s\n", argv[2], strerror(errno));
			return 1;
		}
		if (size == 4) {
			memcpy(&number, value, 4);
			printf("disk_test: %s = %d\n", argv[2], number);
		} else {
			size_t shown = size;

			value[size] = 0;
			for (; shown > 0 && size > 400 && size - shown < 300; shown--) {
			}
			printf("disk_test: %s: %lu bytes: ...%s\n", argv[2], (unsigned long)size, size > 400 ? value + shown : value);
		}
		return 0;
	}
	if (argc > 3 && strcmp(argv[1], "put") == 0) {
		int fd = open(argv[2], O_WRONLY | O_CREAT | O_TRUNC, 0644);

		for (int i = 3; i < argc; i++) {
			dprintf(fd, "%s\n", argv[i]);
		}
		close(fd);
		return fd < 0;
	}
	if (argc > 2 && strcmp(argv[1], "head") == 0) {
		static char text[301];
		int fd = open(argv[2], O_RDONLY, 0);

		if (fd < 0 || fstat(fd, &st) != 0) {
			printf("disk_test: %s: %s\n", argv[2], strerror(errno));
			return 1;
		}
		(void)read(fd, text, 300);
		close(fd);
		printf("disk_test: %s: %ld bytes, owner %u, of %ld: %s\n", argv[2], (long)st.st_size, st.st_uid, (long)st.st_mtimespec.tv_sec,
		    text);
		return 0;
	}
	if (argc > 3 && strcmp(argv[1], "spin") == 0) {
		unsigned processes = parse(argv[2]), ms = parse(argv[3]);
		int status;

		for (unsigned p = 0; p < processes; p++) {
			if (fork() == 0) {
				unsigned long n = 0;
				unsigned on[8] = { 0 };

				while (milliseconds() - start < (long)ms) {
					for (volatile int i = 0; i < 10000; i++) {
					}
					uint64_t cpu;

					__asm__ volatile ("mrs %0, tpidr_el0" : "=r" (cpu));    /* (XNU keeps the processor's number there) */
					on[cpu & 7]++;
					n++;
				}
				printf("disk_test: spinner %u: %lu rounds, on processor 0: %u, 1: %u, 2: %u, 3: %u\n", p, n, on[0], on[1], on[2],
				    on[3]);
				_exit(0);
			}
		}
		while (wait4(-1, &status, 0, NULL) > 0) {
		}
		printf("disk_test: %u spinners done in %ld ms\n", processes, milliseconds() - start);
		return 0;
	}
	if (argc < 3) {
		printf("usage: disk_test make SET COUNT | check SET COUNT | stress SECONDS\n");
		return 2;
	}
	jb = stat("/private/preboot/jb-rw", &st) == 0;
	filesystem_of("/private/var", type);
	if (jb) {
		filesystem_of("/private/preboot/jb-rw", jb_type);
	}
	set = parse(argv[2]);
	count = argc > 3 ? parse(argv[3]) : 100;
	if (strcmp(argv[1], "stress") == 0) {
		/* writing for so long, for a machine that is switched off meanwhile; the numbers are what was synced */
		for (unsigned round = 1000; milliseconds() - start < (long)set * 1000; round++) {
			make(VAR_AT, round, 200);
			sync();
			printf("disk_test: round %u is written\n", round);
		}
		return 0;
	}
	if (strcmp(argv[1], "make") == 0) {
		make(VAR_AT, set, count);
		if (jb) {
			make(JB_AT, set, count / 4);
		}
	} else {
		check(VAR_AT, set, count);
		if (jb) {
			check(JB_AT, set, count / 4);
		}
	}
	printf("disk_test: %s set %u of %u files on %s, the prefix on %s: %s (%d wrong), %ld ms\n", argv[1], set, count, type,
	    jb_type, wrong == 0 ? "OK" : "FAILED", wrong, milliseconds() - start);
	return wrong != 0;
}
