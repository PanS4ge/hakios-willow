/*
 * willow_boot: at every start of iOS, the two things the page Settings > Willow (src/willow_settings.m) needs done
 * by root (the job com.willow.boot; static, so that it needs nothing of the system):
 *
 *   1. its settings put back. The governors and the rest are sysctls, kern.redwood.willow_*, and a new boot has
 *      them at their defaults. The page writes what was chosen into
 *      /private/var/mobile/Library/Willow/settings, a line "name=number" each; here they are set again. Only
 *      names that begin with "willow_" are taken, and only numbers.
 *   2. the logs of the runs before made into files. The loader keeps the last 31 of them in the partition
 *      logdump (xnuloader/loader.c, log_keep_last): what is there and was not taken before becomes
 *      /private/var/mobile/Library/Willow/Logs/run-NNNN.txt (run-NNNN-panic.txt if the run ended in one), the
 *      file's date the day that run began. "logs_keep=N" in the settings is how many stay (default 20;
 *      0: none are made, the loader's copies wait in logdump). A file deleted by hand does not come back.
 *
 *   willow_boot             both
 *   willow_boot settings    the first alone
 *   willow_boot logs        the second alone
 *   willow_boot show        what the loader keeps, and nothing done
 */
#include <stdbool.h>
#include "mini.h"

#define AT              "/private/var/mobile/Library/Willow"
#define SETTINGS        AT "/settings"
#define LOGS            AT "/Logs"
#define TAKEN           LOGS "/.taken"          /* the loader's logs already taken: "number crc" a line; first "next N" */
#define DEVICE          "/dev/rufs_logdump"
#define MOBILE          501

/* xnuloader/loader.c, log_keep_last */
#define PLACE           (2u << 20)
#define PLACES_MOST     256
#define BLOCK           4096u
#define MAGIC           0x4e55524f4c4c4957ULL   /* "WILLORUN" */
struct log_kept {
	uint64_t magic;
	uint32_t version, size, number, length, crc, loader_only;
};

#define KEEP_DEFAULT    20
#define KEEP_IN_RAM     5                       /* with /private/var in the memory every megabyte is one less to use */
#define RUN_LINE        "willow: this run began at "

static char settings[16384];
static char text[PLACE] __attribute__((aligned(BLOCK)));
static unsigned char head[BLOCK] __attribute__((aligned(BLOCK)));

static struct { uint32_t number, crc, place, length; } kept[PLACES_MOST], taken[PLACES_MOST];
static uint32_t kept_count, taken_count;

static uint32_t
crc32(const char *p, uint32_t n)
{
	static uint32_t table[256];
	uint32_t c = 0xffffffffu;

	if (table[1] == 0) {
		for (uint32_t i = 0; i < 256; i++) {
			uint32_t x = i;

			for (int k = 0; k < 8; k++) {
				x = (x >> 1) ^ ((x & 1) ? 0xedb88320u : 0);
			}
			table[i] = x;
		}
	}
	while (n-- > 0) {
		c = table[(c ^ (unsigned char)*p++) & 0xff] ^ (c >> 8);
	}
	return ~c;
}

static long
read_file(const char *path, char *to, size_t size)
{
	int fd = open(path, O_RDONLY, 0);
	size_t at = 0;
	ssize_t n;

	if (fd < 0) {
		return -1;
	}
	while (at + 1 < size && (n = read(fd, to + at, size - 1 - at)) > 0) {
		at += (size_t)n;
	}
	to[at] = 0;
	close(fd);
	return (long)at;
}

/* a number at *p, which goes past it; false if there is none */
static bool
number(const char **p, long *value)
{
	const char *at = *p;
	bool minus = *at == '-';

	at += minus;
	if (*at < '0' || *at > '9') {
		return false;
	}
	for (*value = 0; *at >= '0' && *at <= '9' && *value < 100000000000L; at++) {
		*value = *value * 10 + (*at - '0');
	}
	*value = minus ? -*value : *value;
	*p = at;
	return true;
}

/* the settings file's number for `name', or `otherwise' */
static long
setting(const char *name, long otherwise)
{
	size_t length = strlen(name);

	for (const char *p = settings; p != NULL && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
		long value;

		if (strncmp(p, name, length) == 0 && p[length] == '=') {
			p += length + 1;
			if (number(&p, &value)) {
				return value;
			}
		}
	}
	return otherwise;
}

