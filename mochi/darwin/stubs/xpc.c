/*
 * Mochi: stand-in for the closed libxpc, which is also the client side of launchd.
 * No service answers on this system: objects are never created (NULL), and every
 * connection, message and lookup fails.
 */
#include <errno.h>
#include <bootstrap_priv.h>
#include <vproc_priv.h>
#include <xpc/xpc.h>
#include <xpc/private.h>

const struct _xpc_type_s _xpc_type_dictionary, _xpc_type_error, _xpc_type_array, _xpc_type_string, _xpc_type_bool, _xpc_type_int64;
const struct _xpc_dictionary_s _xpc_error_connection_invalid;
const struct _xpc_bool_s _xpc_bool_true, _xpc_bool_false;

void _libxpc_initializer(void) { }
void xpc_atfork_prepare(void) { }
void xpc_atfork_parent(void) { }
void xpc_atfork_child(void) { }
bool _xpc_runtime_is_app_sandboxed(void) { return false; }

#define NONE(name, ...) xpc_object_t name(__VA_ARGS__) { return NULL; }
NONE(xpc_dictionary_create, const char *const *keys, const xpc_object_t *values, size_t count)
NONE(xpc_dictionary_create_empty, void)
NONE(xpc_dictionary_get_value, xpc_object_t dictionary, const char *key)
NONE(xpc_string_create, const char *string)
NONE(xpc_int64_create, int64_t value)
NONE(xpc_uint64_create, uint64_t value)
NONE(xpc_date_create, int64_t interval)
NONE(xpc_null_create, void)
NONE(xpc_uuid_create, const uuid_t uuid)
NONE(xpc_data_create, const void *bytes, size_t length)
NONE(xpc_create_from_plist, const void *data, size_t length)
NONE(xpc_copy_entitlement_for_token, const char *name, audit_token_t *token)

xpc_object_t xpc_retain(xpc_object_t object) { return object; }
void xpc_release(xpc_object_t object) { }

xpc_type_t
xpc_get_type(xpc_object_t object)
{
	return object == XPC_ERROR_CONNECTION_INVALID ? XPC_TYPE_ERROR : object ? XPC_TYPE_BOOL : NULL;
}

bool xpc_bool_get_value(xpc_object_t object) { return object == XPC_BOOL_TRUE; }
bool xpc_dictionary_get_bool(xpc_object_t dictionary, const char *key) { return false; }
const char *xpc_dictionary_get_string(xpc_object_t dictionary, const char *key) { return NULL; }
int64_t xpc_dictionary_get_int64(xpc_object_t dictionary, const char *key) { return 0; }
uint64_t xpc_dictionary_get_uint64(xpc_object_t dictionary, const char *key) { return 0; }
void xpc_dictionary_set_string(xpc_object_t dictionary, const char *key, const char *value) { }
void xpc_dictionary_set_uint64(xpc_object_t dictionary, const char *key, uint64_t value) { }
void xpc_dictionary_set_value(xpc_object_t dictionary, const char *key, xpc_object_t value) { }
size_t xpc_array_get_count(xpc_object_t array) { return 0; }
bool xpc_array_apply(xpc_object_t array, xpc_array_applier_t applier) { return true; }
const char *xpc_string_get_string_ptr(xpc_object_t string) { return NULL; }
size_t xpc_string_get_length(xpc_object_t string) { return 0; }

xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t queue, uint64_t flags) { return NULL; }
void xpc_connection_set_event_handler(xpc_connection_t connection, xpc_handler_t handler) { }
void xpc_connection_resume(xpc_connection_t connection) { }
void xpc_connection_cancel(xpc_connection_t connection) { }

xpc_object_t
xpc_connection_send_message_with_reply_sync(xpc_connection_t connection, xpc_object_t message)
{
	return XPC_ERROR_CONNECTION_INVALID;
}

xpc_pipe_t xpc_pipe_create(const char *name, uint64_t flags) { return NULL; }
void xpc_pipe_invalidate(xpc_pipe_t pipe) { }

int
xpc_pipe_routine(xpc_pipe_t pipe, xpc_object_t request, xpc_object_t *reply)
{
	*reply = NULL;
	return ECONNREFUSED;
}

int xpc_event_publisher_fire_noboost(xpc_event_publisher_t publisher, uint64_t token, xpc_object_t payload) { return ECONNREFUSED; }
bool xpc_get_service_identifier_for_token(uint64_t token, event_name_t name) { return false; }

/* ---- launchd ---- */

kern_return_t
bootstrap_look_up2(mach_port_t bp, const name_t service_name, mach_port_t *sp, pid_t target_pid, uint64_t flags)
{
	*sp = MACH_PORT_NULL;
	return BOOTSTRAP_UNKNOWN_SERVICE;
}

kern_return_t
bootstrap_look_up(mach_port_t bp, const name_t service_name, mach_port_t *sp)
{
	return bootstrap_look_up2(bp, service_name, sp, 0, 0);
}

kern_return_t
bootstrap_check_in(mach_port_t bp, const name_t service_name, mach_port_t *sp)
{
	return bootstrap_look_up2(bp, service_name, sp, 0, 0);
}

kern_return_t
bootstrap_register(mach_port_t bp, name_t service_name, mach_port_t sp)
{
	return BOOTSTRAP_NOT_PRIVILEGED;
}

kern_return_t
bootstrap_parent(mach_port_t bp, mach_port_t *parent_port)
{
	*parent_port = MACH_PORT_NULL;
	return BOOTSTRAP_NOT_PRIVILEGED;
}

const char *
bootstrap_strerror(kern_return_t r)
{
	switch (r) {
	case BOOTSTRAP_SUCCESS: return "Success";
	case BOOTSTRAP_NOT_PRIVILEGED: return "Permission denied";
	case BOOTSTRAP_NAME_IN_USE:
	case BOOTSTRAP_SERVICE_ACTIVE: return "Service name already exists";
	case BOOTSTRAP_UNKNOWN_SERVICE: return "Unknown service name";
	case BOOTSTRAP_BAD_COUNT: return "Too many lookups were requested in one request";
	case BOOTSTRAP_NO_MEMORY: return "Out of memory";
	default: return mach_error_string(r);
	}
}

vproc_err_t
vproc_swap_integer(vproc_t vp, vproc_gsk_t key, int64_t *inval, int64_t *outval)
{
	return (vproc_err_t)vproc_swap_integer;         /* any pointer is an error */
}
