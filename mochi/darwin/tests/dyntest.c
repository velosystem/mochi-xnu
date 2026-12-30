/*
 * Mochi: exercises dyld and libSystem from an ordinary dynamically linked
 * program. Prints a line per failure and a summary.
 */
#include <Block.h>
#include <arpa/inet.h>
#include <copyfile.h>
#include <dirent.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <grp.h>
#include <locale.h>
#include <mach-o/dyld.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <malloc/malloc.h>
#include <math.h>
#include <netdb.h>
#include <notify.h>
#include <os/lock.h>
#include <pthread.h>
#include <pwd.h>
#include <regex.h>
#include <setjmp.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/sysctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <uuid/uuid.h>
#include <wchar.h>

extern char **environ;
static int checks, failures;

#define CHECK(cond) do {                                                       \
	checks++;                                                              \
	if (!(cond)) {                                                         \
	        failures++;                                                    \
	        printf("FAIL %s:%d: %s (errno %d)\n", __func__, __LINE__, #cond, errno); \
	}                                                                      \
	errno = 0;                                                             \
} while (0)

/* ---- C library ---- */

static int
descending(const void *a, const void *b)
{
	return *(const int *)b - *(const int *)a;
}

static void
test_libc(void)
{
	char buf[128];
	int v[] = { 3, 9, 1, 7 };
	regex_t re;
	regmatch_t m[2];
	time_t t = 86400 * 365;
	struct tm tm;
	wchar_t w[8];

	snprintf(buf, sizeof(buf), "%s %05d %.3f %a %#llx", "x", 42, 3.14159, 0.5, 1ull << 40);
	CHECK(strcmp(buf, "x 00042 3.142 0x1p-1 0x10000000000") == 0);
	CHECK(strtod("1.25e3", NULL) == 1250 && strtoll("-0x10", NULL, 0) == -16);
	qsort(v, 4, sizeof(int), descending);
	CHECK(v[0] == 9 && v[3] == 1);
	CHECK(regcomp(&re, "([a-z]+)[0-9]", REG_EXTENDED) == 0);
	CHECK(regexec(&re, "--abc1", 2, m, 0) == 0 && m[1].rm_so == 2 && m[1].rm_eo == 5);
	regfree(&re);
	CHECK(gmtime_r(&t, &tm) && strftime(buf, sizeof(buf), "%Y-%m-%d %a", &tm) && strcmp(buf, "1971-01-01 Fri") == 0);
	CHECK(setlocale(LC_ALL, "C") != NULL);
	CHECK(mbstowcs(w, "abc", 8) == 3 && w[2] == L'c');
	CHECK(arc4random() != arc4random() || arc4random() != arc4random());
	CHECK(arc4random_uniform(10) < 10);
	uuid_t u;
	uuid_string_t us;
	uuid_generate(u);
	uuid_unparse(u, us);
	CHECK(strlen(us) == 36 && !uuid_is_null(u));
}

static void
test_math(void)
{
	volatile double two = 2, half = 0.5;
	CHECK(fabs(sqrt(two) - 1.41421356237309515) < 1e-15);
	CHECK(fabs(sin(half) - 0.479425538604203) < 1e-15 && fabs(cos(half) - 0.8775825618903728) < 1e-15);
	CHECK(fabs(exp(half) - 1.6487212707001282) < 1e-15 && fabs(log(two) - 0.6931471805599453) < 1e-15);
	CHECK(pow(two, 10) == 1024 && floor(-half) == -1 && fmod(7, two) == 1 && fabsf(powf(2, 0.5f) - 1.4142135f) < 1e-6f);
	CHECK(isnan(sqrt(-two)) && isinf(1 / (two - 2)) && round(2.5) == 3 && lrint(2.5) == 2);
}

static void
test_malloc(void)
{
	/* one of each of malloc's size ranges */
	for (size_t n = 16; n <= 64 << 20; n *= 8) {
		unsigned char *p = malloc(n);
		CHECK(p != NULL && malloc_size(p) >= n);
		memset(p, 0xa5, n);
		p = realloc(p, 2 * n);
		CHECK(p != NULL && p[0] == 0xa5 && p[n - 1] == 0xa5);
		free(p);
	}
	void *a;
	CHECK(posix_memalign(&a, 4096, 100) == 0 && ((uintptr_t)a & 4095) == 0);
	free(a);
	void *many[2000];
	for (int i = 0; i < 2000; i++) {
		many[i] = calloc(1, i % 700 + 1);
	}
	int zero = 1;
	for (int i = 0; i < 2000; i++) {
		zero &= many[i] && ((char *)many[i])[i % 700] == 0;
		free(many[i]);
	}
	CHECK(zero);
	CHECK(malloc_zone_check(NULL));
}