static void
settings_apply(void)
{
	int set = 0, refused = 0;

	for (const char *p = settings; p != NULL && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
		char name[96] = "kern.redwood.";
		size_t at = strlen(name);
		const char *q = p;
		long value;
		int as_int;

		if (strncmp(p, "willow_", 7) != 0) {
			continue;
		}
		while (((*q >= 'a' && *q <= 'z') || (*q >= '0' && *q <= '9') || *q == '_') && at < sizeof(name) - 1) {
			name[at++] = *q++;
		}
		name[at] = 0;
		if (*q++ != '=' || !number(&q, &value)) {
			continue;
		}
		as_int = (int)value;
		if (sysctlbyname(name, NULL, NULL, &as_int, sizeof(as_int)) == 0) {
			set++;
		} else {
			refused++;
			printf("willow_boot: %s=%ld: %s\n", name, value, strerror(errno));
		}
	}
	printf("willow_boot: %d settings of Settings > Willow put back, %d refused\n", set, refused);
}

/* what the loader keeps in logdump, lowest number first */
static int
kept_read(void)
{
	int fd = open(DEVICE, O_RDONLY, 0);

	if (fd < 0) {
		printf("willow_boot: %s: %s\n", DEVICE, strerror(errno));
		return -1;
	}
	for (uint32_t place = 1; place < PLACES_MOST; place++) {
		const struct log_kept *k = (const struct log_kept *)head;
		uint32_t i;

		if (pread(fd, head, BLOCK, (off_t)place * PLACE) != BLOCK) {
			break;
		}
		if (k->magic != MAGIC || k->length == 0 || k->length > PLACE - BLOCK || k->loader_only) {
			continue;
		}
		for (i = kept_count; i > 0 && kept[i - 1].number > k->number; i--) {
			kept[i] = kept[i - 1];
		}
		kept[i].number = k->number;
		kept[i].crc = k->crc;
		kept[i].length = k->length;
		kept[i].place = place;
		kept_count++;
	}
	return fd;
}

static const char *
find(const char *in, uint32_t length, const char *what)
{
	size_t n = strlen(what);

	for (uint32_t i = 0; i + n <= length; i++) {
		if (in[i] == what[0] && memcmp(in + i, what, n) == 0) {
			return in + i;
		}
	}
	return NULL;
}

/* run-0012.txt, run-0012-panic.txt: 12; 0 for any other name */
static uint32_t
run_number(const char *name)
{
	const char *p = name + 4;
	long n;

	return strncmp(name, "run-", 4) == 0 && number(&p, &n) && (strcmp(p, ".txt") == 0 || strcmp(p, "-panic.txt") == 0) ?
	    (uint32_t)n : 0;
}

static void
path_of(char *to, uint32_t n, bool panic)
{
	char digits[5] = { (char)('0' + n / 1000 % 10), (char)('0' + n / 100 % 10), (char)('0' + n / 10 % 10), (char)('0' + n % 10), 0 };

	strcpy(to, LOGS "/run-");
	strcpy(to + strlen(to), digits);
	strcpy(to + strlen(to), panic ? "-panic.txt" : ".txt");
}

/* all but the newest `keep' of them deleted */
static void
thin_out(long keep)
{
	static char entries[32768] __attribute__((aligned(8)));
	static uint32_t found[2048];
	uint32_t count = 0;
	int fd = open(LOGS, O_RDONLY, 0);
	off_t position = 0;
	ssize_t n;

	if (fd < 0) {
		return;
	}
	while ((n = getdirentries(fd, entries, sizeof(entries), &position)) > 0) {
		for (ssize_t at = 0; at < n;) {
			const struct dirent *d = (const struct dirent *)(entries + at);
			uint32_t run = run_number(d->d_name), i;

			if (d->d_reclen == 0) {
				break;
			}
			at += d->d_reclen;
			if (run == 0 || count == sizeof(found) / sizeof(found[0])) {
				continue;
			}
			for (i = count; i > 0 && found[i - 1] > run; i--) {
				found[i] = found[i - 1];
			}
			found[i] = run;
			count++;
		}
	}
	close(fd);
	for (uint32_t i = 0; (long)count - (long)i > keep; i++) {
		char path[160];

		path_of(path, found[i], false);
		(void)unlink(path);
		path_of(path, found[i], true);
		(void)unlink(path);
	}
}

