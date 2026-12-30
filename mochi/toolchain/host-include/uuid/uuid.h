#pragma once
static inline void uuid_generate(uint8_t *u) { FILE *f = fopen("/dev/urandom", "r"); if (fread(u, 1, 16, f) != 16) abort(); fclose(f); }
