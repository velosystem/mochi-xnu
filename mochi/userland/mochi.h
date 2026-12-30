/*
 * Mochi: a small C library on top of the raw Darwin system calls.
 * Static, x86_64 only, and just enough for the programs in this directory.
 */
#ifndef MOCHI_H
#define MOCHI_H

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef long ssize_t;
typedef long off_t;
typedef int pid_t;

#define ENOENT 2
#define EINTR 4
#define E2BIG 7
#define EEXIST 17
#define ENOTDIR 20
#define EISDIR 21
#define EINVAL 22
#define EROFS 30
#define ENAMETOOLONG 63
#define ENOTEMPTY 66

#define O_RDONLY 0
#define O_WRONLY 1
#define O_RDWR 2
#define O_APPEND 0x8
#define O_CREAT 0x200
#define O_TRUNC 0x400
#define O_EXCL 0x800
#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

#define S_IFMT 0170000
#define S_ISDIR(m) (((m) & S_IFMT) == 0040000)
#define S_ISCHR(m) (((m) & S_IFMT) == 0020000)
#define S_ISBLK(m) (((m) & S_IFMT) == 0060000)
#define S_ISREG(m) (((m) & S_IFMT) == 0100000)
#define S_ISLNK(m) (((m) & S_IFMT) == 0120000)

#define SIGINT 2
#define SIGQUIT 3
#define SIGKILL 9
#define SIGSEGV 11
#define SIGALRM 14
#define SIGTERM 15
#define SIGCHLD 20
#define SIGUSR1 30
#define SIGUSR2 31
#define SIG_DFL ((void (*)(int))0)
#define SIG_IGN ((void (*)(int))1)

#define PROT_READ 1
#define PROT_WRITE 2
#define MAP_SHARED 1
#define MAP_PRIVATE 2
#define MAP_ANON 0x1000
#define MAP_FAILED ((void *)-1)
#define MS_SYNC 0x10

#define WNOHANG 1
#define WIFEXITED(s) (((s) & 0177) == 0)
#define WEXITSTATUS(s) (((s) >> 8) & 0xff)
#define WTERMSIG(s) ((s) & 0177)

#define MNT_RDONLY 0x1
#define MNT_UPDATE 0x10000
#define MNT_FORCE 0x80000

#define RB_AUTOBOOT 0
#define RB_HALT 0x8

struct timespec { int64_t tv_sec, tv_nsec; };
struct timeval { int64_t tv_sec; int32_t tv_usec, pad; };

struct stat {
	int32_t st_dev;
	uint16_t st_mode, st_nlink;
	uint64_t st_ino;
	uint32_t st_uid, st_gid;
	int32_t st_rdev, pad;
	struct timespec st_atim, st_mtim, st_ctim, st_btim;
	int64_t st_size, st_blocks;
	int32_t st_blksize;
	uint32_t st_flags, st_gen;
	int32_t spare0;
	int64_t spare1[2];
};
_Static_assert(sizeof(struct stat) == 144, "stat");

struct statfs {
	uint32_t f_bsize;
	int32_t f_iosize;
	unsigned long f_blocks, f_bfree, f_bavail, f_files, f_ffree;
	int32_t f_fsid[2];
	uint32_t f_owner, f_type, f_flags, f_fssubtype;
	char f_fstypename[16], f_mntonname[1024], f_mntfromname[1024];
	uint32_t f_flags_ext, reserved[7];
};
_Static_assert(sizeof(struct statfs) == 2168, "statfs");

struct dirent {
	uint64_t d_ino, d_seekoff;
	uint16_t d_reclen, d_namlen;
	uint8_t d_type;
	char d_name[1024];
};

typedef struct {
	int fd;
	size_t pos, len;
	long base;
	char buf[8192] __attribute__((aligned(8)));
} DIR;

extern int errno;
extern char **environ;

long syscall6(int n, ...);
#define SC0(n)              syscall6(n, 0L, 0L, 0L, 0L, 0L, 0L)
#define SC1(n, a)           syscall6(n, (long)(a), 0L, 0L, 0L, 0L, 0L)
#define SC2(n, a, b)        syscall6(n, (long)(a), (long)(b), 0L, 0L, 0L, 0L)
#define SC3(n, a, b, c)     syscall6(n, (long)(a), (long)(b), (long)(c), 0L, 0L, 0L)
#define SC4(n, a, b, c, d)  syscall6(n, (long)(a), (long)(b), (long)(c), (long)(d), 0L, 0L)
#define SC5(n, a, b, c, d, e) syscall6(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), 0L)
#define SC6(n, a, b, c, d, e, f) \
	syscall6(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))

