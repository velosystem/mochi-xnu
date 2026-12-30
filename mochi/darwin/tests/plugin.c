/* Loaded by dyntest with dlopen(). */
#include <stdlib.h>
static int loaded;
__thread int plugin_tls = 7;
__attribute__((constructor)) static void init(void) { loaded = 1; }
int plugin_answer(void) { return loaded ? 40 + (plugin_tls++ - 5) : -1; }
