/* Mochi: the basic commands, in one program that looks at argv[0]. */
#include "mochi.h"

static const char *me;
#define FAIL(what) (rc = fail(me, what))

/* Takes -abc options off the front; returns a bit mask of `set`. */
static unsigned
options(int *ac, char ***av, const char *set)
{
	unsigned m = 0;
	while (*ac > 1 && (*av)[1][0] == '-' && (*av)[1][1]) {
		for (char *c = (*av)[1] + 1; *c; c++) {
			const char *p = strchr(set, *c);
			if (!p) { eprintf("%s: unknown option -%c\n", me, *c); exit(2); }
			m |= 1u << (p - set);
		}
		(*ac)--, (*av)++;
	}
	return m;
}
static const char *base(const char *p) { const char *s = strrchr(p, '/'); return s ? s + 1 : p; }
static char *
join(const char *d, const char *n)
{
	char *p = malloc(strlen(d) + strlen(n) + 2);
	strcpy(p, d);
	if (*p && p[strlen(p) - 1] != '/') strcat(p, "/");
	return strcat(p, n);
}
static bool isdir(const char *p) { struct stat s; return stat(p, &s) == 0 && S_ISDIR(s.st_mode); }

static void
date_str(int64_t t, char *b, size_t n)
{
	int64_t days = t / 86400, z = days + 719468, era = z / 146097;
	int64_t doe = z - era * 146097, yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
	int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
	int64_t m = mp < 10 ? mp + 3 : mp - 9;
	snprintf(b, n, "%04ld-%02ld-%02ld %02ld:%02ld:%02ld", (long)(yoe + era * 400 + (m <= 2)), (long)m,
	    (long)(doy - (153 * mp + 2) / 5 + 1), (long)(t % 86400 / 3600), (long)(t % 3600 / 60), (long)(t % 60));
}

static void
ls_one(const char *path, const char *name, unsigned o)
{
	struct stat s;
	char when[32], to[1025];
	if (!(o & 1)) {
		if (o & 4) lstat(path, &s), printf("%lu ", (unsigned long)s.st_ino);
		printf("%s\n", name);
		return;
	}
	if (lstat(path, &s) < 0) { fail(me, path); return; }
	char mode[11] = "?rwxrwxrwx";
	int t = s.st_mode & S_IFMT;
	mode[0] = t == 0040000 ? 'd' : t == 0120000 ? 'l' : t == 0020000 ? 'c' : t == 0060000 ? 'b' :
	    t == 0140000 ? 's' : t == 0010000 ? 'p' : '-';
	for (int i = 0; i < 9; i++) if (!(s.st_mode & (0400 >> i))) mode[i + 1] = '-';
	if (s.st_mode & 04000) mode[3] = 's';
	if (s.st_mode & 02000) mode[6] = 's';
	if (s.st_mode & 01000) mode[9] = 't';
	date_str(s.st_mtim.tv_sec, when, sizeof(when));
	if (o & 4) printf("%lu ", (unsigned long)s.st_ino);
	printf("%s %3d %4u %4u ", mode, s.st_nlink, s.st_uid, s.st_gid);
	if (t == 0020000 || t == 0060000) printf("%3u,%6u", (unsigned)s.st_rdev >> 24, s.st_rdev & 0xffffff);
	else printf("%10ld", (long)s.st_size);
	printf(" %s %s", when, name);
	if (t == 0120000) {
		ssize_t n = readlink(path, to, sizeof(to) - 1);
		printf(" -> %.*s", n < 0 ? 0 : (int)n, to);
	}
	printf("\n");
}
static int strpcmp(const void *a, const void *b) { return strcmp(*(char *const *)a, *(char *const *)b); }

