/* Mochi: per-thread switching of W^X mappings only exists on Apple silicon. */
#ifndef OS_THREAD_SELF_RESTRICT_H
#define OS_THREAD_SELF_RESTRICT_H
#include <stdbool.h>
#define __ALWAYS __attribute__((__always_inline__)) static __inline__
__ALWAYS bool os_thread_self_restrict_rwx_is_supported(void) { return false; }
__ALWAYS void os_thread_self_restrict_rwx_to_rw(void) { }
__ALWAYS void os_thread_self_restrict_rwx_to_rx(void) { }
#undef __ALWAYS
#endif
