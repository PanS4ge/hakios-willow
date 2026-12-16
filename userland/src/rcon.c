/*
 * rcon: a console over the USB cable, for working on the phone without a trip through recovery
 * for every look at it. With boot-arg usb=9 the kernel makes the phone a network adapter (CDC-NCM,
 * bsd/dev/redwood_usb.c) and en0 on top of it (bsd/dev/redwood_net.c); nothing on either side of
 * the cable answers DHCP, and Windows gives its end an address of 169.254/16 of its own. So:
 *
 *   1. en0 gets 169.254.20.20/16 and is brought up, by the kernel's own requests (SIOCAIFADDR,
 *      SIOCSIFFLAGS) -- configd has no service for an interface without an IOKit object
 *   2. TCP port 2323 on every address takes connections, a process each (fork); a connection is
 *      lines in, the answer out, and after every answer a line "\x1e<status>" -- the client
 *      (willow-hackios/tools/willow.py) waits for it
 *
 * Lines: a program and its arguments (split at blanks, "..." keeps blanks; found in PATH when the
 * name has no '/'), run with the connection as its standard input, output and error. iOS has no
 * shell, so there are no pipes and no redirections, and some things are done here instead:
 *
 *   cd DIR                ls [-l] [PATH...]       cat FILE...          rm PATH...
 *   mkdir DIR             mv FROM TO              kill [-SIG] PID...   sysctl NAME...
 *   dmesg                 the kernel's message buffer (kern.msgbuf)
 *   put PATH SIZE         then SIZE bytes: the file PATH (mode 0755), written whole
 *   get PATH              answers "size N", then N bytes
 *   exit
 *
 * No password: the cable is the only way in -- en0 is that cable, and nothing listens anywhere
 * else. A program that reads from its input waits for the client's lines; one that does not end
 * holds the connection (a second connection is a process of its own, and `kill` ends it).
 */
#include "mini.h"

#define SYS_accept_     30
#define SYS_ioctl_      54
#define SYS_setsockopt_ 105
#define SYS_listen_     106
#define SYS_kill_       37
#define SYS_reboot_     55
#define SYS_proc_info_  336

#define AF_INET_        2
#define SOCK_DGRAM_     2
#define SOL_SOCKET_     0xffff
#define SO_REUSEADDR_   0x0004
#define WNOHANG_        1
#define IFF_UP_         0x1

#define SIOCSIFFLAGS_   0x80206910u     /* _IOW('i', 16, struct ifreq) */
#define SIOCGIFFLAGS_   0xc0206911u     /* _IOWR('i', 17, struct ifreq) */
#define SIOCAIFADDR_    0x8040691au     /* _IOW('i', 26, struct ifaliasreq) */

#define PORT            2323
#define INTERFACE       interface
static const char *interface = "en0";   /* the cable's: en1 where the radio is en0 (mss_step=14) */
#define END             "\x1e"          /* starts the line that ends an answer */

struct sockaddr_in_ {
	uint8_t  len, family;
	uint16_t port;                  /* network order */
	uint32_t addr;                  /* network order */
	uint8_t  zero[8];
};

struct ifreq_ {
	char name[16];
	union {
		struct sockaddr_in_ addr;
		short flags;
		uint8_t pad[16];
	} u;
};

struct ifaliasreq_ {
	char name[16];
	struct sockaddr_in_ addr, broadaddr, mask;
};

static uint16_t
net16(uint16_t v)
{
	return (uint16_t)(v << 8 | v >> 8);
}

/* a.b.c.d in network order: the bytes in memory as written */
static uint32_t
ipv4(uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
	return a | b << 8 | c << 16 | d << 24;
}

static struct sockaddr_in_
inet(uint32_t addr, uint16_t port)
{
	struct sockaddr_in_ s;

	memset(&s, 0, sizeof(s));
	s.len = sizeof(s);
	s.family = AF_INET_;
	s.port = net16(port);
	s.addr = addr;
	return s;
}

static int
ioctl_(int fd, unsigned long request, void *arg)
{
	return (int)mini_syscall(SYS_ioctl_, fd, (long)request, (long)arg, 0, 0, 0);
}