static int
do_ls(int ac, char **av)
{
	int rc = 0;
	unsigned o = options(&ac, &av, "lai1d");
	char *dot[] = { NULL, "." };
	if (ac < 2) av = dot, ac = 2;
	const bool many = ac > 2;
	for (int i = 1; i < ac; i++) {
		struct stat s;
		if (lstat(av[i], &s) < 0) { FAIL(av[i]); continue; }
		if ((o & 16) || (!isdir(av[i])) || (S_ISLNK(s.st_mode) && (o & 1))) { ls_one(av[i], av[i], o); continue; }
		DIR *d = opendir(av[i]);
		if (!d) { FAIL(av[i]); continue; }
		size_t n = 0, cap = 64;
		char **v = malloc(cap * sizeof(*v));
		struct dirent *e;
		while ((e = readdir(d))) {
			if (e->d_name[0] == '.' && !(o & 2)) continue;
			if (n == cap) {
				char **w = malloc(2 * cap * sizeof(*v));
				memcpy(w, v, cap * sizeof(*v));
				free(v), v = w, cap *= 2;
			}
			v[n++] = strdup(e->d_name);
		}
		closedir(d);
		sort(v, n, sizeof(*v), strpcmp);
		if (many) printf("%s%s:\n", i > 1 ? "\n" : "", av[i]);
		for (size_t k = 0; k < n; k++) {
			char *p = join(av[i], v[k]);
			ls_one(p, v[k], o);
			free(p), free(v[k]);
		}
		free(v);
	}
	return rc;
}

static int
copy_fd(int in, int out)
{
	static char b[65536];
	ssize_t n, w;
	while ((n = read(in, b, sizeof(b))) > 0) {
		for (ssize_t o = 0; o < n; o += w) if ((w = write(out, b + o, n - o)) <= 0) return -1;
	}
	return n < 0 ? -1 : 0;
}

static int
do_cat(int ac, char **av)
{
	int rc = 0;
	if (ac < 2) return copy_fd(0, 1) ? FAIL("stdin") : 0;
	for (int i = 1; i < ac; i++) {
		int fd = open(av[i], O_RDONLY, 0);
		if (fd < 0 || copy_fd(fd, 1)) FAIL(av[i]);
		if (fd >= 0) close(fd);
	}
	return rc;
}

static int
do_echo(int ac, char **av)
{
	bool nl = true;
	if (ac > 1 && !strcmp(av[1], "-n")) nl = false, ac--, av++;
	for (int i = 1; i < ac; i++) printf("%s%s", i > 1 ? " " : "", av[i]);
	if (nl) printf("\n");
	return 0;
}

static int
do_mkdir(int ac, char **av)
{
	int rc = 0;
	unsigned o = options(&ac, &av, "p");
	for (int i = 1; i < ac; i++) {
		if (o) {
			for (char *c = av[i] + 1; *c; c++) {
				if (*c != '/') continue;
				*c = 0;
				if (mkdir(av[i], 0755) < 0 && errno != EEXIST && !isdir(av[i])) FAIL(av[i]);
				*c = '/';
			}
			if (isdir(av[i])) continue;
		}
		if (mkdir(av[i], 0755) < 0) FAIL(av[i]);
	}
	return rc;
}
static int do_rmdir(int ac, char **av) { int rc = 0; for (int i = 1; i < ac; i++) if (rmdir(av[i]) < 0) FAIL(av[i]); return rc; }

static int
remove_tree(const char *p, bool rec, bool force)
{
	struct stat s;
	int rc = 0;
	if (lstat(p, &s) < 0) return force && errno == ENOENT ? 0 : FAIL(p);
	if (!S_ISDIR(s.st_mode)) return unlink(p) < 0 ? FAIL(p) : 0;
	if (!rec) { errno = EISDIR; return FAIL(p); }
	/* Removing while reading would skip names, so start over until empty. */
	for (bool again = true; again && !rc; ) {
		again = false;
		DIR *d = opendir(p);
		struct dirent *e;
		if (!d) return FAIL(p);
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			char *c = join(p, e->d_name);
			rc |= remove_tree(c, true, force);
			free(c);
			again = true;
		}
		closedir(d);
	}
	return rmdir(p) < 0 ? FAIL(p) : rc;
}
static int
do_rm(int ac, char **av)
{
	unsigned o = options(&ac, &av, "rfR");
	int rc = 0;
	for (int i = 1; i < ac; i++) rc |= remove_tree(av[i], o & 5, o & 2);
	return rc;
}

