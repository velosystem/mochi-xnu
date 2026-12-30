/*
 * Mochi: open replacement for Apple's corecrypto kext.
 *
 * XNU gets all of its cryptography through g_crypto_funcs and a PRNG
 * registered by the corecrypto kext, which is not open source. This file
 * provides what a running system needs:
 *
 *   - MD5, SHA-1, SHA-256, SHA-384, SHA-512 and HMAC over them
 *   - a ChaCha20 generator with fast key erasure, reseeded from XNU's
 *     entropy pool
 *
 * AES, DES, ChaCha20-Poly1305 and RSA are NOT provided. Their entry points
 * return an error, so IPsec, encrypted swap and Kerberos do not work.
 *
 * None of this has had a security review.
 */
#include <string.h>
#include <stdbool.h>
#include <sys/types.h>
#include <kern/startup.h>
#include <kern/simple_lock.h>
#include <kern/locks.h>
#include <machine/machine_routines.h>
#include <libkern/OSByteOrder.h>
#include <libkern/crypto/register_crypto.h>
#include <corecrypto/ccdigest.h>
#include <corecrypto/cchmac.h>
#include <corecrypto/cckprng.h>
#include <corecrypto/ccmode.h>
#include <corecrypto/ccrng.h>
#include <prng/random.h>
#include <libkern/libkern.h>
#include <sys/param.h>

extern void read_random(void *buffer, u_int numbytes);

/* ---- Digests ----------------------------------------------------------- */

#define ROL32(x, n) (((x) << (n)) | ((x) >> (32 - (n))))
#define ROR32(x, n) (((x) >> (n)) | ((x) << (32 - (n))))
#define ROR64(x, n) (((x) >> (n)) | ((x) << (64 - (n))))

static inline uint32_t
be32(const uint8_t *p)
{
	return OSReadBigInt32(p, 0);
}

static const uint32_t md5_k[64] = {
	0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
	0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
	0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
	0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
	0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
	0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
	0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
	0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391,
};
static const uint8_t md5_r[16] = { 7, 12, 17, 22, 5, 9, 14, 20, 4, 11, 16, 23, 6, 10, 15, 21 };

static void
md5_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
	uint32_t *h = ccdigest_u32(state);
	const uint8_t *p = data;

	for (; nblocks; nblocks--, p += 64) {
		uint32_t a = h[0], b = h[1], c = h[2], d = h[3];
		for (int i = 0; i < 64; i++) {
			uint32_t f, t;
			int g;
			switch (i >> 4) {
			case 0: f = (b & c) | (~b & d); g = i; break;
			case 1: f = (d & b) | (~d & c); g = (5 * i + 1) & 15; break;
			case 2: f = b ^ c ^ d; g = (3 * i + 5) & 15; break;
			default: f = c ^ (b | ~d); g = (7 * i) & 15; break;
			}
			t = d;
			d = c;
			c = b;
			f += a + md5_k[i] + OSReadLittleInt32(p, 4 * g);
			b += ROL32(f, md5_r[((i >> 4) << 2) | (i & 3)]);
			a = t;
		}
		h[0] += a; h[1] += b; h[2] += c; h[3] += d;
	}
}

static void
sha1_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
	uint32_t *h = ccdigest_u32(state), w[80];
	const uint8_t *p = data;

	for (; nblocks; nblocks--, p += 64) {
		uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
		for (int i = 0; i < 16; i++) {
			w[i] = be32(p + 4 * i);
		}
		for (int i = 16; i < 80; i++) {
			w[i] = ROL32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
		}
		for (int i = 0; i < 80; i++) {
			uint32_t f, k, t;
			if (i < 20) {
				f = (b & c) | (~b & d); k = 0x5a827999;
			} else if (i < 40) {
				f = b ^ c ^ d; k = 0x6ed9eba1;
			} else if (i < 60) {
				f = (b & c) | (b & d) | (c & d); k = 0x8f1bbcdc;
			} else {
				f = b ^ c ^ d; k = 0xca62c1d6;
			}
			t = ROL32(a, 5) + f + e + k + w[i];
			e = d; d = c; c = ROL32(b, 30); b = a; a = t;
		}
		h[0] += a; h[1] += b; h[2] += c; h[3] += d; h[4] += e;
	}
}