/* 1. en0: wait for it (the cable may come late), give it its address, bring it up. */
static void
address_en0(void)
{
	struct ifreq_ ifr;
	struct ifaliasreq_ ifra;
	int s = socket(AF_INET_, SOCK_DGRAM_, 0), waited = 0;

	if (s < 0) {
		printf("rcon: no socket for the interface requests: %s\n", strerror(errno));
		return;
	}
	memset(&ifr, 0, sizeof(ifr));
	strcpy(ifr.name, "en1");
	if (ioctl_(s, SIOCGIFFLAGS_, &ifr) == 0) {
		interface = "en1";
	}
	for (;;) {
		memset(&ifr, 0, sizeof(ifr));
		strcpy(ifr.name, INTERFACE);
		if (ioctl_(s, SIOCGIFFLAGS_, &ifr) == 0) {
			break;
		}
		if (waited == 0) {
			printf("rcon: no %s yet (usb=9?): waiting for it\n", INTERFACE);
		}
		if (++waited > 600) {
			printf("rcon: no %s after 10 minutes: serving without it\n", INTERFACE);
			close(s);
			return;
		}
		usleep(1000000);
	}
	memset(&ifra, 0, sizeof(ifra));
	strcpy(ifra.name, INTERFACE);
	ifra.addr = inet(ipv4(169, 254, 20, 20), 0);
	ifra.broadaddr = inet(ipv4(169, 254, 255, 255), 0);
	ifra.mask = inet(ipv4(255, 255, 0, 0), 0);
	if (ioctl_(s, SIOCAIFADDR_, &ifra) != 0) {
		printf("rcon: %s: the address is not taken: %s\n", INTERFACE, strerror(errno));
	}
	/* and one where Windows' end is: 192.168.137.1 if the PC's connection was ever shared with the adapter */
	ifra.addr = inet(ipv4(192, 168, 137, 20), 0);
	ifra.broadaddr = inet(ipv4(192, 168, 137, 255), 0);
	ifra.mask = inet(ipv4(255, 255, 255, 0), 0);
	if (strcmp(interface, "en1") == 0 && ioctl_(s, SIOCAIFADDR_, &ifra) != 0) {
		printf("rcon: %s: the second address is not taken: %s\n", INTERFACE, strerror(errno));
	}
	ifr.u.flags |= IFF_UP_;
	if (ioctl_(s, SIOCSIFFLAGS_, &ifr) != 0) {
		printf("rcon: %s does not come up: %s\n", INTERFACE, strerror(errno));
	}
	printf("rcon: %s is 169.254.20.20/16, port %d\n", INTERFACE, PORT);
	close(s);
}

/* ---- a connection ---- */

static int conn;
static char inbuf[8192];
static size_t in_at, in_len;

static int
in_byte(void)
{
	if (in_at == in_len) {
		ssize_t n = read(conn, inbuf, sizeof(inbuf));

		if (n <= 0) {
			return -1;
		}
		in_at = 0;
		in_len = (size_t)n;
	}
	return (unsigned char)inbuf[in_at++];
}

/* a line without its end; 0 at the end of the connection */
static int
in_line(char *line, size_t size)
{
	size_t n = 0;
	int c;

	while ((c = in_byte()) >= 0 && c != '\n') {
		if (c != '\r' && n + 1 < size) {
			line[n++] = (char)c;
		}
	}
	line[n] = 0;
	return c >= 0 || n > 0;
}

static int
out(const void *data, size_t length)
{
	const char *p = data;

	while (length > 0) {
		ssize_t n = write(conn, p, length);

		if (n <= 0) {
			return 0;
		}
		p += n;
		length -= (size_t)n;
	}
	return 1;
}

static void
done(int status)
{
	dprintf(conn, END "%d\n", status);
}

/* blanks between arguments, "..." for one with blanks in it */
static int
split(char *line, char **argv, int most)
{
	int argc = 0;

	while (*line && argc < most - 1) {
		while (*line == ' ' || *line == '\t') {
			line++;
		}
		if (!*line) {
			break;
		}
		if (*line == '"') {
			argv[argc++] = ++line;
			while (*line && *line != '"') {
				line++;
			}
		} else {
			argv[argc++] = line;
			while (*line && *line != ' ' && *line != '\t') {
				line++;
			}
		}
		if (*line) {
			*line++ = 0;
		}
	}
	argv[argc] = NULL;
	return argc;
}

