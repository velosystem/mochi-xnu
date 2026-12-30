/* Behind __builtin_available(): is the system at least this version? */
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <sys/sysctl.h>
#include <mach-o/loader.h>
#include <mach-o/dyld_priv.h>

bool
_availability_version_check(uint32_t count, dyld_build_version_t versions[])
{
	static uint32_t current;

	if (current == 0) {
		char text[32] = "", *p = text;
		size_t size = sizeof(text) - 1;
		uint32_t v[3] = { 0 };
		if (sysctlbyname("kern.osproductversion", text, &size, NULL, 0) == 0) {
			for (int i = 0; i < 3 && *p; i++, p += (*p == '.')) {
				v[i] = (uint32_t)strtoul(p, &p, 10);
			}
		}
		current = v[0] << 16 | v[1] << 8 | v[2];
	}
	for (uint32_t i = 0; i < count; i++) {
		if (versions[i].platform == PLATFORM_MACOS) {
			return current >= versions[i].version;
		}
	}
	return false;
}