/* ---- Files, users, processes ---- */

static void
test_files(void)
{
	char path[] = "/tmp/dyntestXXXXXX", line[64];
	int fd = mkstemp(path);
	CHECK(fd >= 0);
	FILE *f = fdopen(fd, "w+");
	CHECK(f != NULL && fprintf(f, "first\nsecond %d\n", 2) == 15);
	rewind(f);
	CHECK(fgets(line, sizeof(line), f) && fgets(line, sizeof(line), f) && strcmp(line, "second 2\n") == 0);
	fclose(f);

	char copy[sizeof(path) + 2];
	snprintf(copy, sizeof(copy), "%s.c", path);
	CHECK(copyfile(path, copy, NULL, COPYFILE_DATA | COPYFILE_STAT) == 0);
	struct stat s;
	CHECK(stat(copy, &s) == 0 && s.st_size == 15);

	int found = 0;
	DIR *d = opendir("/tmp");
	CHECK(d != NULL);
	for (struct dirent *e; d && (e = readdir(d)) != NULL;) {
		found += strncmp(e->d_name, "dyntest", 7) == 0;
	}
	closedir(d);
	CHECK(found >= 2);
	CHECK(unlink(path) == 0 && unlink(copy) == 0);

	char real[PATH_MAX];
	CHECK(realpath("/etc/../tmp", real) && strcmp(real, "/private/tmp") == 0);
	struct passwd *pw = getpwnam("root");
	CHECK(pw && pw->pw_uid == 0 && strcmp(pw->pw_dir, "/var/root") == 0);
	struct group *gr = getgrgid(0);
	CHECK(gr && strcmp(gr->gr_name, "wheel") == 0);
	struct addrinfo hint = { .ai_flags = AI_NUMERICHOST, .ai_family = AF_INET }, *ai;
	CHECK(getaddrinfo("127.0.0.1", "80", &hint, &ai) == 0 &&
	    ((struct sockaddr_in *)ai->ai_addr)->sin_addr.s_addr == htonl(INADDR_LOOPBACK));
}

static volatile sig_atomic_t got_signal;
static void on_signal(int sig) { got_signal = sig; }
static int prepared, in_parent, in_child;
static void prepare(void) { prepared++; }
static void parent(void) { in_parent++; }
static void child(void) { in_child++; }

static void
test_processes(const char *self)
{
	int status, p[2];
	pid_t pid;

	CHECK(pthread_atfork(prepare, parent, child) == 0);
	fflush(stdout);
	if ((pid = fork()) == 0) {
		char *m = malloc(100);          /* usable in the child */
		_exit(m && prepared == 1 && in_child == 1 ? 21 : 1);
	}
	CHECK(pid > 0 && waitpid(pid, &status, 0) == pid && WIFEXITED(status) && WEXITSTATUS(status) == 21);
	CHECK(in_parent == 1);

	char out[64] = "";
	posix_spawn_file_actions_t fa;
	char *argv[] = { (char *)self, "child", NULL };
	CHECK(pipe(p) == 0);
	posix_spawn_file_actions_init(&fa);
	posix_spawn_file_actions_adddup2(&fa, p[1], 1);
	CHECK(posix_spawn(&pid, self, &fa, NULL, argv, environ) == 0);
	close(p[1]);
	CHECK(read(p[0], out, sizeof(out) - 1) > 0 && strcmp(out, "from the child\n") == 0);
	close(p[0]);
	CHECK(waitpid(pid, &status, 0) == pid && WEXITSTATUS(status) == 3);

	FILE *f = popen("echo popen works", "r");
	CHECK(f && fgets(out, sizeof(out), f) && strcmp(out, "popen works\n") == 0);
	CHECK(f && pclose(f) == 0);

	signal(SIGUSR1, on_signal);
	CHECK(raise(SIGUSR1) == 0 && got_signal == SIGUSR1);
	static jmp_buf env;
	static volatile int jumps;
	if (setjmp(env) < 3) {
		longjmp(env, ++jumps);
	}
	CHECK(jumps == 3);

	/* abort() takes the process down with SIGABRT */
	if ((pid = fork()) == 0) {
		abort();
	}
	CHECK(waitpid(pid, &status, 0) == pid && WIFSIGNALED(status) && WTERMSIG(status) == SIGABRT);
}