/* The SHA-256 constants are the upper halves of the first 64 SHA-512 ones. */
static const uint64_t sha512_k[80] = {
	0x428a2f98d728ae22, 0x7137449123ef65cd, 0xb5c0fbcfec4d3b2f, 0xe9b5dba58189dbbc,
	0x3956c25bf348b538, 0x59f111f1b605d019, 0x923f82a4af194f9b, 0xab1c5ed5da6d8118,
	0xd807aa98a3030242, 0x12835b0145706fbe, 0x243185be4ee4b28c, 0x550c7dc3d5ffb4e2,
	0x72be5d74f27b896f, 0x80deb1fe3b1696b1, 0x9bdc06a725c71235, 0xc19bf174cf692694,
	0xe49b69c19ef14ad2, 0xefbe4786384f25e3, 0x0fc19dc68b8cd5b5, 0x240ca1cc77ac9c65,
	0x2de92c6f592b0275, 0x4a7484aa6ea6e483, 0x5cb0a9dcbd41fbd4, 0x76f988da831153b5,
	0x983e5152ee66dfab, 0xa831c66d2db43210, 0xb00327c898fb213f, 0xbf597fc7beef0ee4,
	0xc6e00bf33da88fc2, 0xd5a79147930aa725, 0x06ca6351e003826f, 0x142929670a0e6e70,
	0x27b70a8546d22ffc, 0x2e1b21385c26c926, 0x4d2c6dfc5ac42aed, 0x53380d139d95b3df,
	0x650a73548baf63de, 0x766a0abb3c77b2a8, 0x81c2c92e47edaee6, 0x92722c851482353b,
	0xa2bfe8a14cf10364, 0xa81a664bbc423001, 0xc24b8b70d0f89791, 0xc76c51a30654be30,
	0xd192e819d6ef5218, 0xd69906245565a910, 0xf40e35855771202a, 0x106aa07032bbd1b8,
	0x19a4c116b8d2d0c8, 0x1e376c085141ab53, 0x2748774cdf8eeb99, 0x34b0bcb5e19b48a8,
	0x391c0cb3c5c95a63, 0x4ed8aa4ae3418acb, 0x5b9cca4f7763e373, 0x682e6ff3d6b2b8a3,
	0x748f82ee5defb2fc, 0x78a5636f43172f60, 0x84c87814a1f0ab72, 0x8cc702081a6439ec,
	0x90befffa23631e28, 0xa4506cebde82bde9, 0xbef9a3f7b2c67915, 0xc67178f2e372532b,
	0xca273eceea26619c, 0xd186b8c721c0c207, 0xeada7dd6cde0eb1e, 0xf57d4f7fee6ed178,
	0x06f067aa72176fba, 0x0a637dc5a2c898a6, 0x113f9804bef90dae, 0x1b710b35131c471b,
	0x28db77f523047d84, 0x32caab7b40c72493, 0x3c9ebe0a15c9bebc, 0x431d67c49c100d4c,
	0x4cc5d4becb3e42b6, 0x597f299cfc657e2a, 0x5fcb6fab3ad6faec, 0x6c44198c4a475817,
};

#define SHA2_ROUNDS(T, H, W, N, K, S0, S1) do {                                \
	T a = H[0], b = H[1], c = H[2], d = H[3];                              \
	T e = H[4], f = H[5], g = H[6], j = H[7];                              \
	for (int i = 0; i < N; i++) {                                          \
	        T t1 = j + S1(e) + ((e & f) ^ (~e & g)) + K + W[i];            \
	        T t2 = S0(a) + ((a & b) ^ (a & c) ^ (b & c));                  \
	        j = g; g = f; f = e; e = d + t1;                               \
	        d = c; c = b; b = a; a = t1 + t2;                              \
	}                                                                      \
	H[0] += a; H[1] += b; H[2] += c; H[3] += d;                            \
	H[4] += e; H[5] += f; H[6] += g; H[7] += j;                            \
} while (0)

