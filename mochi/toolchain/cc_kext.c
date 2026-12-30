/* The subset of compiler-rt's kext builtins that XNU links against. */
typedef unsigned __int128 u128;
typedef __int128 s128;

u128
__udivmodti4(u128 n, u128 d, u128 *rem)
{
	u128 q = 0, r = 0;
	for (int i = 127; i >= 0; i--) {
		r = (r << 1) | ((n >> i) & 1);
		if (r >= d) {
			r -= d;
			q |= (u128)1 << i;
		}
	}
	if (rem) {
		*rem = r;
	}
	return q;
}
u128 __udivti3(u128 a, u128 b) { return __udivmodti4(a, b, 0); }
u128 __umodti3(u128 a, u128 b) { u128 r; __udivmodti4(a, b, &r); return r; }
s128
__divti3(s128 a, s128 b)
{
	u128 q = __udivmodti4(a < 0 ? -(u128)a : (u128)a, b < 0 ? -(u128)b : (u128)b, 0);
	return (a < 0) != (b < 0) ? -(s128)q : (s128)q;
}
s128
__modti3(s128 a, s128 b)
{
	u128 r;
	__udivmodti4(a < 0 ? -(u128)a : (u128)a, b < 0 ? -(u128)b : (u128)b, &r);
	return a < 0 ? -(s128)r : (s128)r;
}

/* No PGO runtime, and the kernel never runs static destructors. */
typedef unsigned long long u64;
u64 __llvm_profile_get_size_for_buffer_internal(void) { return 0; }
int __llvm_profile_write_buffer_internal(void) { return -1; }
int __cxa_atexit(void (*f)(void *), void *a, void *d) { (void)f; (void)a; (void)d; return 0; }
