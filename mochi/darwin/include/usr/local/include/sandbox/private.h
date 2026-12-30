/* Mochi: there is no sandbox, so sandbox_check() always allows. */
#ifndef _SANDBOX_PRIVATE_H_
#define _SANDBOX_PRIVATE_H_
#include <sys/types.h>
#include <sys/cdefs.h>
__BEGIN_DECLS
enum sandbox_filter_type {
	SANDBOX_FILTER_NONE, SANDBOX_FILTER_PATH, SANDBOX_FILTER_GLOBAL_NAME, SANDBOX_FILTER_LOCAL_NAME,
	SANDBOX_FILTER_SYSCALL_NUMBER = 40,
};
#define SANDBOX_CHECK_NO_REPORT 0x40000000
int sandbox_check(pid_t pid, const char *operation, enum sandbox_filter_type type, ...);
__END_DECLS
#endif