static int
number(const char *s)
{
	int n = 0, sign = 1;

	if (*s == '-') {
		sign = -1;
		s++;
	}
	while (*s >= '0' && *s <= '9') {
		n = n * 10 + (*s++ - '0');
	}
	return n * sign;
}

static const char *const path_dirs[] = {
	"/redwood/bin", "/usr/bin", "/bin", "/usr/sbin", "/sbin", "/usr/libexec", "/usr/local/bin", NULL
};

static int
find_program(const char *name, char *path, size_t size)
{
	struct stat st;

	if (strchr(name, '/') != NULL) {
		if (strlen(name) + 1 > size) {
			return 0;
		}
		strcpy(path, name);
		return stat(path, &st) == 0;
	}
	for (int i = 0; path_dirs[i] != NULL; i++) {
		size_t d = strlen(path_dirs[i]), n = strlen(name);

		if (d + 1 + n + 1 > size) {
			continue;
		}
		memcpy(path, path_dirs[i], d);
		path[d] = '/';
		memcpy(path + d + 1, name, n + 1);
		if (stat(path, &st) == 0 && (st.st_mode & S_IFMT) == S_IFREG) {
			return 1;
		}
	}
	return 0;
}

static int
run(char **argv)
{
	static char path[1024];
	static char *envp[] = { "PATH=/redwood/bin:/usr/bin:/bin:/usr/sbin:/sbin:/usr/libexec", "HOME=/var/root",
		                "TERM=dumb", NULL };
	int status = 0;
	pid_t pid;

	if (!find_program(argv[0], path, sizeof(path))) {
		dprintf(conn, "rcon: %s: no such program\n", argv[0]);
		return 127;
	}
	pid = fork();
	if (pid < 0) {
		dprintf(conn, "rcon: fork: %s\n", strerror(errno));
		return 126;
	}
	if (pid == 0) {
		dup2(conn, 0);
		dup2(conn, 1);
		dup2(conn, 2);
		if (conn > 2) {
			close(conn);
		}
		execve(path, argv, envp);
		dprintf(2, "rcon: %s: %s\n", path, strerror(errno));
		_exit(126);
	}
	if (wait4(pid, &status, 0, NULL) < 0) {
		return 126;
	}
	if (!WIFEXITED(status)) {
		dprintf(conn, "rcon: %s: signal %d\n", argv[0], WTERMSIG(status));
		return 128 + WTERMSIG(status);
	}
	return WEXITSTATUS(status);
}

static void
mode_string(uint16_t mode, char *s)
{
	static const char types[] = "?pc?d?b?-?l?s???";

	s[0] = types[(mode >> 12) & 15];
	for (int i = 0; i < 9; i++) {
		s[1 + i] = (mode & (0400 >> i)) ? "rwxrwxrwx"[i] : '-';
	}
	s[10] = 0;
}

static int
ls_one(const char *path, int long_form)
{
	static char buf[16384], full[2048];
	struct stat st;
	off_t position = 0;
	ssize_t n;
	int fd;

	if (lstat(path, &st) != 0) {
		dprintf(conn, "ls: %s: %s\n", path, strerror(errno));
		return 1;
	}
	if ((st.st_mode & S_IFMT) != S_IFDIR) {
		char m[11];

		mode_string(st.st_mode, m);
		if (long_form) {
			dprintf(conn, "%s %5u %10lld %s\n", m, st.st_uid, (long long)st.st_size, path);
		} else {
			dprintf(conn, "%s\n", path);
		}
		return 0;
	}
	fd = open(path, O_RDONLY | O_DIRECTORY, 0);
	if (fd < 0) {
		dprintf(conn, "ls: %s: %s\n", path, strerror(errno));
		return 1;
	}
	while ((n = getdirentries(fd, buf, sizeof(buf), &position)) > 0) {
		for (ssize_t at = 0; at < n;) {
			struct dirent *d = (struct dirent *)(buf + at);

			at += d->d_reclen;
			if (d->d_reclen == 0) {
				break;
			}
			if (strcmp(d->d_name, ".") == 0 || strcmp(d->d_name, "..") == 0) {
				continue;
			}
			if (!long_form) {
				dprintf(conn, "%s%s\n", d->d_name, d->d_type == DT_DIR ? "/" : d->d_type == DT_LNK ? "@" : "");
				continue;
			}
			{
				size_t a = strlen(path), b = strlen(d->d_name);
				char m[11];

				if (a + 1 + b + 1 > sizeof(full)) {
					continue;
				}
				memcpy(full, path, a);
				full[a] = '/';
				memcpy(full + a + 1, d->d_name, b + 1);
				if (lstat(full, &st) != 0) {
					dprintf(conn, "?????????? %s\n", d->d_name);
					continue;
				}
				mode_string(st.st_mode, m);
				dprintf(conn, "%s %5u %10lld %s\n", m, st.st_uid, (long long)st.st_size, d->d_name);
			}
		}
	}
	close(fd);
	return 0;
}

