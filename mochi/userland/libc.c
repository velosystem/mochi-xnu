/* Mochi: see mochi.h. */
#include "mochi.h"

char **environ;

void _start_c(int argc, char **argv, char **envp) __attribute__((used));
void
_start_c(int argc, char **argv, char **envp)
{
	environ = envp;
	exit(main(argc, argv));
}

/* ---- Strings ---- */

size_t strlen(const char *s) { size_t n = 0; while (s[n]) n++; return n; }
int
strcmp(const char *a, const char *b)
{
	while (*a && *a == *b) a++, b++;
	return (uint8_t)*a - (uint8_t)*b;
}
int
strncmp(const char *a, const char *b, size_t n)
{
	for (; n; n--, a++, b++) {
		if (*a != *b) return (uint8_t)*a - (uint8_t)*b;
		if (!*a) break;
	}
	return 0;
}
char *strcpy(char *d, const char *s) { memcpy(d, s, strlen(s) + 1); return d; }
char *strcat(char *d, const char *s) { strcpy(d + strlen(d), s); return d; }
char *
strchr(const char *s, int c)
{
	for (;; s++) {
		if (*s == (char)c) return (char *)s;
		if (!*s) return NULL;
	}
}
char *
strrchr(const char *s, int c)
{
	const char *r = NULL;
	for (;; s++) {
		if (*s == (char)c) r = s;
		if (!*s) return (char *)r;
	}
}
char *
strstr(const char *s, const char *t)
{
	size_t n = strlen(t);
	for (;; s++) {
		if (strncmp(s, t, n) == 0) return (char *)s;
		if (!*s) return NULL;
	}
}
char *strdup(const char *s) { char *p = malloc(strlen(s) + 1); return strcpy(p, s); }

void *
memcpy(void *d, const void *s, size_t n)
{
	void *r = d;
	__asm__ volatile ("rep movsb" : "+D"(d), "+S"(s), "+c"(n) :: "memory");
	return r;
}
void *
memmove(void *d, const void *s, size_t n)
{
	uint8_t *a = d;
	const uint8_t *b = s;
	if (a <= b || a >= b + n) return memcpy(d, s, n);
	while (n--) a[n] = b[n];
	return d;
}
void *
memset(void *d, int c, size_t n)
{
	void *r = d;
	__asm__ volatile ("rep stosb" : "+D"(d), "+c"(n) : "a"(c) : "memory");
	return r;
}
int
memcmp(const void *a, const void *b, size_t n)
{
	const uint8_t *x = a, *y = b;
	for (; n; n--, x++, y++) if (*x != *y) return *x - *y;
	return 0;
}

long
strtol(const char *s, char **end, int base)
{
	unsigned long v = 0;
	bool neg = false;
	while (*s == ' ' || *s == '\t') s++;
	if (*s == '-' || *s == '+') neg = *s++ == '-';
	if ((base == 0 || base == 16) && s[0] == '0' && (s[1] | 32) == 'x') s += 2, base = 16;
	else if (base == 0) base = *s == '0' ? 8 : 10;
	for (;; s++) {
		int d = *s >= '0' && *s <= '9' ? *s - '0' :
		    (*s | 32) >= 'a' && (*s | 32) <= 'z' ? (*s | 32) - 'a' + 10 : 99;
		if (d >= base) break;
		v = v * base + d;
	}
	if (end) *end = (char *)s;
	return neg ? -(long)v : (long)v;
}

void
sort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *))
{
	char *b = base, t;
	for (size_t gap = n / 2; gap; gap /= 2) {
		for (size_t i = gap; i < n; i++) {
			for (size_t j = i; j >= gap && cmp(b + (j - gap) * size, b + j * size) > 0; j -= gap) {
				for (size_t k = 0; k < size; k++) {
					t = b[(j - gap) * size + k];
					b[(j - gap) * size + k] = b[j * size + k];
					b[j * size + k] = t;
				}
			}
		}
	}
}

/* ---- Memory: power-of-two free lists ---- */

static void *freelist[48];

