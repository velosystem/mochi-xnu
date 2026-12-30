/* Mochi: activities belong to the closed libsystem_trace. There is never a current one. */
#ifndef __OS_ACTIVITY_H__
#define __OS_ACTIVITY_H__
#include <stdint.h>
#include <os/log.h>
__BEGIN_DECLS
typedef uint64_t os_activity_id_t;
typedef struct os_activity_s *os_activity_t;
#define OS_ACTIVITY_NONE    ((os_activity_t)0)
#define OS_ACTIVITY_CURRENT ((os_activity_t)-1)
os_activity_id_t os_activity_get_identifier(os_activity_t activity, os_activity_id_t *parent_id);
__END_DECLS
#endif
