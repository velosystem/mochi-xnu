/* What dyld asks of closed parts of the system: libamfi and the sandbox. */
#include <errno.h>
#include <unistd.h>
#include <libamfi.h>
#include <sandbox/private.h>

/*
 * Nothing here enforces code signing, so a process may use all the features of
 * dyld, such as the DYLD_ variables; except where they would let the caller of a
 * set-user-ID program choose the code that it runs.
 */
int
amfi_check_dyld_policy_self(uint64_t input_flags, uint64_t *output_flags)
{
	*output_flags = AMFI_DYLD_OUTPUT_ALLOW_FALLBACK_PATHS;
	if (!issetugid() && !(input_flags & AMFI_DYLD_INPUT_PROC_HAS_RESTRICT_SEG)) {
		*output_flags |= AMFI_DYLD_OUTPUT_ALLOW_AT_PATH | AMFI_DYLD_OUTPUT_ALLOW_PATH_VARS |
		    AMFI_DYLD_OUTPUT_ALLOW_CUSTOM_SHARED_CACHE | AMFI_DYLD_OUTPUT_ALLOW_PRINT_VARS |
		    AMFI_DYLD_OUTPUT_ALLOW_FAILED_LIBRARY_INSERTION | AMFI_DYLD_OUTPUT_ALLOW_LIBRARY_INTERPOSING |
		    AMFI_DYLD_OUTPUT_ALLOW_EMBEDDED_VARS | AMFI_DYLD_OUTPUT_ALLOW_DEVELOPMENT_VARS;
	}
	return 0;
}

int
sandbox_check(pid_t pid, const char *operation, enum sandbox_filter_type type, ...)
{
	(void)pid, (void)operation, (void)type;
	return 0;
}