static int
copy(const char *from, const char *to, bool rec)
{
	struct stat s;
	int rc = 0;
	char l[1025];
	if ((rec ? lstat(from, &s) : stat(from, &s)) < 0) return FAIL(from);
	if (S_ISLNK(s.st_mode)) {
		ssize_t n = readlink(from, l, sizeof(l) - 1);
		if (n < 0) return FAIL(from);
		l[n] = 0;
		return symlink(l, to) < 0 ? FAIL(to) : 0;
	}
	if (S_ISDIR(s.st_mode)) {
		if (!rec) { errno = EISDIR; return FAIL(from); }
		if (mkdir(to, s.st_mode & 0777) < 0 && errno != EEXIST) return FAIL(to);
		DIR *d = opendir(from);
		struct dirent *e;
		if (!d) return FAIL(from);
		while ((e = readdir(d))) {
			if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
			char *a = join(from, e->d_name), *b = join(to, e->d_name);
			rc |= copy(a, b, true);
			free(a), free(b);
		}
		closedir(d);
		return rc;
	}
	struct stat t;
	if (stat(to, &t) == 0 && t.st_ino == s.st_ino && t.st_dev == s.st_dev) {
		eprintf("%s: %s and %s are the same file\n", me, from, to);
		return 1;
	}
	int in = open(from, O_RDONLY, 0), out;
	if (in < 0) return FAIL(from);
	if ((out = open(to, O_WRONLY | O_CREAT | O_TRUNC, s.st_mode & 0777)) < 0 || copy_fd(in, out)) FAIL(to);
	close(in);
	if (out >= 0) close(out);
	return rc;
}
static int
do_cp(int ac, char **av)		/* and mv, and ln */
{
	int rc = 0, kind = me[0] == 'c' ? 0 : me[0] == 'm' ? 1 : 2;
	unsigned o = options(&ac, &av, kind == 0 ? "rR" : kind == 1 ? "f" : "sf");
	if (ac < 3) { eprintf("usage: %s from... to\n", me); return 2; }
	const char *to = av[ac - 1];
	const bool into = isdir(to);
	if (ac > 3 && !into) { errno = ENOTDIR; return FAIL(to); }
	for (int i = 1; i < ac - 1; i++) {
		char *d = into ? join(to, base(av[i])) : strdup(to);
		if (kind == 0) rc |= copy(av[i], d, o);
		else if (kind == 1) { if (rename(av[i], d) < 0) FAIL(av[i]); }
		else {
			if (o & 2) unlink(d);
			if ((o & 1 ? symlink(av[i], d) : link(av[i], d)) < 0) FAIL(d);
		}
		free(d);
	}
	return rc;
}

static int
do_touch(int ac, char **av)
{
	int rc = 0;
	for (int i = 1; i < ac; i++) {
		int fd = open(av[i], O_WRONLY | O_CREAT, 0644);
		if (fd < 0 || utimes(av[i], NULL) < 0) FAIL(av[i]);
		if (fd >= 0) close(fd);
	}
	return rc;
}
static int do_chmod(int ac, char **av) { int rc = 0; for (int i = 2; i < ac; i++) if (chmod(av[i], (int)strtol(av[1], NULL, 8)) < 0) FAIL(av[i]); return rc; }
static int
do_chown(int ac, char **av)
{
	int rc = 0;
	char *g = NULL;
	long u = ac > 1 ? strtol(av[1], &g, 10) : 0;
	for (int i = 2; i < ac; i++) if (chown(av[i], (int)u, *g == ':' ? atoi(g + 1) : -1) < 0) FAIL(av[i]);
	return rc;
}

