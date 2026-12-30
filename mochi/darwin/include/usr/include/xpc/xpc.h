/*
 * Mochi: the part of XPC's interface that libSystem needs to compile. XPC is not
 * public, and libxpc is a stand-in: no objects exist and no service answers.
 */
#ifndef __XPC_H__
#define __XPC_H__

#include <os/object.h>
#include <mach/mach.h>
#include <stdbool.h>
#include <stdint.h>
#include <uuid/uuid.h>
#include <sys/types.h>
#include <dispatch/dispatch.h>

__BEGIN_DECLS

typedef void *xpc_object_t;
typedef void *xpc_connection_t;
typedef void *xpc_event_publisher_t;
typedef const struct _xpc_type_s *xpc_type_t;
struct _xpc_type_s { long opaque[8]; };
struct _xpc_dictionary_s { long opaque[8]; };
extern const struct _xpc_type_s _xpc_type_dictionary, _xpc_type_error, _xpc_type_array, _xpc_type_string, _xpc_type_bool, _xpc_type_int64;
extern const struct _xpc_bool_s { long opaque[8]; } _xpc_bool_true, _xpc_bool_false;
#define XPC_BOOL_TRUE ((xpc_object_t)&_xpc_bool_true)
#define XPC_BOOL_FALSE ((xpc_object_t)&_xpc_bool_false)
extern const struct _xpc_dictionary_s _xpc_error_connection_invalid;
#define XPC_TYPE_DICTIONARY (&_xpc_type_dictionary)
#define XPC_TYPE_ARRAY (&_xpc_type_array)
#define XPC_TYPE_STRING (&_xpc_type_string)
#define XPC_TYPE_BOOL (&_xpc_type_bool)
#define XPC_ARRAY_APPEND ((size_t)-1)
#define XPC_TYPE_ERROR (&_xpc_type_error)
#define XPC_ERROR_CONNECTION_INVALID ((xpc_object_t)&_xpc_error_connection_invalid)

xpc_object_t xpc_retain(xpc_object_t object);
void xpc_release(xpc_object_t object);
xpc_type_t xpc_get_type(xpc_object_t object);
xpc_object_t xpc_dictionary_create(const char *const *keys, const xpc_object_t *values, size_t count);
bool xpc_dictionary_get_bool(xpc_object_t dictionary, const char *key);
const char *xpc_dictionary_get_string(xpc_object_t dictionary, const char *key);
int64_t xpc_dictionary_get_int64(xpc_object_t dictionary, const char *key);
uint64_t xpc_dictionary_get_uint64(xpc_object_t dictionary, const char *key);
xpc_object_t xpc_dictionary_get_value(xpc_object_t dictionary, const char *key);
void xpc_dictionary_set_string(xpc_object_t dictionary, const char *key, const char *value);
void xpc_dictionary_set_uint64(xpc_object_t dictionary, const char *key, uint64_t value);
size_t xpc_array_get_count(xpc_object_t array);
const char *xpc_string_get_string_ptr(xpc_object_t string);
size_t xpc_string_get_length(xpc_object_t string);
bool xpc_bool_get_value(xpc_object_t object);
xpc_object_t xpc_dictionary_create_empty(void);
void xpc_dictionary_set_value(xpc_object_t dictionary, const char *key, xpc_object_t value);
xpc_object_t xpc_string_create(const char *string);
xpc_object_t xpc_int64_create(int64_t value);
xpc_object_t xpc_uint64_create(uint64_t value);
xpc_object_t xpc_date_create(int64_t interval);
xpc_object_t xpc_null_create(void);
xpc_object_t xpc_uuid_create(const uuid_t uuid);
xpc_object_t xpc_data_create(const void *bytes, size_t length);
#define XPC_CONNECTION_MACH_SERVICE_PRIVILEGED (1 << 1)
xpc_connection_t xpc_connection_create_mach_service(const char *name, dispatch_queue_t queue, uint64_t flags);
void xpc_connection_resume(xpc_connection_t connection);
void xpc_connection_cancel(xpc_connection_t connection);
xpc_object_t xpc_connection_send_message_with_reply_sync(xpc_connection_t connection, xpc_object_t message);
#ifdef __BLOCKS__
typedef void (^xpc_handler_t)(xpc_object_t object);
void xpc_connection_set_event_handler(xpc_connection_t connection, xpc_handler_t handler);
typedef bool (^xpc_array_applier_t)(size_t index, xpc_object_t value);
bool xpc_array_apply(xpc_object_t array, xpc_array_applier_t applier);
#endif

__END_DECLS

#endif