pid_t fork(void);
int pipe(int fds[2]);
static inline _Noreturn void _exit(int c) { SC1(1, c); __builtin_unreachable(); }
static inline ssize_t read(int fd, void *b, size_t n) { return SC3(3, fd, b, n); }
static inline ssize_t write(int fd, const void *b, size_t n) { return SC3(4, fd, b, n); }
static inline int open(const char *p, int f, int m) { return (int)SC3(5, p, f, m); }
static inline int close(int fd) { return (int)SC1(6, fd); }
static inline pid_t wait4(pid_t p, int *st, int o, void *ru) { return (pid_t)SC4(7, p, st, o, ru); }
static inline int link(const char *a, const char *b) { return (int)SC2(9, a, b); }
static inline int unlink(const char *p) { return (int)SC1(10, p); }
static inline int chdir(const char *p) { return (int)SC1(12, p); }
static inline int chmod(const char *p, int m) { return (int)SC2(15, p, m); }
static inline int chown(const char *p, int u, int g) { return (int)SC3(16, p, u, g); }
static inline pid_t getpid(void) { return (pid_t)SC0(20); }
static inline int unmount(const char *p, int f) { return (int)SC2(159, p, f); }
static inline int getuid(void) { return (int)SC0(24); }
static inline int access(const char *p, int m) { return (int)SC2(33, p, m); }
static inline void sync(void) { SC0(36); }
static inline int kill(pid_t p, int s) { return (int)SC3(37, p, s, 1); }
static inline int dup(int fd) { return (int)SC1(41, fd); }
static inline int ioctl(int fd, unsigned long r, void *a) { return (int)SC3(54, fd, r, a); }
static inline int reboot(int how) { return (int)SC2(55, how, 0); }
static inline int symlink(const char *a, const char *b) { return (int)SC2(57, a, b); }
static inline ssize_t readlink(const char *p, char *b, size_t n) { return SC3(58, p, b, n); }
static inline int execve(const char *p, char *const *a, char *const *e) { return (int)SC3(59, p, a, e); }
static inline int msync(void *a, size_t n, int f) { return (int)SC3(65, a, n, f); }
static inline int munmap(void *a, size_t n) { return (int)SC2(73, a, n); }
static inline int setpgid(pid_t p, pid_t g) { return (int)SC2(82, p, g); }
static inline int setitimer(int w, const struct timeval v[2]) { return (int)SC3(83, w, v, 0); }
static inline int dup2(int a, int b) { return (int)SC2(90, a, b); }
static inline int select(int n, struct timeval *tv) { return (int)SC5(93, n, 0, 0, 0, tv); }
static inline int fsync(int fd) { return (int)SC1(95, fd); }
static inline int gettimeofday(struct timeval *tv) { return (int)SC3(116, tv, 0, 0); }
static inline int rename(const char *a, const char *b) { return (int)SC2(128, a, b); }
static inline int mkdir(const char *p, int m) { return (int)SC2(136, p, m); }
static inline int rmdir(const char *p) { return (int)SC1(137, p); }
static inline int utimes(const char *p, const struct timeval *t) { return (int)SC2(138, p, t); }
static inline pid_t setsid(void) { return (pid_t)SC0(147); }
static inline ssize_t pread(int fd, void *b, size_t n, off_t o) { return SC4(153, fd, b, n, o); }
static inline ssize_t pwrite(int fd, const void *b, size_t n, off_t o) { return SC4(154, fd, b, n, o); }
static inline int mount(const char *t, const char *d, int f, void *data) { return (int)SC4(167, t, d, f, data); }
static inline void *mmap(void *a, size_t n, int p, int f, int fd, off_t o) { return (void *)SC6(197, a, n, p, f, fd, o); }
static inline off_t lseek(int fd, off_t o, int w) { return SC3(199, fd, o, w); }
static inline int truncate(const char *p, off_t n) { return (int)SC2(200, p, n); }
static inline int ftruncate(int fd, off_t n) { return (int)SC2(201, fd, n); }
static inline int sysctl(int *mib, int n, void *o, size_t *ol, void *w, size_t wl) { return (int)SC6(202, mib, n, o, ol, w, wl); }
static inline int sysctlbyname(const char *s, size_t sl, void *o, size_t *ol) { return (int)SC6(274, s, sl, o, ol, 0, 0); }
static inline int stat(const char *p, struct stat *s) { return (int)SC2(338, p, s); }
static inline int fstat(int fd, struct stat *s) { return (int)SC2(339, fd, s); }
static inline int lstat(const char *p, struct stat *s) { return (int)SC2(340, p, s); }
static inline int statfs(const char *p, struct statfs *s) { return (int)SC2(345, p, s); }
static inline int getfsstat(struct statfs *s, int n, int f) { return (int)SC3(347, s, n, f); }

/* libc.c */
_Noreturn void exit(int code);
size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strcpy(char *d, const char *s);
char *strcat(char *d, const char *s);
char *strchr(const char *s, int c);
char *strrchr(const char *s, int c);
char *strstr(const char *s, const char *t);
char *strdup(const char *s);
void *memcpy(void *d, const void *s, size_t n);
void *memmove(void *d, const void *s, size_t n);
void *memset(void *d, int c, size_t n);
int memcmp(const void *a, const void *b, size_t n);
void *malloc(size_t n);
void free(void *p);
long strtol(const char *s, char **end, int base);
#define atoi(s) ((int)strtol((s), NULL, 10))
void sort(void *base, size_t n, size_t size, int (*cmp)(const void *, const void *));
int snprintf(char *b, size_t n, const char *f, ...) __attribute__((format(printf, 3, 4)));
int printf(const char *f, ...) __attribute__((format(printf, 1, 2)));
int eprintf(const char *f, ...) __attribute__((format(printf, 1, 2)));
void flush(void);
const char *strerror(int e);
int fail(const char *prog, const char *what);         /* prints errno; returns 1 */
int getline(int fd, char *buf, size_t n);             /* -1 at the end */
char *getenv(const char *k);
int setenv(const char *k, const char *v);
int execvp(const char *file, char *const *argv);
int signal(int sig, void (*fn)(int));
int sleep_ms(int ms);
char *getcwd(char *buf, size_t n);
DIR *opendir(const char *p);
struct dirent *readdir(DIR *d);
void closedir(DIR *d);
int boot_arg(const char *name);                       /* is this word in kern.bootargs? */
int thread_run(void (*fn)(void *), void *arg);

int main(int argc, char **argv);

#endif