#define S256_0(x) (ROR32(x, 2) ^ ROR32(x, 13) ^ ROR32(x, 22))
#define S256_1(x) (ROR32(x, 6) ^ ROR32(x, 11) ^ ROR32(x, 25))
#define S512_0(x) (ROR64(x, 28) ^ ROR64(x, 34) ^ ROR64(x, 39))
#define S512_1(x) (ROR64(x, 14) ^ ROR64(x, 18) ^ ROR64(x, 41))

static void
sha256_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
	uint32_t *h = ccdigest_u32(state), w[64];
	const uint8_t *p = data;

	for (; nblocks; nblocks--, p += 64) {
		for (int i = 0; i < 16; i++) {
			w[i] = be32(p + 4 * i);
		}
		for (int i = 16; i < 64; i++) {
			uint32_t x = w[i - 15], y = w[i - 2];
			w[i] = w[i - 16] + w[i - 7] +
			    (ROR32(x, 7) ^ ROR32(x, 18) ^ (x >> 3)) +
			    (ROR32(y, 17) ^ ROR32(y, 19) ^ (y >> 10));
		}
		SHA2_ROUNDS(uint32_t, h, w, 64, (uint32_t)(sha512_k[i] >> 32), S256_0, S256_1);
	}
}

static void
sha512_compress(ccdigest_state_t state, size_t nblocks, const void *data)
{
	uint64_t *h = ccdigest_u64(state), w[80];
	const uint8_t *p = data;

	for (; nblocks; nblocks--, p += 128) {
		for (int i = 0; i < 16; i++) {
			w[i] = OSReadBigInt64(p, 8 * i);
		}
		for (int i = 16; i < 80; i++) {
			uint64_t x = w[i - 15], y = w[i - 2];
			w[i] = w[i - 16] + w[i - 7] +
			    (ROR64(x, 1) ^ ROR64(x, 8) ^ (x >> 7)) +
			    (ROR64(y, 19) ^ ROR64(y, 61) ^ (y >> 6));
		}
		SHA2_ROUNDS(uint64_t, h, w, 80, sha512_k[i], S512_0, S512_1);
	}
}

static void
digest_final(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned char *digest)
{
	const size_t bs = di->block_size, lenbytes = (bs == 128) ? 16 : 8;
	const bool little = (di->output_size == 16);    /* MD5 */
	uint8_t *data = ccdigest_data(di, ctx);
	unsigned int num = ccdigest_num(di, ctx);
	uint64_t nbits = ccdigest_nbits(di, ctx) + (uint64_t)num * 8;

	data[num++] = 0x80;
	if (num > bs - lenbytes) {
		memset(data + num, 0, bs - num);
		di->compress(ccdigest_state(di, ctx), 1, data);
		num = 0;
	}
	memset(data + num, 0, bs - num);
	if (little) {
		OSWriteLittleInt64(data, bs - 8, nbits);
	} else {
		OSWriteBigInt64(data, bs - 8, nbits);
	}
	di->compress(ccdigest_state(di, ctx), 1, data);

	for (size_t i = 0; i < di->output_size; i++) {
		if (little) {
			digest[i] = (uint8_t)(ccdigest_state_u32(di, ctx)[i / 4] >> (8 * (i & 3)));
		} else if (bs == 64) {
			digest[i] = (uint8_t)(ccdigest_state_u32(di, ctx)[i / 4] >> (24 - 8 * (i & 3)));
		} else {
			digest[i] = (uint8_t)(ccdigest_state_u64(di, ctx)[i / 8] >> (56 - 8 * (i & 7)));
		}
	}
}

static const uint32_t sha1_iv[5] = { 0x67452301, 0xefcdab89, 0x98badcfe, 0x10325476, 0xc3d2e1f0 };
static const uint32_t sha256_iv[8] = {
	0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19
};
static const uint64_t sha384_iv[8] = {
	0xcbbb9d5dc1059ed8, 0x629a292a367cd507, 0x9159015a3070dd17, 0x152fecd8f70e5939,
	0x67332667ffc00b31, 0x8eb44a8768581511, 0xdb0c2e0d64f98fa7, 0x47b5481dbefa4fa4
};
static const uint64_t sha512_iv[8] = {
	0x6a09e667f3bcc908, 0xbb67ae8584caa73b, 0x3c6ef372fe94f82b, 0xa54ff53a5f1d36f1,
	0x510e527fade682d1, 0x9b05688c2b3e6c1f, 0x1f83d9abfb41bd6b, 0x5be0cd19137e2179
};

