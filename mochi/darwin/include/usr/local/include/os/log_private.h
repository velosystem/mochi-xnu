/* Mochi: what libSystem itself uses of the private side of os_log. */
#ifndef __os_log_private_h
#define __os_log_private_h

#include <mach/mach_types.h>
#include <mach/port.h>
#include <os/log.h>
#include <stdarg.h>
#include <stdbool.h>
#include <string.h>

__BEGIN_DECLS

#define OS_LOG_F_SEND    0x01u
#define OS_LOG_F_COMPOSE 0x02u

typedef struct os_log_pack_s {
	uint64_t    olp_continuous_time;
	const void *olp_mh;
	const void *olp_pc;
	const char *olp_format;
	uint8_t     olp_data[];
} os_log_pack_s, *os_log_pack_t;

/* Formats the message, prints it on the standard error, and returns it. */
char *os_log_send_and_compose(unsigned flags, char *buf, size_t size, os_log_t log, os_log_type_t type,
    const char *format, ...) __printflike(6, 7);
char *os_log_pack_send_and_compose(os_log_pack_t pack, os_log_t log, os_log_type_t type, char *buf, size_t size);

/* syslog() asks whether to send its message to os_log as well: never. */
bool os_log_shim_enabled(void *addr);
void os_log_with_args_4syslog(os_log_t log, os_log_type_t type, const char *format, va_list args, void *addr);

__END_DECLS

#endif
