/* The narrower relatives of ffsll() and flsll(), missing from the published libplatform. */
#include <strings.h>
#undef ffs
#undef ffsl
#undef fls
#undef flsl
int ffs(int v) { return __builtin_ffs(v); }
int ffsl(long v) { return __builtin_ffsl(v); }
int fls(int v) { return v ? 32 - __builtin_clz(v) : 0; }
int flsl(long v) { return v ? 64 - __builtin_clzl(v) : 0; }