#define DIGEST(name, out, st, blk, iv, fn)                                     \
	static const struct ccdigest_info name = {                             \
	        .output_size = out, .state_size = st, .block_size = blk,       \
	        .initial_state = iv, .compress = fn, .final = digest_final,    \
	}
DIGEST(mochi_md5, 16, 16, 64, sha1_iv, md5_compress);
DIGEST(mochi_sha1, 20, 20, 64, sha1_iv, sha1_compress);
DIGEST(mochi_sha256, 32, 32, 64, sha256_iv, sha256_compress);
DIGEST(mochi_sha384, 48, 64, 128, sha384_iv, sha512_compress);
DIGEST(mochi_sha512, 64, 64, 128, sha512_iv, sha512_compress);

static void
digest_init(const struct ccdigest_info *di, ccdigest_ctx_t ctx)
{
	memcpy(ccdigest_state(di, ctx), di->initial_state, di->state_size);
	ccdigest_nbits(di, ctx) = 0;
	ccdigest_num(di, ctx) = 0;
}

static void
digest_update(const struct ccdigest_info *di, ccdigest_ctx_t ctx, unsigned long len, const void *in)
{
	const size_t bs = di->block_size;
	const uint8_t *p = in;

	while (len > 0) {
		unsigned int num = ccdigest_num(di, ctx);
		if (num == 0 && len >= bs) {
			size_t n = len / bs;
			di->compress(ccdigest_state(di, ctx), n, p);
			ccdigest_nbits(di, ctx) += (uint64_t)n * bs * 8;
			p += n * bs;
			len -= n * bs;
			continue;
		}
		size_t n = MIN(bs - num, len);
		memcpy(ccdigest_data(di, ctx) + num, p, n);
		p += n;
		len -= n;
		num += n;
		if (num == bs) {
			di->compress(ccdigest_state(di, ctx), 1, ccdigest_data(di, ctx));
			ccdigest_nbits(di, ctx) += bs * 8;
			num = 0;
		}
		ccdigest_num(di, ctx) = num;
	}
}

static void
digest_final_v(const struct ccdigest_info *di, ccdigest_ctx_t ctx, void *digest)
{
	di->final(di, ctx, digest);
}

static void
digest_oneshot(const struct ccdigest_info *di, unsigned long len, const void *data, void *digest)
{
	ccdigest_di_decl(di, ctx);
	digest_init(di, ctx);
	digest_update(di, ctx, len, data);
	di->final(di, ctx, digest);
	ccdigest_di_clear(di, ctx);
}

/* ---- HMAC -------------------------------------------------------------- */

static void
hmac_init(const struct ccdigest_info *di, cchmac_ctx_t hc, unsigned long key_len, const void *key)
{
	ccdigest_ctx_t ctx = cchmac_digest_ctx(di, hc);
	uint8_t pad[128];

	memset(pad, 0, sizeof(pad));
	if (key_len > di->block_size) {
		digest_init(di, ctx);
		digest_update(di, ctx, key_len, key);
		di->final(di, ctx, pad);
	} else {
		memcpy(pad, key, key_len);
	}
	for (size_t i = 0; i < di->block_size; i++) {
		pad[i] ^= 0x5c;
	}
	memcpy(cchmac_ostate(di, hc), di->initial_state, di->state_size);
	di->compress(cchmac_ostate(di, hc), 1, pad);
	for (size_t i = 0; i < di->block_size; i++) {
		pad[i] ^= 0x5c ^ 0x36;
	}
	digest_init(di, ctx);
	digest_update(di, ctx, di->block_size, pad);
	cc_clear(sizeof(pad), pad);
}

static void
hmac_update(const struct ccdigest_info *di, cchmac_ctx_t hc, unsigned long len, const void *data)
{
	digest_update(di, cchmac_digest_ctx(di, hc), len, data);
}