static int
cat_one(const char *path)
{
	static char buf[16384];
	ssize_t n;
	int fd = open(path, O_RDONLY, 0);

	if (fd < 0) {
		dprintf(conn, "cat: %s: %s\n", path, strerror(errno));
		return 1;
	}
	while ((n = read(fd, buf, sizeof(buf))) > 0) {
		if (!out(buf, (size_t)n)) {
			break;
		}
	}
	close(fd);
	return 0;
}

/* put PATH SIZE: exactly SIZE bytes follow, whatever happens to the file */
static int
put(const char *path, long size)
{
	static char buf[16384];
	int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0755), ok = fd >= 0;
	long left = size;

	if (!ok) {
		dprintf(conn, "put: %s: %s\n", path, strerror(errno));
	}
	while (left > 0) {
		size_t want = left < (long)sizeof(buf) ? (size_t)left : sizeof(buf), got = 0;

		while (got < want) {
			int c = in_byte();

			if (c < 0) {
				if (fd >= 0) {
					close(fd);
				}
				return -1;
			}
			buf[got++] = (char)c;
		}
		if (ok && write(fd, buf, got) != (ssize_t)got) {
			dprintf(conn, "put: %s: %s\n", path, strerror(errno));
			ok = 0;
		}
		left -= (long)got;
	}
	if (fd >= 0) {
		fsync(fd);
		close(fd);
		chmod(path, 0755);
	}
	if (ok) {
		dprintf(conn, "put: %s: %ld bytes\n", path, size);
	}
	return ok ? 0 : 1;
}

static int
get(const char *path)
{
	static char buf[16384];
	struct stat st;
	ssize_t n;
	int fd = open(path, O_RDONLY, 0);

	if (fd < 0 || fstat(fd, &st) != 0) {
		dprintf(conn, "size -1 %s\n", strerror(errno));
		if (fd >= 0) {
			close(fd);
		}
		return 1;
	}
	dprintf(conn, "size %lld\n", (long long)st.st_size);
	for (off_t left = st.st_size; left > 0; left -= n) {
		n = read(fd, buf, left < (off_t)sizeof(buf) ? (size_t)left : sizeof(buf));
		if (n <= 0) {
			/* the length was promised: make it up with zeros rather than leave the client waiting */
			memset(buf, 0, sizeof(buf));
			n = left < (off_t)sizeof(buf) ? left : (off_t)sizeof(buf);
		}
		if (!out(buf, (size_t)n)) {
			break;
		}
	}
	close(fd);
	return 0;
}

/* screen: what the panel shows (kern.redwood.screen: "RWSC", width, height, bytes a row, the rows), as get sends a file */
static int
screen(void)
{
	static char buf[16 << 20];
	size_t size = sizeof(buf);

	if (sysctlbyname("kern.redwood.screen", buf, &size, NULL, 0) != 0) {
		dprintf(conn, "size -1 kern.redwood.screen: %s\n", strerror(errno));
		return 1;
	}
	dprintf(conn, "size %lld\n", (long long)size);
	out(buf, size);
	return 0;
}