/* ---- Threads ---- */

static pthread_mutex_t mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond = PTHREAD_COND_INITIALIZER;
static os_unfair_lock unfair = OS_UNFAIR_LOCK_INIT;
static pthread_once_t once = PTHREAD_ONCE_INIT;
static __thread int tls = 5;
static int counter, counter2, waiting, go, onces;

static void init_once(void) { onces++; }

static void *
worker(void *arg)
{
	pthread_once(&once, init_once);
	pthread_mutex_lock(&mutex);
	waiting++;
	pthread_cond_broadcast(&cond);
	while (!go) {
		pthread_cond_wait(&cond, &mutex);
	}
	pthread_mutex_unlock(&mutex);
	for (int i = 0; i < 2000; i++) {
		pthread_mutex_lock(&mutex);
		counter++;
		pthread_mutex_unlock(&mutex);
		os_unfair_lock_lock(&unfair);
		counter2++;
		os_unfair_lock_unlock(&unfair);
		free(malloc(i));
	}
	tls += (int)(intptr_t)arg;
	return (void *)(intptr_t)tls;
}

static void *
sleeper(void *arg)
{
	sleep(100);
	return arg;
}

static void
test_threads(void)
{
	pthread_t t[8];
	void *r;
	int ok = 1;

	for (intptr_t i = 0; i < 8; i++) {
		CHECK(pthread_create(&t[i], NULL, worker, (void *)i) == 0);
	}
	pthread_mutex_lock(&mutex);
	while (waiting < 8) {
		pthread_cond_wait(&cond, &mutex);
	}
	go = 1;
	pthread_cond_broadcast(&cond);
	pthread_mutex_unlock(&mutex);
	for (int i = 0; i < 8; i++) {
		ok &= pthread_join(t[i], &r) == 0 && (intptr_t)r == 5 + i;
	}
	CHECK(ok && counter == 16000 && counter2 == 16000 && onces == 1 && tls == 5);

	CHECK(pthread_create(&t[0], NULL, sleeper, NULL) == 0);
	usleep(10000);
	CHECK(pthread_cancel(t[0]) == 0 && pthread_join(t[0], &r) == 0 && r == PTHREAD_CANCELED);

	struct timespec ts;
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_nsec += 20000000;
	if (ts.tv_nsec >= 1000000000) {
		ts.tv_sec++;
		ts.tv_nsec -= 1000000000;
	}
	pthread_mutex_lock(&mutex);
	CHECK(pthread_cond_timedwait(&cond, &mutex, &ts) == ETIMEDOUT);
	pthread_mutex_unlock(&mutex);
}

static void
test_dispatch(void)
{
	__block int sum = 0, fired = 0;
	dispatch_queue_t serial = dispatch_queue_create("mochi.serial", DISPATCH_QUEUE_SERIAL);
	dispatch_group_t group = dispatch_group_create();
	dispatch_semaphore_t sem = dispatch_semaphore_create(0);
	dispatch_time_t limit = dispatch_time(DISPATCH_TIME_NOW, 20 * NSEC_PER_SEC);

	for (int i = 1; i <= 100; i++) {
		dispatch_group_async(group, dispatch_get_global_queue(0, 0), ^{
			dispatch_sync(serial, ^{ sum += i; });
		});
	}
	CHECK(dispatch_group_wait(group, limit) == 0 && sum == 5050);

	static int hits[64];
	dispatch_apply(64, dispatch_get_global_queue(0, 0), ^(size_t i) { hits[i]++; });
	int ok = 1;
	for (int i = 0; i < 64; i++) {
		ok &= hits[i] == 1;
	}
	CHECK(ok);

	uint64_t start = mach_absolute_time();
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 50 * NSEC_PER_MSEC), serial, ^{ dispatch_semaphore_signal(sem); });
	CHECK(dispatch_semaphore_wait(sem, limit) == 0);
	mach_timebase_info_data_t tb;
	mach_timebase_info(&tb);
	CHECK((mach_absolute_time() - start) * tb.numer / tb.denom >= 49 * NSEC_PER_MSEC);

	dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, serial);
	dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, 10 * NSEC_PER_MSEC, 0);
	dispatch_source_set_event_handler(timer, ^{
		if (++fired == 3) {
			dispatch_source_cancel(timer);
			dispatch_semaphore_signal(sem);
		}
	});
	dispatch_resume(timer);
	CHECK(dispatch_semaphore_wait(sem, limit) == 0);

	int p[2];
	CHECK(pipe(p) == 0);
	int in = p[0];
	dispatch_source_t rd = dispatch_source_create(DISPATCH_SOURCE_TYPE_READ, p[0], 0, serial);
	dispatch_source_set_event_handler(rd, ^{
		char c;
		if (read(in, &c, 1) == 1 && c == 'z') {
			dispatch_semaphore_signal(sem);
		}
	});
	dispatch_resume(rd);
	write(p[1], "z", 1);
	CHECK(dispatch_semaphore_wait(sem, limit) == 0);

	int (^add)(int) = Block_copy(^(int x) { return x + sum; });
	CHECK(add(1) == 5051);
	Block_release(add);
}