static void
hmac_final(const struct ccdigest_info *di, cchmac_ctx_t hc, unsigned char *mac)
{
	ccdigest_ctx_t ctx = cchmac_digest_ctx(di, hc);
	uint8_t inner[64];

	di->final(di, ctx, inner);
	memcpy(ccdigest_state(di, ctx), cchmac_ostate(di, hc), di->state_size);
	ccdigest_nbits(di, ctx) = di->block_size * 8;
	ccdigest_num(di, ctx) = 0;
	digest_update(di, ctx, di->output_size, inner);
	di->final(di, ctx, mac);
	cc_clear(sizeof(inner), inner);
}

static void
hmac_oneshot(const struct ccdigest_info *di, unsigned long key_len, const void *key,
    unsigned long len, const void *data, unsigned char *mac)
{
	cchmac_di_decl(di, hc);
	hmac_init(di, hc, key_len, key);
	hmac_update(di, hc, len, data);
	hmac_final(di, hc, mac);
	cchmac_di_clear(di, hc);
}

/* ---- Random numbers ------------------------------------------------------ */

#define QR(a, b, c, d) do {                                                    \
	a += b; d = ROL32(d ^ a, 16); c += d; b = ROL32(b ^ c, 12);            \
	a += b; d = ROL32(d ^ a, 8);  c += d; b = ROL32(b ^ c, 7);             \
} while (0)

static void
chacha20_block(const uint32_t key[8], uint64_t counter, uint32_t out[16])
{
	uint32_t s[16] = {
		0x61707865, 0x3320646e, 0x79622d32, 0x6b206574,
		key[0], key[1], key[2], key[3], key[4], key[5], key[6], key[7],
		(uint32_t)counter, (uint32_t)(counter >> 32), 0, 0
	};
	uint32_t x[16];

	memcpy(x, s, sizeof(x));
	for (int i = 0; i < 10; i++) {
		QR(x[0], x[4], x[8], x[12]); QR(x[1], x[5], x[9], x[13]);
		QR(x[2], x[6], x[10], x[14]); QR(x[3], x[7], x[11], x[15]);
		QR(x[0], x[5], x[10], x[15]); QR(x[1], x[6], x[11], x[12]);
		QR(x[2], x[7], x[8], x[13]); QR(x[3], x[4], x[9], x[14]);
	}
	for (int i = 0; i < 16; i++) {
		out[i] = x[i] + s[i];
	}
}

/* Fills `out`, then replaces the key so that old output cannot be recovered. */
static void
drbg_generate(uint32_t key[8], void *out, size_t len)
{
	uint32_t block[16];
	uint64_t counter = 1;
	uint8_t *p = out;

	while (len > 0) {
		size_t n = MIN(len, sizeof(block));
		chacha20_block(key, counter++, block);
		memcpy(p, block, n);
		p += n;
		len -= n;
	}
	chacha20_block(key, 0, block);
	memcpy(key, block, 32);
	cc_clear(sizeof(block), block);
}

static struct {
	uint32_t           pool[8];             /* key that the others derive from */
	uint32_t           gen[MAX_CPUS][8];    /* one generator per CPU */
	uint32_t           gen_epoch[MAX_CPUS];
	uint32_t           epoch;
	cckprng_getentropy getentropy;
	void              *getentropy_arg;
} prng;
static LCK_GRP_DECLARE(mochi_prng_grp, "mochi_prng");
static LCK_SPIN_DECLARE(mochi_prng_lock, &mochi_prng_grp);

/* Call with the lock held. */
static void
prng_mix(size_t n, const void *data)
{
	ccdigest_di_decl(&mochi_sha256, ctx);
	digest_init(&mochi_sha256, ctx);
	digest_update(&mochi_sha256, ctx, sizeof(prng.pool), prng.pool);
	digest_update(&mochi_sha256, ctx, n, data);
	mochi_sha256.final(&mochi_sha256, ctx, (uint8_t *)prng.pool);
	ccdigest_di_clear(&mochi_sha256, ctx);
	prng.epoch++;
}

