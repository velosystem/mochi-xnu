/* Mochi: launchd's old client interface, as far as libdyld uses it. */
#ifndef _VPROC_PRIVATE_H_
#define _VPROC_PRIVATE_H_
#include <stdint.h>
#include <sys/cdefs.h>
__BEGIN_DECLS
typedef void *vproc_t;
typedef void *vproc_err_t;
typedef enum { VPROC_GSK_IS_MANAGED = 6 } vproc_gsk_t;
vproc_err_t vproc_swap_integer(vproc_t vp, vproc_gsk_t key, int64_t *inval, int64_t *outval);
__END_DECLS
#endif