static int
do_wc(int ac, char **av)
{
	int rc = 0;
	for (int i = 1; i < (ac < 2 ? 2 : ac); i++) {
		int fd = ac < 2 ? 0 : open(av[i], O_RDONLY, 0);
		static char b[65536];
		long l = 0, w = 0, c = 0;
		bool in = false;
		ssize_t n;
		if (fd < 0) { FAIL(av[i]); continue; }
		while ((n = read(fd, b, sizeof(b))) > 0) {
			c += n;
			for (ssize_t k = 0; k < n; k++) {
				bool sp = b[k] == ' ' || b[k] == '\n' || b[k] == '\t';
				l += b[k] == '\n';
				w += !sp && !in;
				in = !sp;
			}
		}
		if (fd) close(fd);
		printf("%7ld %7ld %7ld %s\n", l, w, c, ac < 2 ? "" : av[i]);
	}
	return rc;
}
static int
do_grep(int ac, char **av)		/* fixed strings only */
{
	static char l[65536];
	int rc = 1;
	unsigned o = options(&ac, &av, "vn");
	if (ac < 2) { eprintf("usage: grep [-vn] text [file...]\n"); return 2; }
	for (int i = 2; i < (ac < 3 ? 3 : ac); i++) {
		int fd = ac < 3 ? 0 : open(av[i], O_RDONLY, 0), n = 0;
		if (fd < 0) { fail(me, av[i]); return 2; }
		while (getline(fd, l, sizeof(l)) >= 0) {
			n++;
			if (!strstr(l, av[1]) == !(o & 1)) continue;
			rc = 0;
			if (ac > 3) printf("%s:", av[i]);
			if (o & 2) printf("%d:", n);
			printf("%s\n", l);
		}
		if (fd) close(fd);
	}
	return rc;
}
static int
do_head(int ac, char **av)
{
	static char l[65536];
	int n = 10, rc = 0;
	if (ac > 2 && !strcmp(av[1], "-n")) n = atoi(av[2]), ac -= 2, av += 2;
	int fd = ac < 2 ? 0 : open(av[1], O_RDONLY, 0);
	if (fd < 0) return FAIL(av[1]);
	while (n-- > 0 && getline(fd, l, sizeof(l)) >= 0) printf("%s\n", l);
	return rc;
}
static int
do_hexdump(int ac, char **av)
{
	int rc = 0, fd = ac < 2 ? 0 : open(av[1], O_RDONLY, 0);
	uint8_t b[16];
	ssize_t n;
	long off = 0;
	if (fd < 0) return FAIL(av[1]);
	for (; (n = read(fd, b, 16)) > 0; off += n) {
		printf("%08lx ", off);
		for (int i = 0; i < 16; i++) i < n ? printf(" %02x", b[i]) : printf("   ");
		printf("  ");
		for (int i = 0; i < n; i++) printf("%c", b[i] >= 32 && b[i] < 127 ? b[i] : '.');
		printf("\n");
	}
	return rc;
}

static int
do_stat(int ac, char **av)
{
	int rc = 0;
	for (int i = 1; i < ac; i++) {
		struct stat s;
		char a[32], m[32], c[32];
		if (lstat(av[i], &s) < 0) { FAIL(av[i]); continue; }
		date_str(s.st_atim.tv_sec, a, 32), date_str(s.st_mtim.tv_sec, m, 32), date_str(s.st_ctim.tv_sec, c, 32);
		printf("%s: inode %lu mode %o links %u owner %u:%u size %ld blocks %ld\n  access %s  modify %s  change %s\n",
		    av[i], (unsigned long)s.st_ino, s.st_mode, s.st_nlink, s.st_uid, s.st_gid,
		    (long)s.st_size, (long)s.st_blocks, a, m, c);
	}
	return rc;
}

static int
do_mount(int ac, char **av)		/* and df */
{
	struct statfs f[16];
	int rc = 0;
	if (me[0] == 'm' && ac > 1) {
		int flags = 0;
		if (!strcmp(av[1], "-r")) flags = MNT_RDONLY, ac--, av++;
		struct { const char *fspec; } args = { av[1] };
		if (ac != 3) { eprintf("usage: mount [-r] device directory\n"); return 2; }
		return mount("ext4", av[2], flags, &args) < 0 ? FAIL(av[1]) : 0;
	}
	int n = getfsstat(f, sizeof(f), 1);
	if (me[0] == 'd') printf("%-16s %10s %10s %10s %10s  %s\n", "Filesystem", "1K-blocks", "Used", "Free", "Inodes free", "Mounted on");
	for (int i = 0; i < n; i++) {
		unsigned long k = f[i].f_bsize;
		if (me[0] == 'd') printf("%-16s %10lu %10lu %10lu %10lu   %s\n", f[i].f_mntfromname, f[i].f_blocks * k / 1024,
		    (f[i].f_blocks - f[i].f_bfree) * k / 1024, f[i].f_bavail * k / 1024, (unsigned long)f[i].f_ffree, f[i].f_mntonname);
		else printf("%s on %s (%s, %s)\n", f[i].f_mntfromname, f[i].f_mntonname, f[i].f_fstypename,
		    f[i].f_flags & MNT_RDONLY ? "read-only" : "read-write");
	}
	return rc;
}
static int do_umount(int ac, char **av) { int rc = 0; for (int i = 1; i < ac; i++) if (unmount(av[i], 0) < 0) FAIL(av[i]); return rc; }