static void
prng_reseed(__unused struct cckprng_ctx *ctx, size_t n, const void *seed)
{
	boolean_t istate = ml_set_interrupts_enabled(FALSE);
	lck_spin_lock(&mochi_prng_lock);
	prng_mix(n, seed);
	lck_spin_unlock(&mochi_prng_lock);
	ml_set_interrupts_enabled(istate);
}

static void
prng_refresh(struct cckprng_ctx *ctx)
{
	uint8_t buf[64];
	size_t n = sizeof(buf);

	if (prng.getentropy && prng.getentropy(&n, buf, prng.getentropy_arg) > 0 && n > 0) {
		prng_reseed(ctx, MIN(n, sizeof(buf)), buf);
	}
	cc_clear(sizeof(buf), buf);
}

static void
prng_init_ge(struct cckprng_ctx *ctx, __unused unsigned max_ngens, size_t seed_n, const void *seed,
    size_t nonce_n, const void *nonce, cckprng_getentropy getentropy, void *arg)
{
	prng.getentropy = getentropy;
	prng.getentropy_arg = arg;
	prng_reseed(ctx, seed_n, seed);
	prng_reseed(ctx, nonce_n, nonce);
}

static void
prng_init(struct cckprng_ctx *ctx, size_t seed_n, const void *seed,
    size_t nonce_n, const void *nonce, cckprng_getentropy getentropy, void *arg)
{
	prng_init_ge(ctx, MAX_CPUS, seed_n, seed, nonce_n, nonce, getentropy, arg);
}

/* Call with interrupts disabled, so nothing else on this CPU uses the key. */
static void
prng_rekey(unsigned idx)
{
	uint32_t fresh[8];

	lck_spin_lock(&mochi_prng_lock);
	drbg_generate(prng.pool, fresh, sizeof(fresh));
	prng.gen_epoch[idx] = prng.epoch;
	lck_spin_unlock(&mochi_prng_lock);
	for (int i = 0; i < 8; i++) {
		prng.gen[idx][i] ^= fresh[i];
	}
	cc_clear(sizeof(fresh), fresh);
}

static void
prng_initgen(__unused struct cckprng_ctx *ctx, unsigned idx)
{
	boolean_t istate = ml_set_interrupts_enabled(FALSE);
	prng_rekey(idx);
	ml_set_interrupts_enabled(istate);
}

static void
prng_generate(__unused struct cckprng_ctx *ctx, unsigned idx, size_t n, void *out)
{
	uint8_t buf[CCKPRNG_GENERATE_MAX_NBYTES];

	/* `out` may fault, so fill a local buffer while interrupts are off. */
	while (n > 0) {
		size_t c = MIN(n, sizeof(buf));
		boolean_t istate = ml_set_interrupts_enabled(FALSE);
		if (prng.gen_epoch[idx] != prng.epoch) {
			prng_rekey(idx);
		}
		drbg_generate(prng.gen[idx], buf, c);
		ml_set_interrupts_enabled(istate);
		memcpy(out, buf, c);
		out = (uint8_t *)out + c;
		n -= c;
	}
	cc_clear(sizeof(buf), buf);
}

static const struct cckprng_funcs mochi_prng_funcs = {
	.init = prng_init,
	.initgen = prng_initgen,
	.reseed = prng_reseed,
	.refresh = prng_refresh,
	.generate = prng_generate,
	.init_with_getentropy = prng_init_ge,
};

static int
rng_generate(__unused struct ccrng_state *rng, size_t len, void *out)
{
	uint8_t *p = out;
	while (len > 0) {
		u_int n = (u_int)MIN(len, 4096);
		read_random(p, n);
		p += n;
		len -= n;
	}
	return 0;
}
static struct ccrng_state mochi_rng = { .generate = rng_generate };

static struct ccrng_state *
rng_get(int *error)
{
	if (error) {
		*error = 0;
	}
	return &mochi_rng;
}

