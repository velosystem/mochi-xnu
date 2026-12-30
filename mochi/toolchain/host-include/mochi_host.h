/* Host shim: the handful of Darwin libc/libmacho bits XNU's SETUP tools use. */
#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <byteswap.h>
#include <sys/types.h>
#include <sys/sendfile.h>
#include <sys/stat.h>
#define OSSwapInt32(x) bswap_32(x)
#ifndef __unused
#define __unused __attribute__((unused))
#endif
#define COPYFILE_DATA 1
static inline int
fcopyfile(int s, int d, void *st, int flags)
{
	struct stat sb; char buf[65536]; ssize_t n;
	(void)st; (void)flags;
	if (fstat(s, &sb)) return -1;
	while ((n = read(s, buf, sizeof buf)) > 0)
		if (write(d, buf, n) != n) return -1;
	return n < 0 ? -1 : 0;
}
static inline size_t
mochi_strlcpy(char *d, const char *s, size_t n) { snprintf(d, n, "%s", s); return strlen(s); }
static inline size_t
mochi_strlcat(char *d, const char *s, size_t n) { size_t l = strnlen(d, n); return l + mochi_strlcpy(d + l, s, n - l); }
#define strlcpy mochi_strlcpy
#define strlcat mochi_strlcat
#define getprogname() program_invocation_short_name
#define setprogname(x) ((void)(x))
#define __private_extern__ __attribute__((visibility("hidden")))
typedef uintptr_t vm_offset_t; typedef uintptr_t vm_size_t;
#ifndef TRUE
#define TRUE 1
#define FALSE 0
#endif
/* installfile only ever gets octal modes */
static inline void *setmode(const char *s) { mode_t *m = malloc(sizeof *m); *m = strtol(s, NULL, 8); return m; }
static inline mode_t getmode(const void *set, mode_t old) { (void)old; return *(const mode_t *)set; }
static inline uint32_t mochi_adler32(uint32_t a, const void *p, int n)
{ const uint8_t *b = p; uint32_t s1 = a & 0xffff, s2 = a >> 16; while (n--) { s1 = (s1 + *b++) % 65521; s2 = (s2 + s1) % 65521; } return s2 << 16 | s1; }
#define mach_vm_round_page(x) (((x) + 4095ULL) & ~4095ULL)
