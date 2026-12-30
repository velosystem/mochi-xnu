/*
 * Mochi: process 1. Makes the root volume writable, keeps a shell on the
 * console, collects orphans, and writes the disk caches every 30 seconds.
 * No process may signal process 1, so SIGTERM means that the kernel is shutting
 * down: launchd must not exit then (a panic) nor start another shell.
 */
#include "mochi.h"

#define TIOCSCTTY 0x20007461ul

static volatile int tick, stopping;
static void on_alarm(int s) { (void)s; tick = 1; }
static void on_term(int s) { (void)s; stopping = 1; }

static void
open_console(void)
{
	for (int i = 0; i < 3; i++) close(i);
	int fd = open("/dev/console", O_RDWR, 0);
	if (fd < 0) return;
	for (int i = 0; i < 3; i++) if (fd != i) dup2(fd, i);
	if (fd > 2) close(fd);
}

static pid_t
run(char *const *argv)
{
	pid_t p = fork();
	if (p == 0) {
		setsid();
		open_console();
		ioctl(0, TIOCSCTTY, 0);
		execve(argv[0], argv, environ);
		_exit(fail("launchd", argv[0]));
	}
	return p;
}

int
main(int argc, char **argv)
{
	(void)argc, (void)argv;
	if (getpid() != 1) {
		eprintf("launchd: must be process 1\n");
		return 1;
	}
	open_console();
	setenv("PATH", "/usr/bin:/bin:/usr/sbin:/sbin");
	setenv("HOME", "/var/root");
	setenv("TERM", "vt100");

	struct { const char *fspec; } args = { NULL };
	if (mount("ext4", "/", MNT_UPDATE, &args) < 0) fail("launchd", "could not make / writable");

	char host[256];
	int hfd = open("/etc/hostname", O_RDONLY, 0);
	if (hfd >= 0 && getline(hfd, host, sizeof(host)) > 0) {
		int mib[2] = { 1, 10 };         /* kern.hostname */
		if (sysctl(mib, 2, NULL, NULL, host, strlen(host)) < 0) fail("launchd", "hostname");
	}
	if (hfd >= 0) close(hfd);

	const bool test = boot_arg("mochitest");
	char *shell[] = { "/bin/sh", NULL }, *selftest[] = { "/usr/libexec/selftest", NULL };
	signal(SIGALRM, on_alarm);
	signal(SIGTERM, on_term);
	struct timeval every[2] = { { 30, 0, 0 }, { 30, 0, 0 } };
	setitimer(0, every);

	if (!test) {
		int fd = open("/etc/motd", O_RDONLY, 0);
		char b[512];
		ssize_t n;
		while (fd >= 0 && (n = read(fd, b, sizeof(b))) > 0) write(1, b, n);
		close(fd);
	}
	pid_t child = run(test ? selftest : shell);
	for (;;) {
		int st;
		pid_t p = wait4(-1, &st, 0, 0);
		while (stopping) sleep_ms(1000);
		if (tick) tick = 0, sync();
		if (p != child || p < 0) continue;
		/* The end of the session on the console also revoked these. */
		open_console();
		if (test) {
			eprintf("launchd: selftest ended with status 0x%x\n", st);
			reboot(RB_HALT);
			fail("launchd", "reboot");
			for (;;) sleep_ms(1000);
		}
		eprintf("launchd: the shell ended; starting another\n");
		sleep_ms(500);
		while (stopping) sleep_ms(1000);
		child = run(shell);
	}
}