/* Per-CPU generators for the kernel memory allocator: a bare ChaCha key. */
static size_t
kmem_rng_size(void)
{
	return 32;
}
static void
kmem_rng_init(crypto_random_ctx_t ctx)
{
	read_random(ctx, 32);
}
static void
kmem_rng_generate(crypto_random_ctx_t ctx, void *out, size_t n)
{
	drbg_generate(ctx, out, n);
}
static void
kmem_rng_uniform(crypto_random_ctx_t ctx, uint64_t bound, uint64_t *out)
{
	uint64_t r, min = bound ? -bound % bound : 0;   /* reject the biased range */
	do {
		drbg_generate(ctx, &r, sizeof(r));
	} while (r < min);
	*out = bound ? r % bound : 0;
}

/* ---- Not provided ---------------------------------------------------------- */

static int ecb_init_no(const struct ccmode_ecb *m, ccecb_ctx *c, size_t n, const void *k) { return -1; }
static int ecb_no(const ccecb_ctx *c, size_t n, const void *in, void *out) { return -1; }
static int cbc_init_no(const struct ccmode_cbc *m, cccbc_ctx *c, size_t n, const void *k) { return -1; }
static int cbc_no(const cccbc_ctx *c, cccbc_iv *iv, size_t n, const void *in, void *out) { return -1; }
static int xts_init_no(const struct ccmode_xts *m, ccxts_ctx *c, size_t n, const void *k, const void *t) { return -1; }
static void xts_sched_no(const struct ccmode_xts *m, ccxts_ctx *c, size_t n, const void *k, const void *t) { }
static int xts_tweak_no(const ccxts_ctx *c, ccxts_tweak *t, const void *iv) { return -1; }
static void *xts_no(const ccxts_ctx *c, ccxts_tweak *t, size_t n, const void *in, void *out) { return NULL; }
static int gcm_init_no(const struct ccmode_gcm *m, ccgcm_ctx *c, size_t n, const void *k) { return -1; }
static int gcm_iv_no(ccgcm_ctx *c, size_t n, const void *iv) { return -1; }
static int gcm_no(ccgcm_ctx *c, size_t n, const void *in, void *out) { return -1; }
static int gcm_fin_no(ccgcm_ctx *c, size_t n, void *tag) { return -1; }
static int gcm_reset_no(ccgcm_ctx *c) { return -1; }
static int gcm_init_iv_no(const struct ccmode_gcm *m, ccgcm_ctx *c, size_t n, const void *k, const void *iv) { return -1; }
static int gcm_inc_no(const struct ccmode_gcm *m, ccgcm_ctx *c, void *iv) { return -1; }
static int des_weak_no(void *key, unsigned long len) { return -1; }
static void des_parity_no(void *key, unsigned long len) { }
static size_t cts3_no(const struct ccmode_cbc *m, cccbc_ctx *k, cccbc_iv *iv, size_t n, const void *in, void *out) { return 0; }
static int rsa_pub_no(ccrsa_pub_ctx_t k, size_t en, const uint8_t *e, size_t mn, const uint8_t *m) { return -1; }
static int
rsa_verify_no(ccrsa_pub_ctx_t k, const uint8_t *oid, size_t dn, const uint8_t *d,
    size_t sn, const uint8_t *s, bool *valid)
{
	*valid = false;
	return -1;
}

static const struct ccmode_ecb no_ecb = { .size = 16, .block_size = 16, .init = ecb_init_no, .ecb = ecb_no };
static const struct ccmode_cbc no_cbc = { .size = 16, .block_size = 16, .init = cbc_init_no, .cbc = cbc_no };
static const struct ccmode_xts no_xts = {
	.size = 16, .tweak_size = 16, .block_size = 16,
	.init = xts_init_no, .key_sched = xts_sched_no, .set_tweak = xts_tweak_no, .xts = xts_no
};
static const struct ccmode_gcm no_gcm = {
	.size = 16, .block_size = 1, .init = gcm_init_no, .set_iv = gcm_iv_no,
	.gmac = gcm_iv_no, .gcm = gcm_no, .finalize = gcm_fin_no, .reset = gcm_reset_no
};