static int
sysctl_show(const char *name)
{
	static char value[8192];
	size_t size = sizeof(value) - 1;

	if (sysctlbyname(name, value, &size, NULL, 0) != 0) {
		dprintf(conn, "sysctl: %s: %s\n", name, strerror(errno));
		return 1;
	}
	if (size == 4) {
		dprintf(conn, "%s: %d\n", name, *(int *)value);
	} else if (size == 8) {
		dprintf(conn, "%s: %lld\n", name, *(long long *)value);
	} else {
		value[size] = 0;
		for (size_t i = 0; i < size; i++) {
			if (value[i] == 0) {
				value[i] = ' ';
			}
		}
		dprintf(conn, "%s: %s\n", name, value);
	}
	return 0;
}

static int
dmesg(void)
{
	static char buf[1 << 20];
	size_t size = sizeof(buf);
	size_t start = 0;

	/* the buffer's text: proc_info(PROC_INFO_CALL_KERNMSGBUF) as dmesg(8) has it (kern.msgbuf is only its size) */
	long got = mini_syscall(SYS_proc_info_, 4 /* PROC_INFO_CALL_KERNMSGBUF */, 0, 0, 0, (long)buf, (long)sizeof(buf));

	if (got < 0) {
		dprintf(conn, "dmesg: %s\n", strerror(errno));
		return 1;
	}
	size = (size_t)got;
	while (start < size && buf[start] == 0) {
		start++;
	}
	out(buf + start, size - start);
	return 0;
}

static int
command(char *line)
{
	char *argv[64];
	int argc = split(line, argv, 64), status = 0;

	if (argc == 0) {
		return 0;
	}
	if (strcmp(argv[0], "cd") == 0) {
		if (chdir(argc > 1 ? argv[1] : "/var/root") != 0) {
			dprintf(conn, "cd: %s\n", strerror(errno));
			return 1;
		}
		return 0;
	}
	if (strcmp(argv[0], "ls") == 0) {
		int long_form = argc > 1 && strcmp(argv[1], "-l") == 0, first = 1 + long_form;

		if (argc <= first) {
			return ls_one(".", long_form);
		}
		for (int i = first; i < argc; i++) {
			if (argc - first > 1) {
				dprintf(conn, "%s:\n", argv[i]);
			}
			status |= ls_one(argv[i], long_form);
		}
		return status;
	}
	if (strcmp(argv[0], "cat") == 0) {
		for (int i = 1; i < argc; i++) {
			status |= cat_one(argv[i]);
		}
		return status;
	}
	if (strcmp(argv[0], "rm") == 0) {
		for (int i = 1; i < argc; i++) {
			if (unlink(argv[i]) != 0 && rmdir(argv[i]) != 0) {
				dprintf(conn, "rm: %s: %s\n", argv[i], strerror(errno));
				status = 1;
			}
		}
		return status;
	}
	if (strcmp(argv[0], "mkdir") == 0) {
		for (int i = 1; i < argc; i++) {
			if (mkdir(argv[i], 0755) != 0) {
				dprintf(conn, "mkdir: %s: %s\n", argv[i], strerror(errno));
				status = 1;
			}
		}
		return status;
	}
	if (strcmp(argv[0], "mv") == 0 && argc == 3) {
		if (rename(argv[1], argv[2]) != 0) {
			dprintf(conn, "mv: %s\n", strerror(errno));
			return 1;
		}
		return 0;
	}
	/* ln TARGET NAME: a symbolic link; a link already there under NAME is replaced (the time zone: ln
	 * /var/db/timezone/zoneinfo/Europe/Warsaw /private/var/db/timezone/localtime) */
	if (strcmp(argv[0], "ln") == 0 && argc == 3) {
		char old[1024];

		if (readlink(argv[2], old, sizeof(old)) >= 0) {
			unlink(argv[2]);
		}
		if (symlink(argv[1], argv[2]) != 0) {
			dprintf(conn, "ln: %s\n", strerror(errno));
			return 1;
		}
		return 0;
	}
	if (strcmp(argv[0], "kill") == 0) {
		int sig = 15, i = 1;

		if (argc > 1 && argv[1][0] == '-') {
			sig = number(argv[1] + 1);
			i = 2;
		}
		for (; i < argc; i++) {
			if (mini_syscall(SYS_kill_, number(argv[i]), sig, 1, 0, 0, 0) != 0) {
				dprintf(conn, "kill: %s: %s\n", argv[i], strerror(errno));
				status = 1;
			}
		}
		return status;
	}
	if (strcmp(argv[0], "sysctl") == 0) {
		for (int i = 1; i < argc; i++) {
			char *equals = strchr(argv[i], '=');

			if (equals != NULL) {
				/* name=number: set (an int) */
				int value = (int)number(equals + 1);

				*equals = 0;
				if (sysctlbyname(argv[i], NULL, NULL, &value, sizeof(value)) != 0) {
					dprintf(conn, "sysctl: %s: %s\n", argv[i], strerror(errno));
					status = 1;
					continue;
				}
			}
			status |= sysctl_show(argv[i]);
		}
		return status;
	}
	if (strcmp(argv[0], "reboot") == 0) {
		/* reboot: iOS again; reboot recovery: into OrangeFox (kern.redwood.reboot_to=3); reboot off: power off */
		int to = argc > 1 && strcmp(argv[1], "recovery") == 0 ? 3 : 0;
		long howto = argc > 1 && strcmp(argv[1], "off") == 0 ? 0x8 /* RB_HALT */ : 0;

		int now = howto ? 1 : to ? 3 : 2;

		/* the answer first: after it there is no one to give it */
		dprintf(conn, "rcon: %s\n" END "0\n", howto ? "powering off" : to ? "restarting into recovery" : "restarting");
		usleep(300000);
		sync();         /* with /private/var on the flash (var_disk=1): what memory still holds of it */
		/*
		 * At once, by the loader, without the shutdown (kern.redwood.reset_now): the shutdown is where
		 * runs 53 and 59 stayed. /var has its last periodic save. A kernel without it: reboot(2).
		 */
		if (sysctlbyname("kern.redwood.reset_now", NULL, NULL, &now, sizeof(now)) == 0) {
			usleep(10000000);
		}
		if (sysctlbyname("kern.redwood.reboot_to", NULL, NULL, &to, sizeof(to)) != 0 && to != 0) {
			dprintf(conn, "reboot: kern.redwood.reboot_to: %s\n", strerror(errno));
			return 1;
		}
		mini_syscall(SYS_reboot_, howto, 0, 0, 0, 0, 0);
		dprintf(conn, "reboot: %s\n", strerror(errno));
		return 1;
	}
	if (strcmp(argv[0], "dmesg") == 0) {
		return dmesg();
	}
	if (strcmp(argv[0], "put") == 0 && argc == 3) {
		return put(argv[1], number(argv[2]));
	}
	if (strcmp(argv[0], "get") == 0 && argc == 2) {
		return get(argv[1]);
	}
	if (strcmp(argv[0], "screen") == 0) {
		return screen();
	}
	return run(argv);
}