static void
get(const char *n, char *b, size_t len)
{
	size_t l = len - 1;
	if (sysctlbyname(n, strlen(n), b, &l) < 0) strcpy(b, "?");
	else b[l] = 0;
}
static int
do_uname(int ac, char **av)
{
	static const char *const names[] = { "kern.ostype", "kern.hostname", "kern.osrelease", "kern.version", "hw.machine" };
	unsigned o = options(&ac, &av, "snrvma");
	int n = 0;
	char b[512];
	if (!o) o = 1;
	if (o & 32) o = 31;
	for (int i = 0; i < 5; i++) if (o & (1u << i)) get(names[i], b, sizeof(b)), printf("%s%s", n++ ? " " : "", b);
	printf("\n");
	return 0;
}
static int
do_sysctl(int ac, char **av)
{
	int rc = 0;
	for (int i = 1; i < ac; i++) {
		char b[1024];
		size_t n = sizeof(b) - 1;
		if (sysctlbyname(av[i], strlen(av[i]), b, &n) < 0) { FAIL(av[i]); continue; }
		b[n] = 0;
		bool text = n > 1 && b[n - 1] == 0;
		for (size_t k = 0; k + 1 < n; k++) if ((uint8_t)b[k] < 9) text = false;
		if (text) printf("%s: %s\n", av[i], b);
		else if (n == 4) printf("%s: %d\n", av[i], *(int *)b);
		else if (n == 8) printf("%s: %ld\n", av[i], *(long *)b);
		else printf("%s: %ld bytes\n", av[i], (long)n);
	}
	return rc;
}
static int
do_ps(int ac, char **av)
{
	/* proc_info(PROC_INFO_CALL_LISTPIDS, PROC_ALL_PIDS), then PROC_PIDTBSDINFO */
	static int pids[1024];
	(void)ac, (void)av;
	long n = SC6(336, 1, 1, 0, 0, pids, sizeof(pids));
	if (n < 0) return fail(me, "proc_info");
	printf("  PID  PPID   UID COMMAND\n");
	for (long i = n / 4 - 1; i >= 0; i--) {
		struct { uint32_t flags, status, xstatus, pid, ppid, uid, gid, x[5]; char comm[16], name[32]; uint32_t y[12]; } bi;
		memset(&bi, 0, sizeof(bi));
		if (SC6(336, 2, pids[i], 3, 0, &bi, 136) <= 0) continue;
		printf("%5d %5u %5u %s\n", pids[i], bi.ppid, bi.uid, bi.comm);
	}
	return 0;
}
static int
do_date(int ac, char **av)
{
	struct timeval t;
	char b[32];
	(void)ac, (void)av;
	gettimeofday(&t);
	date_str(t.tv_sec, b, 32);
	printf("%s UTC\n", b);
	return 0;
}
static int
do_uptime(int ac, char **av)
{
	struct timeval now, boot;
	size_t n = sizeof(boot);
	(void)ac, (void)av;
	if (sysctlbyname("kern.boottime", 13, &boot, &n) < 0) return fail(me, "kern.boottime");
	gettimeofday(&now);
	printf("up %ld seconds\n", (long)(now.tv_sec - boot.tv_sec));
	return 0;
}
static int
do_kill(int ac, char **av)
{
	int sig = SIGTERM, rc = 0;
	if (ac > 1 && av[1][0] == '-') sig = atoi(av[1] + 1), ac--, av++;
	for (int i = 1; i < ac; i++) if (kill(atoi(av[i]), sig) < 0) FAIL(av[i]);
	return rc;
}
static int do_env(int ac, char **av) { (void)ac, (void)av; for (char **e = environ; *e; e++) printf("%s\n", *e); return 0; }
static int do_sync(int ac, char **av) { (void)ac, (void)av; sync(); return 0; }
static int do_sleep(int ac, char **av) { sleep_ms(ac > 1 ? atoi(av[1]) * 1000 : 0); return 0; }
static int do_true(int ac, char **av) { (void)ac, (void)av; return 0; }
static int do_false(int ac, char **av) { (void)ac, (void)av; return 1; }
static int do_id(int ac, char **av) { (void)ac, (void)av; printf("uid=%d\n", getuid()); return 0; }
static int
do_dmesg(int ac, char **av)
{
	static char b[1 << 20];
	(void)ac, (void)av;
	long n = SC6(336, 4, 0, 0, 0, b, sizeof(b));
	if (n < 0) return fail(me, "proc_info");
	flush();
	write(1, b, n);
	return 0;
}
static int
do_test(int ac, char **av)
{
	struct stat s;
	if (me[0] == '[') ac--;
	if (ac == 3) {
		int r = stat(av[2], &s);
		switch (av[1][1]) {
		case 'e': return r != 0;
		case 'f': return r || !S_ISREG(s.st_mode);
		case 'd': return r || !S_ISDIR(s.st_mode);
		case 's': return r || !s.st_size;
		case 'L': return lstat(av[2], &s) || !S_ISLNK(s.st_mode);
		case 'n': return !av[2][0];
		case 'z': return av[2][0] != 0;
		}
	} else if (ac == 4) {
		if (!strcmp(av[2], "=")) return strcmp(av[1], av[3]) != 0;
		if (!strcmp(av[2], "!=")) return strcmp(av[1], av[3]) == 0;
		long a = atoi(av[1]), b = atoi(av[3]);
		if (!strcmp(av[2], "-eq")) return a != b;
		if (!strcmp(av[2], "-ne")) return a == b;
		if (!strcmp(av[2], "-lt")) return a >= b;
		if (!strcmp(av[2], "-gt")) return a <= b;
	} else if (ac == 2) {
		return !av[1][0];
	}
	eprintf("test: bad expression\n");
	return 2;
}
static int
do_halt(int ac, char **av)		/* and reboot */
{
	(void)ac, (void)av;
	/* The kernel stops everyone else, writes the volumes and unmounts them. */
	sync();
	reboot(me[0] == 'h' ? RB_HALT : RB_AUTOBOOT);
	return fail(me, "reboot");
}

