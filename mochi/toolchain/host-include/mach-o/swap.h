#pragma once
#include <mach-o/loader.h>
#include <mach-o/nlist.h>
/* Never reached: every supported host and target is little-endian. */
#define swap_mach_header(...) abort()
#define swap_mach_header_64(...) abort()
#define swap_segment_command(...) abort()
#define swap_segment_command_64(...) abort()
#define swap_section(...) abort()
#define swap_section_64(...) abort()
#define swap_symtab_command(...) abort()
#define swap_uuid_command(...) abort()
#define swap_nlist(...) abort()
#define swap_nlist_64(...) abort()
