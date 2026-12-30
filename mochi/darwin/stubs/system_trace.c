/*
 * Mochi: stand-in for the closed libsystem_trace. There is no logd: os_log()
 * messages are dropped, but those of a process that is about to crash are
 * written to its standard error.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <os/activity.h>
#include <os/log.h>
#include <os/log_private.h>

struct os_log_s _os_log_default, _os_log_disabled;

void _libtrace_init(void) { }
void _libtrace_fork_child(void) { }
bool _os_trace_basesystem_storage_available(void) { return false; }

os_log_t
os_log_create(const char *subsystem, const char *category)
{
	(void)subsystem, (void)category;
	return OS_LOG_DISABLED;
}

bool
os_log_type_enabled(os_log_t log, os_log_type_t type)
{
	(void)log, (void)type;
	return false;
}

void
_os_log_drop(os_log_t log, os_log_type_t type, const char *format, ...)
{
	(void)log, (void)type, (void)format;
}

static char *
emit(char *buf, size_t size, const char *format, va_list args)
{
	if (buf == NULL) {
		size = 1024;
		if ((buf = malloc(size)) == NULL) {
			return NULL;
		}
	}
	vsnprintf(buf, size, format, args);
	write(STDERR_FILENO, buf, strlen(buf));
	write(STDERR_FILENO, "\n", 1);
	return buf;
}

char *
os_log_send_and_compose(unsigned flags, char *buf, size_t size, os_log_t log, os_log_type_t type,
    const char *format, ...)
{
	va_list ap;
	char *r;

	(void)flags, (void)log, (void)type;
	va_start(ap, format);
	r = emit(buf, size, format, ap);
	va_end(ap);
	return r;
}

/* The arguments in a pack are encoded by the compiler; show the format alone. */
char *
os_log_pack_send_and_compose(os_log_pack_t pack, os_log_t log, os_log_type_t type, char *buf, size_t size)
{
	(void)log, (void)type;
	if (buf == NULL) {
		buf = strdup(pack->olp_format);
	} else {
		strlcpy(buf, pack->olp_format, size);
	}
	if (buf) {
		write(STDERR_FILENO, buf, strlen(buf));
		write(STDERR_FILENO, "\n", 1);
	}
	return buf;
}

bool
os_log_shim_enabled(void *addr)
{
	(void)addr;
	return false;
}

void
os_log_with_args_4syslog(os_log_t log, os_log_type_t type, const char *format, va_list args, void *addr)
{
	(void)log, (void)type, (void)format, (void)args, (void)addr;
}

os_activity_id_t
os_activity_get_identifier(os_activity_t activity, os_activity_id_t *parent_id)
{
	(void)activity;
	if (parent_id) {
		*parent_id = 0;
	}
	return 0;
}