static void
logs_take(void)
{
	static char list[16384];
	char type[16] = "";
	long keep = setting("logs_keep", KEEP_DEFAULT), next = 1;
	bool in_ram = filesystem_of("/private/var", type) == 0 && strcmp(type, "hfs") != 0;
	uint32_t took = 0;
	int fd;

	if (keep <= 0) {
		printf("willow_boot: the runs' logs are not made files (Settings > Willow > Logs)\n");
		return;
	}
	if (in_ram && keep > KEEP_IN_RAM) {
		keep = KEEP_IN_RAM;
	}
	if ((fd = kept_read()) < 0) {
		return;
	}
	if (read_file(TAKEN, list, sizeof(list)) > 0) {
		for (const char *p = list; p != NULL && *p; p = strchr(p, '\n'), p = p ? p + 1 : NULL) {
			long a, b;

			if (strncmp(p, "next ", 5) == 0) {
				p += 5;
				(void)number(&p, &next);
			} else if (number(&p, &a) && *p == ' ' && (p++, number(&p, &b)) && taken_count < PLACES_MOST) {
				taken[taken_count].number = (uint32_t)a;
				taken[taken_count++].crc = (uint32_t)b;
			}
		}
	}
	for (uint32_t i = 0; i < kept_count; i++) {
		const char *began;
		char path[160], part[160];
		bool known = false;
		struct timeval times[2];
		int out;
		uint32_t length = kept[i].length, whole = (length + BLOCK - 1) / BLOCK * BLOCK;

		for (uint32_t k = 0; k < taken_count; k++) {
			known = known || (taken[k].number == kept[i].number && taken[k].crc == kept[i].crc);
		}
		/* (more than are to be kept: the oldest are not even read) */
		if (known || (long)(kept_count - i) > keep) {
			continue;
		}
		if (pread(fd, text, whole, (off_t)kept[i].place * PLACE + BLOCK) != (ssize_t)whole ||
		    crc32(text, length) != kept[i].crc) {
			printf("willow_boot: the log of run %u does not read back as it was written: left out\n", kept[i].number);
			continue;
		}
		path_of(path, (uint32_t)next, find(text, length, "panic(") != NULL);
		strcpy(part, path);
		strcpy(part + strlen(part), ".part");
		if ((out = open(part, O_WRONLY | O_CREAT | O_TRUNC, 0644)) < 0 || write(out, text, length) != (ssize_t)length) {
			printf("willow_boot: %s: %s\n", part, strerror(errno));
			if (out >= 0) {
				close(out);
				(void)unlink(part);
			}
			close(fd);
			return;                 /* (no room: the same again at the next start) */
		}
		close(out);
		(void)chown(part, MOBILE, MOBILE);
		if ((began = find(text, length, RUN_LINE)) != NULL) {
			long when;

			began += strlen(RUN_LINE);
			if (number(&began, &when) && when > 1600000000L) {
				memset(times, 0, sizeof(times));
				times[0].tv_sec = times[1].tv_sec = when;
				(void)utimes(part, times);
			}
		}
		if (rename(part, path) == 0) {
			next++;
			took++;
		}
	}
	close(fd);
	thin_out(keep);
	if ((fd = open(TAKEN ".part", O_WRONLY | O_CREAT | O_TRUNC, 0644)) >= 0) {
		dprintf(fd, "next %ld\n", next);
		for (uint32_t i = 0; i < kept_count; i++) {
			dprintf(fd, "%u %u\n", kept[i].number, kept[i].crc);
		}
		close(fd);
		(void)rename(TAKEN ".part", TAKEN);
	}
	printf("willow_boot: the logs of %u earlier runs are new in " LOGS " (%u are kept in logdump)\n", took, kept_count);
}

int
main(int argc, char **argv, __attribute__((unused)) char **envp)
{
	const char *what = argc > 1 ? argv[1] : "";
	struct timeval now;

	if (strcmp(what, "show") == 0) {
		if (kept_read() < 0) {
			return 1;
		}
		for (uint32_t i = 0; i < kept_count; i++) {
			printf("run %u: %u bytes, in place %u\n", kept[i].number, kept[i].length, kept[i].place);
		}
		printf("%u kept\n", kept_count);
		return 0;
	}
	(void)mkdir("/private/var/mobile/Library", 0755);
	(void)mkdir(AT, 0755);
	(void)mkdir(LOGS, 0755);
	(void)chown(AT, MOBILE, MOBILE);
	(void)chown(LOGS, MOBILE, MOBILE);
	(void)read_file(SETTINGS, settings, sizeof(settings));
	if (what[0] == 0 && gettimeofday(&now, NULL) == 0) {
		/* (into this run's log: what dates the file made of it later) */
		printf(RUN_LINE "%ld\n", (long)now.tv_sec);
	}
	if (strcmp(what, "logs") != 0) {
		settings_apply();
	}
	if (strcmp(what, "settings") != 0) {
		logs_take();
	}
	return 0;
}
