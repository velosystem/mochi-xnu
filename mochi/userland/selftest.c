/*
 * Mochi: checks the running system, above all the ext4 driver. Prints one line
 * for each test. What it leaves in /var/selftest is checked again from outside
 * by mochi/test.py, with e2fsprogs.
 */
#include "mochi.h"

static int failures;
static bool bad;
#define CHECK(x) do { if (!(x)) { \
	eprintf("    line %d: %s (errno %d)\n", __LINE__, #x, errno); bad = true; } } while (0)
#define NEED(x) do { if (!(x)) { \
	eprintf("    line %d: %s (errno %d)\n", __LINE__, #x, errno); bad = true; return; } } while (0)
#define ERR(x, e) (errno = 0, (x) == -1 && errno == (e))

#define T "/private/var/selftest"      /* /var is a link */
static uint32_t seed = 12345;
static uint32_t rnd(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static void fill(uint8_t *b, size_t n, uint32_t s) { for (size_t i = 0; i < n; i++) b[i] = (uint8_t)((i + s) * 2654435761u >> 24); }
static bool same(const uint8_t *b, size_t n, uint32_t s) { for (size_t i = 0; i < n; i++) if (b[i] != (uint8_t)((i + s) * 2654435761u >> 24)) return false; return true; }
static bool zeros(const uint8_t *b, size_t n) { while (n--) if (*b++) return false; return true; }
static long size_of(const char *p) { struct stat s; return stat(p, &s) ? -1 : (long)s.st_size; }
static int
run(char *const *a)
{
	int st = -1;
	flush();
	pid_t p = fork();
	if (p == 0) execvp(a[0], a), _exit(127);
	while (wait4(p, &st, 0, 0) < 0 && errno == EINTR) {}
	return WIFEXITED(st) ? WEXITSTATUS(st) : 1000 + WTERMSIG(st);
}
static int sh(const char *c) { char *a[] = { "sh", "-c", (char *)c, NULL }; return run(a); }

static uint8_t *A, *B;
#define BIG (3 << 20)

static void
t_write_read(void)
{
	int fd = open(T "/big", O_RDWR | O_CREAT | O_TRUNC, 0644);
	NEED(fd >= 0);
	fill(A, BIG, 7);
	/* Unaligned pieces, so that most writes start inside a block. */
	for (size_t o = 0; o < BIG; ) {
		size_t n = 1 + rnd() % 70000;
		if (n > BIG - o) n = BIG - o;
		NEED(write(fd, A + o, n) == (ssize_t)n);
		o += n;
	}
	CHECK(size_of(T "/big") == BIG);
	CHECK(pread(fd, B, BIG, 0) == BIG && same(B, BIG, 7));
	CHECK(fsync(fd) == 0);
	CHECK(pread(fd, B, 100, BIG - 10) == 10);
	CHECK(pread(fd, B, 100, BIG) == 0);
	close(fd);
}

static void
t_random_io(void)
{
	/* The same random operations on the file and on a copy in memory. */
	int fd = open(T "/random", O_RDWR | O_CREAT | O_TRUNC, 0644);
	size_t size = 0, max = 1 << 20;
	NEED(fd >= 0);
	memset(A, 0, max);
	for (int i = 0; i < 1500 && !bad; i++) {
		size_t off = rnd() % (max - 20000), n = rnd() % 20000;
		switch (rnd() % 8) {
		case 0:                         /* shrink or grow */
			off = rnd() % 4 ? size - (size ? rnd() % size / 4 : 0) : off;
			CHECK(ftruncate(fd, off) == 0);
			if (off < size) memset(A + off, 0, size - off);
			size = off;
			break;
		case 1: case 2: case 3:
			fill(A + off, n, i * 31);
			CHECK(pwrite(fd, A + off, n, off) == (ssize_t)n);
			if (n && off + n > size) size = off + n;
			break;
		case 4:
			if (rnd() % 8 == 0) CHECK(fsync(fd) == 0);
			break;
		default: {
			ssize_t want = off >= size ? 0 : off + n > size ? size - off : n;
			CHECK(pread(fd, B, n, off) == want);
			CHECK(memcmp(A + off, B, want) == 0);
		}
		}
	}
	CHECK(size_of(T "/random") == (long)size);
	CHECK(pread(fd, B, max, 0) == (ssize_t)size && memcmp(A, B, size) == 0);
	close(fd);
}

static void
t_sparse(void)
{
	int fd = open(T "/sparse", O_RDWR | O_CREAT | O_TRUNC, 0644);
	struct stat s;
	NEED(fd >= 0);
	CHECK(pwrite(fd, "end", 3, 5000000000) == 3);
	CHECK(pwrite(fd, "mid", 3, 1000000) == 3);
	CHECK(fstat(fd, &s) == 0 && s.st_size == 5000000003 && s.st_blocks < 100);
	CHECK(pread(fd, B, 4096, 4000000000) == 4096 && zeros(B, 4096));
	CHECK(pread(fd, B, 5000, 998000) == 5000 && zeros(B, 2000) && !memcmp(B + 2000, "mid", 3) && zeros(B + 2003, 2997));
	CHECK(pread(fd, B, 100, 5000000000) == 3 && !memcmp(B, "end", 3));
	close(fd);
}

static void
t_truncate(void)
{
	int fd = open(T "/trunc", O_RDWR | O_CREAT | O_TRUNC, 0644);
	NEED(fd >= 0);
	memset(A, 'x', 100000);
	CHECK(write(fd, A, 100000) == 100000 && fsync(fd) == 0);
	CHECK(ftruncate(fd, 5001) == 0 && ftruncate(fd, 90000) == 0);
	CHECK(pread(fd, B, 100000, 0) == 90000);
	CHECK(!memcmp(A, B, 5001) && zeros(B + 5001, 90000 - 5001));
	CHECK(ftruncate(fd, 0) == 0 && lseek(fd, 0, SEEK_END) == 0);
	struct stat s;
	CHECK(fstat(fd, &s) == 0 && s.st_blocks == 0);
	close(fd);
	fd = open(T "/append", O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0644);
	for (int i = 0; i < 100; i++) CHECK(write(fd, "0123456789", 10) == 10);
	close(fd);
	CHECK(size_of(T "/append") == 1000);
}

static void
t_fragments(void)
{
	/* Two files that take blocks in turn, so that no extents can merge. */
	enum { N = 1200 };
	struct statfs f;
	NEED(statfs(T, &f) == 0);
	uint32_t bs = f.f_bsize;
	int a = open(T "/frag-a", O_RDWR | O_CREAT | O_TRUNC, 0644), b = open(T "/frag-b", O_RDWR | O_CREAT | O_TRUNC, 0644);
	NEED(a >= 0 && b >= 0);
	/* Every other block, some from the end, and then the gaps. */
	for (int pass = 0; pass < 2; pass++) {
		for (int i = 0; i < N; i++) {
			int l = 2 * (i % 3 ? i : N - 1 - i) + pass;
			fill(A, bs, l);
			CHECK(pwrite(a, A, bs, (off_t)l * bs) == bs);
			CHECK(pwrite(b, A, bs, (off_t)l * bs) == bs);
		}
	}
	/* i%3==0 entries are written as N-1-i; fill what that left out. */
	for (int l = 0; l < 2 * N; l++) {
		CHECK(pread(a, B, bs, (off_t)l * bs) == bs);
		if (zeros(B, bs)) {
			fill(A, bs, l);
			CHECK(pwrite(a, A, bs, (off_t)l * bs) == bs);
			CHECK(pwrite(b, A, bs, (off_t)l * bs) == bs);
		}
	}
	CHECK(fsync(a) == 0 && fsync(b) == 0);
	for (int l = 0; l < 2 * N && !bad; l++) {
		CHECK(pread(a, B, bs, (off_t)l * bs) == bs && same(B, bs, l));
		CHECK(pread(b, B, bs, (off_t)l * bs) == bs && same(B, bs, l));
	}
	/* Cut one in the middle of its tree, and free the other. */
	CHECK(ftruncate(a, (off_t)N * bs + 17) == 0);
	CHECK(pread(a, B, bs, (off_t)(N - 1) * bs) == bs && same(B, bs, N - 1));
	close(a), close(b);
	CHECK(unlink(T "/frag-b") == 0);
}

static void
t_mmap(void)
{
	size_t n = 300000;
	int fd = open(T "/mapped", O_RDWR | O_CREAT | O_TRUNC, 0644);
	NEED(fd >= 0);
	fill(A, n, 1);
	CHECK(write(fd, A, n) == (ssize_t)n);
	uint8_t *p = mmap(0, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	NEED(p != MAP_FAILED);
	CHECK(same(p, n, 1));
	fill(p + 1000, 200000, 99);
	CHECK(pread(fd, B, n, 0) == (ssize_t)n);
	CHECK(same(B, 1000, 1) && same(B + 1000, 200000, 99) && same(B + 201000, n - 201000, 201001));
	CHECK(msync(p, n, MS_SYNC) == 0);
	CHECK(munmap(p, n) == 0);
	/* Stores into a hole have to allocate blocks at page-out. */
	CHECK(ftruncate(fd, 0) == 0 && ftruncate(fd, n) == 0);
	p = mmap(0, n, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	NEED(p != MAP_FAILED);
	CHECK(zeros(p, n));
	fill(p, n, 5);
	CHECK(msync(p, n, MS_SYNC) == 0 && munmap(p, n) == 0);
	CHECK(pread(fd, B, n, 0) == (ssize_t)n && same(B, n, 5));
	close(fd);
}

static void
t_names(void)
{
	enum { N = 1500 };
	char p[400], q[400];
	NEED(mkdir(T "/many", 0755) == 0);
	for (int i = 0; i < N; i++) {
		snprintf(p, sizeof(p), T "/many/file-with-a-longer-name-%d", i);
		int fd = open(p, O_WRONLY | O_CREAT | O_EXCL, 0600);
		NEED(fd >= 0);
		close(fd);
	}
	static bool seen[N];
	int n = 0;
	struct dirent *e;
	DIR *d = opendir(T "/many");
	NEED(d);
	while ((e = readdir(d))) {
		if (e->d_name[0] == '.') continue;
		int i = atoi(strrchr(e->d_name, '-') + 1);
		CHECK(i < N && !seen[i] && e->d_type == 8);
		seen[i] = true, n++;
	}
	closedir(d);
	CHECK(n == N);
	CHECK(ERR(rmdir(T "/many"), ENOTEMPTY));
	for (int i = 0; i < N; i++) {
		if (i % 10 == 3) continue;
		snprintf(p, sizeof(p), T "/many/file-with-a-longer-name-%d", i);
		CHECK(unlink(p) == 0);
	}
	/* A 255-byte name fits; one more does not. */
	strcpy(p, T "/many/");
	size_t l = strlen(p);
	memset(p + l, 'n', 256), p[l + 255] = 0;
	int fd = open(p, O_WRONLY | O_CREAT, 0600);
	CHECK(fd >= 0 && close(fd) == 0);
	strcpy(q, p), strcat(q, "n");
	CHECK(ERR(open(q, O_WRONLY | O_CREAT, 0600), ENAMETOOLONG));
	CHECK(ERR(open(T "/many/none", O_RDONLY, 0), ENOENT));
	CHECK(ERR(open(p, O_WRONLY | O_CREAT | O_EXCL, 0600), EEXIST));
	/* Names are case-sensitive. */
	CHECK(mkdir(T "/many/A", 0755) == 0 && mkdir(T "/many/a", 0755) == 0);
}

static void
t_links(void)
{
	struct stat a, b;
	char l[1100];
	int fd = open(T "/one", O_RDWR | O_CREAT, 0640);
	CHECK(write(fd, "one", 3) == 3 && close(fd) == 0);
	CHECK(link(T "/one", T "/two") == 0);
	CHECK(stat(T "/one", &a) == 0 && stat(T "/two", &b) == 0 && a.st_ino == b.st_ino && a.st_nlink == 2);
	CHECK(unlink(T "/one") == 0 && size_of(T "/two") == 3);
	CHECK(stat(T "/two", &a) == 0 && a.st_nlink == 1);
	CHECK(symlink("two", T "/short") == 0 && size_of(T "/short") == 3);
	CHECK(readlink(T "/short", l, sizeof(l)) == 3 && !memcmp(l, "two", 3));
	/* Longer than 59 bytes: not kept in the inode. */
	memset(l, 0, sizeof(l));
	for (int i = 0; i < 100; i++) strcat(l, "./");
	strcat(l, "two");
	CHECK(symlink(l, T "/long") == 0 && size_of(T "/long") == 3);
	CHECK(readlink(T "/long", (char *)B, 1000) == 203 && !memcmp(B, l, 203));
	CHECK(symlink("loop", T "/loop") == 0 && ERR(open(T "/loop", O_RDONLY, 0), 62));
	CHECK(unlink(T "/loop") == 0);
}

static void
t_rename(void)
{
	struct stat s;
	CHECK(mkdir(T "/d1", 0755) == 0 && mkdir(T "/d2", 0755) == 0 && mkdir(T "/d1/sub", 0755) == 0);
	CHECK(close(open(T "/d1/f", O_CREAT | O_WRONLY, 0644)) == 0);
	CHECK(rename(T "/d1/f", T "/d2/g") == 0 && size_of(T "/d2/g") == 0 && size_of(T "/d1/f") == -1);
	CHECK(rename(T "/d1/sub", T "/d2/sub") == 0);
	CHECK(stat(T "/d1", &s) == 0 && s.st_nlink == 2);
	CHECK(stat(T "/d2", &s) == 0 && s.st_nlink == 3);
	uint64_t ino = s.st_ino;
	CHECK(stat(T "/d2/sub/..", &s) == 0 && s.st_ino == ino);
	CHECK(ERR(rename(T "/d2", T "/d2/sub/x"), EINVAL));
	CHECK(ERR(rename(T "/d1", T "/d2"), ENOTEMPTY));
	CHECK(ERR(rename(T "/d2/g", T "/d1"), EISDIR));
	CHECK(ERR(rename(T "/d1", T "/d2/g"), ENOTDIR));
	/* Replacing an open file: its contents live until it is closed. */
	int fd = open(T "/old", O_RDWR | O_CREAT, 0644);
	CHECK(write(fd, "old", 3) == 3);
	int f2 = open(T "/new", O_RDWR | O_CREAT, 0644);
	CHECK(write(f2, "newer", 5) == 5 && close(f2) == 0);
	CHECK(rename(T "/new", T "/old") == 0 && size_of(T "/old") == 5);
	CHECK(pread(fd, B, 10, 0) == 3 && !memcmp(B, "old", 3));
	CHECK(fstat(fd, &s) == 0 && s.st_nlink == 0 && close(fd) == 0);
	CHECK(rename(T "/d1", T "/d3") == 0 && rmdir(T "/d3") == 0);
	/* A directory over an empty one. */
	CHECK(mkdir(T "/d4", 0755) == 0 && rename(T "/d2", T "/d4") == 0 && size_of(T "/d4/g") == 0);
}

static void
t_unlinked(void)
{
	struct statfs f, g;
	sync();
	CHECK(statfs(T, &f) == 0);
	int fd = open(T "/gone", O_RDWR | O_CREAT, 0644);
	NEED(fd >= 0);
	fill(A, 1 << 20, 3);
	CHECK(write(fd, A, 1 << 20) == 1 << 20);
	CHECK(unlink(T "/gone") == 0 && ERR(open(T "/gone", O_RDONLY, 0), ENOENT));
	CHECK(pread(fd, B, 1 << 20, 0) == 1 << 20 && same(B, 1 << 20, 3));
	CHECK(close(fd) == 0);
	for (int i = 0; i < 50; i++) {          /* the inode is freed soon after */
		CHECK(statfs(T, &g) == 0);
		if (g.f_bfree >= f.f_bfree && g.f_ffree == f.f_ffree) return;
		sleep_ms(100);
	}
	eprintf("    free before %lu, after %lu\n", (unsigned long)f.f_bfree, (unsigned long)g.f_bfree);
	bad = true;
}

static void
t_attributes(void)
{
	struct stat s;
	struct timeval tv[2] = { { 1000000000, 0, 0 }, { 1234567890, 500000, 0 } }, now;
	CHECK(chmod(T "/two", 04751) == 0 && chown(T "/two", 70000, 80000) == 0);
	CHECK(chmod(T "/two", 04751) == 0 && utimes(T "/two", tv) == 0);
	CHECK(stat(T "/two", &s) == 0 && s.st_uid == 70000 && s.st_gid == 80000 && (s.st_mode & 07777) == 04751);
	CHECK(s.st_atim.tv_sec == 1000000000 && s.st_mtim.tv_sec == 1234567890);
	CHECK(s.st_mtim.tv_nsec == (boot_arg("small-inodes") ? 0 : 500000000));    /* no room in 128 bytes */
	CHECK(gettimeofday(&now) == 0 && s.st_ctim.tv_sec <= now.tv_sec && s.st_ctim.tv_sec > now.tv_sec - 600);
	pid_t p = fork();
	if (p == 0) {                           /* permissions hold for others */
		SC1(181, 5), SC1(23, 5);        /* setgid, setuid */
		int bads = 0;
		bads += !ERR(open(T "/big", O_WRONLY, 0), 13);
		bads += !ERR(unlink(T "/big"), 13);
		bads += open(T "/big", O_RDONLY, 0) < 0;
		_exit(bads);
	}
	int st = -1;
	CHECK(wait4(p, &st, 0, 0) == p && st == 0);
}

static volatile int got;
static void on_sig(int s) { got = s; }
static void
t_processes(void)
{
	int fd[2], st;
	char b[32];
	NEED(pipe(fd) == 0);
	pid_t p = fork();
	if (p == 0) { write(fd[1], "hello", 5); _exit(42); }
	CHECK(read(fd[0], b, 32) == 5 && !memcmp(b, "hello", 5));
	CHECK(wait4(p, &st, 0, 0) == p && WIFEXITED(st) && WEXITSTATUS(st) == 42);
	close(fd[0]), close(fd[1]);
	signal(SIGUSR1, on_sig);
	CHECK(kill(getpid(), SIGUSR1) == 0 && got == SIGUSR1);
	if ((p = fork()) == 0) *(volatile int *)8 = 1, _exit(0);
	CHECK(wait4(p, &st, 0, 0) == p && WTERMSIG(st) == SIGSEGV);
	/* Copy on write */
	A[0] = 1;
	if ((p = fork()) == 0) { A[0] = 2; _exit(A[0]); }
	CHECK(wait4(p, &st, 0, 0) == p && WEXITSTATUS(st) == 2 && A[0] == 1);
	for (int i = 0; i < 60 && !bad; i++) { char *a[] = { "true", NULL }; CHECK(run(a) == 0); }
}

static volatile int counter;
static void count(void *n) { for (int i = 0; i < 100000; i++) __sync_fetch_and_add(&counter, (int)(long)n); __sync_fetch_and_add(&counter, 1 << 24); }
static void
t_threads(void)
{
	for (int i = 0; i < 4; i++) CHECK(thread_run(count, (void *)1) == 0);
	for (int i = 0; i < 300 && counter >> 24 < 4; i++) sleep_ms(50);
	CHECK(counter == (4 << 24) + 400000);
}

static void
t_shell(void)
{
	CHECK(sh("cd " T "; echo a b > s1; echo c >> s1; cat s1 | wc > s2; test -s s2 && cp s1 s3") == 0);
	CHECK(size_of(T "/s1") == 6 && size_of(T "/s3") == 6);
	CHECK(sh("cd " T "; mkdir -p x/y/z && cp -r x x2 && rm -r x && test -d x2/y/z") == 0);
	CHECK(sh("cd " T "; echo s* > s4; X='q r'; export V=\"1 2\"; echo \"$V\" $? >> s4") == 0);
	int fd = open(T "/s4", O_RDONLY, 0);
	ssize_t n = read(fd, B, 100);
	close(fd);
	CHECK(n == 28 && !memcmp(B, "s1 s2 s3 short sparse\n1 2 0\n", 28));
	CHECK(sh("cd /; pwd | grep / > /dev/null") == 0 && sh("false || exit 7") == 7 && sh("nosuch 2> /dev/null") == 127);
}

static void
t_getcwd(void)
{
	char b[1024];
	CHECK(mkdir(T "/cwd", 0755) == 0 && chdir(T "/cwd") == 0);
	CHECK(getcwd(b, sizeof(b)) && !strcmp(b, T "/cwd"));
	CHECK(rmdir(T "/cwd") == 0 && ERR(open("x", O_CREAT | O_WRONLY, 0644), ENOENT));
	CHECK(chdir("/") == 0);
}

static void
t_parallel(void)
{
	/* Four processes that change one directory at the same time. */
	int st;
	NEED(mkdir(T "/par", 0755) == 0);
	for (int w = 0; w < 4; w++) {
		if (fork()) continue;
		char p[100], q[100];
		uint8_t *b = malloc(9000), *c = malloc(9000);
		for (int i = 0; i < 100; i++) {
			snprintf(p, 100, T "/par/%d-%d", w, i), snprintf(q, 100, T "/par/r%d-%d", w, i);
			int fd = open(p, O_RDWR | O_CREAT | O_EXCL, 0644);
			fill(b, 9000, w * 1000 + i);
			if (fd < 0 || write(fd, b, 9000) != 9000 || rename(p, q) || pread(fd, c, 9000, 0) != 9000 ||
			    !same(c, 9000, w * 1000 + i)) _exit(1);
			close(fd);
			if (i % 2 && unlink(q)) _exit(2);
		}
		_exit(0);
	}
	for (int w = 0; w < 4; w++) CHECK(wait4(-1, &st, 0, 0) > 0 && st == 0);
	int n = 0;
	DIR *d = opendir(T "/par");
	while (readdir(d)) n++;
	closedir(d);
	CHECK(n == 4 * 50 + 2);
}

int
main(int ac, char **av)
{
	static const struct { const char *name; void (*fn)(void); } tests[] = {
		{ "processes", t_processes }, { "threads", t_threads }, { "write and read", t_write_read },
		{ "random I/O", t_random_io }, { "sparse files", t_sparse }, { "truncate and append", t_truncate },
		{ "fragmented files", t_fragments }, { "mapped files", t_mmap }, { "many names", t_names },
		{ "links", t_links }, { "rename", t_rename }, { "unlinked open file", t_unlinked },
		{ "attributes", t_attributes }, { "working directory", t_getcwd }, { "parallel changes", t_parallel },
		{ "shell", t_shell },
	};
	const int n = sizeof(tests) / sizeof(tests[0]);
	A = mmap(0, BIG, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
	B = mmap(0, BIG, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
	sh("rm -rf " T "; mkdir -p " T);
	int ran = 0;
	for (int i = 0; i < n; i++) {
		if (ac > 1 && !strstr(tests[i].name, av[1])) continue;
		bad = false;
		tests[i].fn();
		ran++;
		failures += bad;
		printf("selftest: %s %s\n", bad ? "FAIL" : "ok  ", tests[i].name);
		flush();
	}
	printf("selftest: %d of %d passed\n", ran - failures, ran);
	return failures != 0;
}
