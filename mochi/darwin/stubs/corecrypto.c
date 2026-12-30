/*
 * Mochi: stand-in for the closed libcorecrypto: digests and random numbers, which
 * is what libSystem and dyld need. The digests are the kernel's, out of
 * libkern/mochi/mochi_crypto.c; the random numbers come from the kernel, too.
 * There are no ciphers. None of this has had a security review.
 */
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <sys/param.h>
#include <sys/random.h>
#include <libkern/OSByteOrder.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/ccrng.h>
#include <corecrypto/ccsha1.h>
#include <corecrypto/ccsha2.h>

void
cc_clear(size_t len, void *dst)
{
	memset_s(dst, len, 0, len);
}

#include "digests.inc"

void
ccdigest_init(const struct ccdigest_info *di, ccdigest_ctx_t ctx)
{
	digest_init(di, ctx);
}

void
ccdigest_update(const struct ccdigest_info *di, ccdigest_ctx_t ctx, size_t len, const void *data)
{
	digest_update(di, ctx, len, data);
}

void
ccdigest(const struct ccdigest_info *di, size_t len, const void *data, void *digest)
{
	digest_oneshot(di, len, data, digest);
}

const struct ccdigest_info *ccmd5_di(void) { return &mochi_md5; }
const struct ccdigest_info *ccsha1_di(void) { return &mochi_sha1; }
const struct ccdigest_info *ccsha256_di(void) { return &mochi_sha256; }
const struct ccdigest_info *ccsha384_di(void) { return &mochi_sha384; }
const struct ccdigest_info *ccsha512_di(void) { return &mochi_sha512; }

#ifndef BUILDING_DYLD
static int
rng_generate(struct ccrng_state *rng, size_t len, void *out)
{
	(void)rng;
	for (uint8_t *p = out; len > 0;) {
		size_t n = MIN(len, 256);       /* the most that getentropy() gives */
		if (getentropy(p, n) != 0) {
			return errno;
		}
		p += n;
		len -= n;
	}
	return 0;
}

struct ccrng_state *
ccrng(int *error)
{
	static struct ccrng_state rng = { .generate = rng_generate };
	if (error) {
		*error = 0;
	}
	return &rng;
}

int
ccrng_uniform(struct ccrng_state *rng, uint64_t bound, uint64_t *rand)
{
	uint64_t r, min;
	int e;

	if (bound == 0) {
		return EINVAL;
	}
	min = -bound % bound;           /* below it, some remainders would be likelier */
	do {
		if ((e = ccrng_generate(rng, sizeof(r), &r)) != 0) {
			return e;
		}
	} while (r < min);
	*rand = r % bound;
	return 0;
}
#endif

#ifndef BUILDING_DYLD
/* fork() calls these; there is no state to protect */
void cc_atfork_prepare(void) { }
void cc_atfork_parent(void) { }
void cc_atfork_child(void) { }
#endif
