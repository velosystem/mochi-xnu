/* Mochi: the sizes of the DNS protocol (RFC 1035). libresolv is not part of this system. */
#ifndef _ARPA_NAMESER_H_
#define _ARPA_NAMESER_H_
#include <sys/types.h>
#include <sys/cdefs.h>
#define NS_PACKETSZ	512
#define NS_MAXDNAME	1025
#define NS_MAXCDNAME	255
#define NS_MAXLABEL	63
#define NS_HFIXEDSZ	12
#define NS_QFIXEDSZ	4
#define NS_RRFIXEDSZ	10
#define NS_INT32SZ	4
#define NS_INT16SZ	2
#define NS_INT8SZ	1
#define NS_INADDRSZ	4
#define NS_IN6ADDRSZ	16
#define NS_CMPRSFLGS	0xc0
#define NS_DEFAULTPORT	53
#define NS_GET16(s, cp) do { \
	const u_char *t_cp = (const u_char *)(cp); \
	(s) = ((u_int16_t)t_cp[0] << 8) | (u_int16_t)t_cp[1]; \
	(cp) += NS_INT16SZ; \
} while (0)
#define NS_GET32(l, cp) do { \
	const u_char *t_cp = (const u_char *)(cp); \
	(l) = ((u_int32_t)t_cp[0] << 24) | ((u_int32_t)t_cp[1] << 16) | ((u_int32_t)t_cp[2] << 8) | (u_int32_t)t_cp[3]; \
	(cp) += NS_INT32SZ; \
} while (0)
#define NS_PUT16(s, cp) do { \
	u_int16_t t_s = (u_int16_t)(s); u_char *t_cp = (u_char *)(cp); \
	*t_cp++ = t_s >> 8; *t_cp = t_s; \
	(cp) += NS_INT16SZ; \
} while (0)
#define NS_PUT32(l, cp) do { \
	u_int32_t t_l = (u_int32_t)(l); u_char *t_cp = (u_char *)(cp); \
	*t_cp++ = t_l >> 24; *t_cp++ = t_l >> 16; *t_cp++ = t_l >> 8; *t_cp = t_l; \
	(cp) += NS_INT32SZ; \
} while (0)
#endif
