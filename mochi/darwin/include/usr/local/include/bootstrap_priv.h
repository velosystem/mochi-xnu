/* Mochi: see servers/bootstrap.h. */
#ifndef _BOOTSTRAP_PRIVATE_H_
#define _BOOTSTRAP_PRIVATE_H_
#include <servers/bootstrap.h>
#include <sys/types.h>
__BEGIN_DECLS
#define BOOTSTRAP_PER_PID_SERVICE	(1 << 0)
#define BOOTSTRAP_ALLOW_LOOKUP		(1 << 1)
#define BOOTSTRAP_DENY_JOB_CREATION	(1 << 2)
#define BOOTSTRAP_PRIVILEGED_SERVER	(1 << 3)
kern_return_t bootstrap_look_up2(mach_port_t bp, const name_t service_name, mach_port_t *sp, pid_t target_pid, uint64_t flags);
__END_DECLS
#endif