void *
malloc(size_t n)
{
	int c = 5;
	while (((size_t)1 << c) < n + 16) c++;
	if (!freelist[c]) {
		size_t size = (size_t)1 << c, chunk = size < 65536 ? 65536 : size;
		char *p = mmap(0, chunk, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
		if (p == MAP_FAILED) {
			eprintf("out of memory\n");
			_exit(127);
		}
		for (size_t i = 0; i < chunk; i += size) {
			*(void **)(p + i) = freelist[c];
			freelist[c] = p + i;
		}
	}
	long *p = freelist[c];
	freelist[c] = *(void **)p;
	p[0] = c;
	return p + 2;
}
void
free(void *q)
{
	if (q) {
		long *p = (long *)q - 2, c = p[0];
		*(void **)p = freelist[c];
		freelist[c] = p;
	}
}

/* ---- Output ---- */

static char obuf[4096];
static size_t olen;

static void
write_all(int fd, const char *b, size_t n)
{
	while (n) {
		ssize_t w = write(fd, b, n);
		if (w < 0 && errno == EINTR) continue;
		if (w <= 0) return;
		b += w, n -= w;
	}
}
void flush(void) { write_all(1, obuf, olen); olen = 0; }
void exit(int code) { flush(); _exit(code); }

static void
out1(void *ctx, char c)
{
	(void)ctx;
	obuf[olen++] = c;
	if (olen == sizeof(obuf)) flush();
}
struct sbuf { char *b; size_t n, len; };
static void
outs(void *ctx, char c)
{
	struct sbuf *s = ctx;
	if (s->len + 1 < s->n) s->b[s->len] = c;
	s->len++;
}

static int
vfmt(void (*put)(void *, char), void *ctx, const char *f, va_list ap)
{
	int total = 0;
	for (; *f; f++) {
		if (*f != '%') { put(ctx, *f); total++; continue; }
		bool left = false, zero = false, lng = false, neg = false;
		int width = 0, prec = -1;
		char tmp[32], *s = tmp;
		size_t len;
		for (f++; *f == '-' || *f == '0'; f++) *f == '-' ? (left = true) : (zero = true);
		if (*f == '*') width = va_arg(ap, int), f++;
		else for (; *f >= '0' && *f <= '9'; f++) width = width * 10 + *f - '0';
		if (*f == '.') {
			f++, prec = 0;
			if (*f == '*') prec = va_arg(ap, int), f++;
			else for (; *f >= '0' && *f <= '9'; f++) prec = prec * 10 + *f - '0';
		}
		for (; *f == 'l' || *f == 'z'; f++) lng = true;
		if (*f == 's') {
			s = va_arg(ap, char *);
			if (!s) s = "(null)";
			for (len = 0; s[len] && (prec < 0 || (int)len < prec); len++) {}
			zero = false;
		} else if (*f == 'c') {
			tmp[0] = (char)va_arg(ap, int), len = 1;
		} else if (*f == '%') {
			tmp[0] = '%', len = 1;
		} else {
			unsigned base = *f == 'x' || *f == 'p' ? 16 : *f == 'o' ? 8 : 10;
			unsigned long v;
			if (*f == 'd' || *f == 'i') {
				long d = lng ? va_arg(ap, long) : va_arg(ap, int);
				neg = d < 0, v = neg ? -(unsigned long)d : (unsigned long)d;
			} else {
				v = lng || *f == 'p' ? va_arg(ap, unsigned long) : va_arg(ap, unsigned);
			}
			s = tmp + sizeof(tmp);
			do *--s = "0123456789abcdef"[v % base]; while (v /= base);
			if (neg) *--s = '-';
			len = tmp + sizeof(tmp) - s;
		}
		int pad = width > (int)len ? width - (int)len : 0;
		total += pad + len;
		if (neg && zero) put(ctx, '-'), s++, len--;
		if (!left) for (; pad; pad--) put(ctx, zero ? '0' : ' ');
		while (len--) put(ctx, *s++);
		for (; pad; pad--) put(ctx, ' ');
	}
	return total;
}

int
snprintf(char *b, size_t n, const char *f, ...)
{
	struct sbuf s = { b, n, 0 };
	va_list ap;
	va_start(ap, f);
	int r = vfmt(outs, &s, f, ap);
	va_end(ap);
	if (n) b[s.len < n ? s.len : n - 1] = 0;
	return r;
}
int
printf(const char *f, ...)
{
	va_list ap;
	va_start(ap, f);
	int r = vfmt(out1, NULL, f, ap);
	va_end(ap);
	return r;
}
int
eprintf(const char *f, ...)
{
	char b[1200];
	struct sbuf s = { b, sizeof(b), 0 };
	va_list ap;
	va_start(ap, f);
	int r = vfmt(outs, &s, f, ap);
	va_end(ap);
	flush();
	write_all(2, b, s.len < sizeof(b) ? s.len : sizeof(b) - 1);
	return r;
}

const char *
strerror(int e)
{
	static char b[32];
	switch (e) {
	case 1: return "Operation not permitted";
	case 2: return "No such file or directory";
	case 5: return "Input/output error";
	case 8: return "Exec format error";
	case 9: return "Bad file descriptor";
	case 13: return "Permission denied";
	case 16: return "Resource busy";
	case 17: return "File exists";
	case 20: return "Not a directory";
	case 21: return "Is a directory";
	case 22: return "Invalid argument";
	case 28: return "No space left on device";
	case 30: return "Read-only file system";
	case 45: return "Operation not supported";
	case 63: return "File name too long";
	case 66: return "Directory not empty";
	}
	snprintf(b, sizeof(b), "Error %d", e);
	return b;
}
int fail(const char *prog, const char *what) { eprintf("%s: %s: %s\n", prog, what, strerror(errno)); return 1; }

int
getline(int fd, char *buf, size_t n)
{
	size_t i = 0;
	for (;;) {
		char c;
		ssize_t r = read(fd, &c, 1);
		if (r < 0 && errno == EINTR) { buf[0] = 0; return 0; }
		if (r <= 0) { buf[i] = 0; return i ? (int)i : -1; }
		if (c == '\n') { buf[i] = 0; return (int)i; }
		if (i + 1 < n) buf[i++] = c;
	}
}

/* ---- Processes ---- */

char *
getenv(const char *k)
{
	size_t n = strlen(k);
	for (char **e = environ; *e; e++)
		if (strncmp(*e, k, n) == 0 && (*e)[n] == '=') return *e + n + 1;
	return NULL;
}
int
setenv(const char *k, const char *v)
{
	size_t n = strlen(k), i;
	char *s = malloc(n + strlen(v) + 2);
	strcpy(s, k), s[n] = '=', strcpy(s + n + 1, v);
	for (i = 0; environ[i]; i++)
		if (strncmp(environ[i], s, n + 1) == 0) { environ[i] = s; return 0; }
	char **e = malloc((i + 2) * sizeof(*e));
	memcpy(e, environ, i * sizeof(*e));
	e[i] = s, e[i + 1] = NULL;
	environ = e;
	return 0;
}
int
execvp(const char *file, char *const *argv)
{
	char p[1024];
	if (strchr(file, '/')) return execve(file, argv, environ);
	const char *path = getenv("PATH");
	if (!path) path = "/usr/bin:/bin:/usr/sbin:/sbin";
	int e = ENOENT;
	while (*path) {
		const char *c = strchr(path, ':');
		int n = c ? (int)(c - path) : (int)strlen(path);
		snprintf(p, sizeof(p), "%.*s/%s", n, path, file);
		execve(p, argv, environ);
		if (errno != ENOENT) e = errno;
		path += n + (c != NULL);
	}
	errno = e;
	return -1;
}

extern void sigtramp(void);
int
signal(int sig, void (*fn)(int))
{
	struct { void (*h)(int); void (*tramp)(void); uint32_t mask; int flags; } sa = { fn, sigtramp, 0, 0 };
	return (int)SC3(46, sig, &sa, 0);
}
int
sleep_ms(int ms)
{
	struct timeval tv = { ms / 1000, ms % 1000 * 1000, 0 };
	return select(0, &tv);
}

/* The kernel does the work: F_GETPATH on the directory. */
char *
getcwd(char *buf, size_t n)
{
	char p[1024];
	int fd = open(".", O_RDONLY, 0);
	if (fd < 0) return NULL;
	long r = SC3(92, fd, 50, p);
	close(fd);
	if (r < 0 || strlen(p) >= n) return NULL;
	return strcpy(buf, p);
}

DIR *
opendir(const char *p)
{
	int fd = open(p, O_RDONLY, 0);
	struct stat st;
	if (fd < 0) return NULL;
	if (fstat(fd, &st) || !S_ISDIR(st.st_mode)) {
		close(fd);
		errno = ENOTDIR;
		return NULL;
	}
	DIR *d = malloc(sizeof(*d));
	d->fd = fd, d->pos = d->len = 0, d->base = 0;
	return d;
}
struct dirent *
readdir(DIR *d)
{
	if (d->pos >= d->len) {
		long r = SC4(344, d->fd, d->buf, sizeof(d->buf), &d->base);
		if (r <= 0) return NULL;
		d->pos = 0, d->len = r;
	}
	struct dirent *e = (struct dirent *)(d->buf + d->pos);
	d->pos += e->d_reclen;
	return e;
}
void closedir(DIR *d) { close(d->fd); free(d); }

int
boot_arg(const char *name)
{
	char b[1024];
	size_t n = sizeof(b) - 1, l = strlen(name);
	if (sysctlbyname("kern.bootargs", 13, b, &n) < 0) return 0;
	b[n < sizeof(b) ? n : sizeof(b) - 1] = 0;
	for (char *p = b; (p = strstr(p, name)); p += l)
		if ((p == b || p[-1] == ' ') && (p[l] == 0 || p[l] == ' ')) return 1;
	return 0;
}

/* Starts a detached thread on a 64 KB stack that is never freed. */
extern void threadstart(void);
int
thread_run(void (*fn)(void *), void *arg)
{
	static bool ready;
	if (!ready) {
		if (SC6(366, threadstart, threadstart, 4096, 0, 0, 0) < 0) return -1;
		ready = true;
	}
	char *stk = mmap(0, 65536 + 4096, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
	if (stk == MAP_FAILED) return -1;
	/* PTHREAD_START_CUSTOM: the stack is ours; the pthread_t lies above it. */
	return SC5(360, fn, arg, stk + 65536, stk + 65536, 0x01000000) == -1 ? -1 : 0;
}