static int
do_sw_vers(int ac, char **av)
{
	(void)ac, (void)av;
	int fd = open("/System/Library/CoreServices/SystemVersion.plist", O_RDONLY, 0), n;
	char b[256], key[64] = "";
	if (fd < 0) return fail(me, "SystemVersion.plist");
	while ((n = getline(fd, b, sizeof(b))) >= 0) {
		char *s = strchr(b, '>'), *e = s ? strchr(s, '<') : NULL;
		if (!e) continue;
		*e = 0;
		if (strstr(b, "<key")) snprintf(key, sizeof(key), "%s", s + 1);
		else if (strstr(b, "<string") && key[0]) printf("%s:\t%s\n", key, s + 1), key[0] = 0;
	}
	close(fd);
	return 0;
}

static const struct { const char *name; int (*fn)(int, char **); } table[] = {
	{ "[", do_test }, { "cat", do_cat }, { "chmod", do_chmod }, { "chown", do_chown }, { "cp", do_cp },
	{ "date", do_date }, { "df", do_mount }, { "dmesg", do_dmesg }, { "echo", do_echo }, { "env", do_env },
	{ "false", do_false }, { "grep", do_grep }, { "halt", do_halt }, { "head", do_head },
	{ "hexdump", do_hexdump }, { "id", do_id }, { "kill", do_kill }, { "ln", do_cp }, { "ls", do_ls },
	{ "mkdir", do_mkdir }, { "mount", do_mount }, { "mv", do_cp }, { "ps", do_ps }, { "reboot", do_halt },
	{ "rm", do_rm }, { "rmdir", do_rmdir }, { "sleep", do_sleep }, { "stat", do_stat }, { "sw_vers", do_sw_vers }, { "sync", do_sync },
	{ "sysctl", do_sysctl }, { "test", do_test }, { "touch", do_touch }, { "true", do_true },
	{ "umount", do_umount }, { "uname", do_uname }, { "uptime", do_uptime }, { "wc", do_wc },
};

int
main(int ac, char **av)
{
	me = base(av[0]);
	for (int again = 0; again < 2; again++) {
		for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++)
			if (!strcmp(me, table[i].name)) return table[i].fn(ac, av);
		if (ac < 2) break;
		ac--, av++, me = av[0];         /* mochibox ls ... */
	}
	for (size_t i = 0; i < sizeof(table) / sizeof(table[0]); i++) printf("%s\n", table[i].name);
	return 1;
}
