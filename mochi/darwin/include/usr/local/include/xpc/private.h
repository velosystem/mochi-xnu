/* Mochi: see xpc/xpc.h. */
#ifndef __XPC_PRIVATE_H__
#define __XPC_PRIVATE_H__
#include <errno.h>
#include <xpc/xpc.h>
__BEGIN_DECLS
xpc_object_t xpc_create_from_plist(const void *data, size_t length);
#define XPC_PIPE_PRIVILEGED 0x2
#define XPC_PIPE_USE_SYNC_IPC_OVERRIDE 0x4
typedef void *xpc_pipe_t;
xpc_pipe_t xpc_pipe_create(const char *name, uint64_t flags);
void xpc_pipe_invalidate(xpc_pipe_t pipe);
int xpc_pipe_routine(xpc_pipe_t pipe, xpc_object_t request, xpc_object_t *reply);
typedef char event_name_t[128];
xpc_object_t xpc_copy_entitlement_for_token(const char *name, audit_token_t *token);
int xpc_event_publisher_fire_noboost(xpc_event_publisher_t publisher, uint64_t token, xpc_object_t payload);
bool xpc_get_service_identifier_for_token(uint64_t token, event_name_t name);
bool _xpc_runtime_is_app_sandboxed(void);
__END_DECLS
#endif