static const struct crypto_functions mochi_crypto = {
	.ccdigest_init_fn = digest_init,
	.ccdigest_update_fn = digest_update,
	.ccdigest_final_fn = digest_final_v,
	.ccdigest_fn = digest_oneshot,
	.ccmd5_di = &mochi_md5,
	.ccsha1_di = &mochi_sha1,
	.ccsha256_di = &mochi_sha256,
	.ccsha384_di = &mochi_sha384,
	.ccsha512_di = &mochi_sha512,
	.cchmac_init_fn = hmac_init,
	.cchmac_update_fn = hmac_update,
	.cchmac_final_fn = hmac_final,
	.cchmac_fn = hmac_oneshot,
	.ccrng_fn = rng_get,
	.random_generate_fn = kmem_rng_generate,
	.random_uniform_fn = kmem_rng_uniform,
	.random_kmem_ctx_size_fn = kmem_rng_size,
	.random_kmem_init_fn = kmem_rng_init,

	.ccaes_ecb_encrypt = &no_ecb, .ccaes_ecb_decrypt = &no_ecb,
	.ccaes_cbc_encrypt = &no_cbc, .ccaes_cbc_decrypt = &no_cbc,
	.ccaes_xts_encrypt = &no_xts, .ccaes_xts_decrypt = &no_xts,
	.ccaes_gcm_encrypt = &no_gcm, .ccaes_gcm_decrypt = &no_gcm,
	.ccgcm_init_with_iv_fn = gcm_init_iv_no, .ccgcm_inc_iv_fn = gcm_inc_no,
	.ccdes_ecb_encrypt = &no_ecb, .ccdes_ecb_decrypt = &no_ecb,
	.ccdes_cbc_encrypt = &no_cbc, .ccdes_cbc_decrypt = &no_cbc,
	.cctdes_ecb_encrypt = &no_ecb, .cctdes_ecb_decrypt = &no_ecb,
	.cctdes_cbc_encrypt = &no_cbc, .cctdes_cbc_decrypt = &no_cbc,
	.ccdes_key_is_weak_fn = des_weak_no, .ccdes_key_set_odd_parity_fn = des_parity_no,
	.ccpad_cts3_encrypt_fn = cts3_no, .ccpad_cts3_decrypt_fn = cts3_no,
	.ccrsa_make_pub_fn = rsa_pub_no, .ccrsa_verify_pkcs1v15_fn = rsa_verify_no,
};

/* ---- Known-answer tests and registration ----------------------------------- */

static void
check(const struct ccdigest_info *di, const char *name, const uint8_t expect[4])
{
	uint8_t out[64];
	digest_oneshot(di, 3, "abc", out);
	if (memcmp(out, expect, 4) != 0) {
		panic("mochi_crypto: %s self-test failed", name);
	}
}

static void
mochi_crypto_register(void)
{
	/* RFC 4231 test case 2, first bytes */
	static const uint8_t mac_expect[4] = { 0x5b, 0xdc, 0xc1, 0x46 };
	uint8_t mac[32];

	check(&mochi_md5, "MD5", (const uint8_t[]){ 0x90, 0x01, 0x50, 0x98 });
	check(&mochi_sha1, "SHA-1", (const uint8_t[]){ 0xa9, 0x99, 0x3e, 0x36 });
	check(&mochi_sha256, "SHA-256", (const uint8_t[]){ 0xba, 0x78, 0x16, 0xbf });
	check(&mochi_sha384, "SHA-384", (const uint8_t[]){ 0xcb, 0x00, 0x75, 0x3f });
	check(&mochi_sha512, "SHA-512", (const uint8_t[]){ 0xdd, 0xaf, 0x35, 0xa1 });
	hmac_oneshot(&mochi_sha256, 4, "Jefe", 28, "what do ya want for nothing?", mac);
	if (memcmp(mac, mac_expect, 4) != 0) {
		panic("mochi_crypto: HMAC self-test failed");
	}

	register_crypto_functions((crypto_functions_t)(uintptr_t)&mochi_crypto);
	/* The context is opaque to XNU. This generator keeps its own state. */
	register_and_init_prng((struct cckprng_ctx *)&prng, &mochi_prng_funcs);
}
STARTUP(SYSCTL, STARTUP_RANK_LAST, mochi_crypto_register);
