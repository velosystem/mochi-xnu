/* Mochi: stand-in for the closed libsystem_sandbox. Nothing is sandboxed: checks pass, and entering a sandbox fails. */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <sandbox/private.h>

int
sandbox_check(pid_t pid, const char *operation, enum sandbox_filter_type type, ...)
{
	(void)pid, (void)operation, (void)type;
	return 0;
}

int
sandbox_init(const char *profile, uint64_t flags, char **errorbuf)
{
	(void)profile, (void)flags;
	if (errorbuf) {
		*errorbuf = strdup("this system has no sandbox");
	}
	errno = ENOTSUP;
	return -1;
}

void
sandbox_free_error(char *errorbuf)
{
	free(errorbuf);
}