/* ---- dyld ---- */

static void
test_dyld(const char *self)
{
	char dir[PATH_MAX], path[PATH_MAX];
	uint32_t size = sizeof(path);
	Dl_info info;

	CHECK(_dyld_image_count() > 25);        /* libSystem and its parts */
	CHECK(_NSGetExecutablePath(path, &size) == 0 && strstr(path, "dyntest"));
	CHECK(dladdr((void *)printf, &info) && strcmp(info.dli_fname, "/usr/lib/system/libsystem_c.dylib") == 0 &&
	    strcmp(info.dli_sname, "printf") == 0);
	CHECK(dlsym(RTLD_DEFAULT, "malloc") == (void *)malloc);
	CHECK(dlsym(RTLD_DEFAULT, "no_such_symbol") == NULL && dlerror() != NULL);
	CHECK(dlopen("/no/such/file.dylib", RTLD_NOW) == NULL && strstr(dlerror(), "no such file"));

	strlcpy(dir, self, sizeof(dir));
	snprintf(path, sizeof(path), "%.*s/libdynplugin.dylib", (int)(strrchr(dir, '/') - dir), dir);
	void *h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (h == NULL) {
		printf("%s\n", dlerror());
	}
	CHECK(h != NULL);
	int (*answer)(void) = h ? dlsym(h, "plugin_answer") : NULL;
	CHECK(answer && answer() == 42 && answer() == 43);
	CHECK(h && dlclose(h) == 0);
}

static void
test_mach(void)
{
	mach_port_t port;
	struct { mach_msg_header_t h; int value; mach_msg_trailer_t t; } m = { 0 };
	vm_address_t a = 0;
	int ncpu = 0, token;
	size_t len = sizeof(ncpu);

	CHECK(mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_RECEIVE, &port) == KERN_SUCCESS);
	m.h.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MAKE_SEND_ONCE, 0);
	m.h.msgh_size = sizeof(m) - sizeof(m.t);
	m.h.msgh_remote_port = port;
	m.value = 1234;
	CHECK(mach_msg(&m.h, MACH_SEND_MSG, m.h.msgh_size, 0, 0, 0, 0) == MACH_MSG_SUCCESS);
	m.value = 0;
	CHECK(mach_msg(&m.h, MACH_RCV_MSG, 0, sizeof(m), port, 1000, 0) == MACH_MSG_SUCCESS && m.value == 1234);
	CHECK(vm_allocate(mach_task_self(), &a, 1 << 20, VM_FLAGS_ANYWHERE) == KERN_SUCCESS && a);
	CHECK(vm_deallocate(mach_task_self(), a, 1 << 20) == KERN_SUCCESS);
	CHECK(sysctlbyname("hw.ncpu", &ncpu, &len, NULL, 0) == 0 && ncpu >= 1);
	/* No notifyd: must fail, and not hang or crash */
	CHECK(notify_register_check("org.mochi.test", &token) != NOTIFY_STATUS_OK);
}

int
main(int argc, char **argv)
{
	static char self[PATH_MAX];
	uint32_t size = sizeof(self);

	if (argc > 1 && strcmp(argv[1], "child") == 0) {
		puts("from the child");
		return 3;
	}
	setvbuf(stdout, NULL, _IOLBF, 0);
	_NSGetExecutablePath(self, &size);
#define RUN(f) do { printf("  %s\n", #f); f; } while (0)
	RUN(test_libc());
	RUN(test_math());
	RUN(test_malloc());
	RUN(test_files());
	RUN(test_threads());
	RUN(test_dispatch());
	RUN(test_dyld(self));
	RUN(test_mach());
	RUN(test_processes(self));
	printf("dyntest: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}
