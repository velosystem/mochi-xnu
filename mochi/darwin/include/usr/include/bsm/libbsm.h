/* Mochi: the audit token accessors of OpenBSM's libbsm, which is not part of this system. */
#ifndef _LIBBSM_H_
#define _LIBBSM_H_
#include <mach/message.h>
#include <sys/types.h>
static inline uid_t audit_token_to_auid(audit_token_t t) { return t.val[0]; }
static inline uid_t audit_token_to_euid(audit_token_t t) { return t.val[1]; }
static inline gid_t audit_token_to_egid(audit_token_t t) { return t.val[2]; }
static inline uid_t audit_token_to_ruid(audit_token_t t) { return t.val[3]; }
static inline gid_t audit_token_to_rgid(audit_token_t t) { return t.val[4]; }
static inline pid_t audit_token_to_pid(audit_token_t t) { return t.val[5]; }
static inline int   audit_token_to_pidversion(audit_token_t t) { return t.val[7]; }
#endif