static void
session(void)
{
	static char line[4096];

	dprintf(conn, "willow rcon: iOS 16.5 on the Redmi Note 8T; pid %d\n", getpid());
	done(0);
	chdir("/var/root");
	while (in_line(line, sizeof(line))) {
		int status;

		if (strcmp(line, "exit") == 0) {
			break;
		}
		status = command(line);
		if (status < 0) {
			break;          /* the connection ended inside a put */
		}
		done(status);
	}
}

int
main(int argc, char **argv, char **envp)
{
	struct sockaddr_in_ any = inet(0, PORT);
	int listener, one = 1, status;

	(void)argc;
	(void)argv;
	(void)envp;
	address_en0();
	listener = socket(AF_INET_, SOCK_STREAM, 0);
	if (listener < 0) {
		printf("rcon: socket: %s\n", strerror(errno));
		return 1;
	}
	mini_syscall(SYS_setsockopt_, listener, SOL_SOCKET_, SO_REUSEADDR_, (long)&one, sizeof(one), 0);
	if (bind(listener, &any, sizeof(any)) != 0 || mini_syscall(SYS_listen_, listener, 4, 0, 0, 0, 0) != 0) {
		printf("rcon: port %d: %s\n", PORT, strerror(errno));
		return 1;
	}
	for (;;) {
		long c = mini_syscall(SYS_accept_, listener, 0, 0, 0, 0, 0);

		while (wait4(-1, &status, WNOHANG_, NULL) > 0) {
		}
		if (c < 0) {
			usleep(100000);
			continue;
		}
		if (fork() == 0) {
			close(listener);
			conn = (int)c;
			session();
			_exit(0);
		}
		close((int)c);
	}
}
