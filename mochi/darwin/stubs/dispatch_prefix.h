/* Mochi: private interfaces that libdispatch uses and that are not public. */
#ifndef __ASSEMBLER__
#include <errno.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/work_interval.h>

/*
 * One round of a work interval. Apple's version is in an unpublished part of
 * libsystem_kernel; this one reports to the kernel with the public call.
 * Complexity and telemetry are only for systems with a performance controller.
 */
struct work_interval_data {
	uint32_t wid_external_wakeups, wid_total_wakeups;
	uint64_t wid_cycles, wid_instructions, wid_user_time_mach, wid_system_time_mach;
};
struct work_interval_instance {
	work_interval_t wii_interval;
	uint64_t wii_start, wii_deadline, wii_finish;
};

work_interval_instance_t work_interval_instance_alloc(work_interval_t wi);
void work_interval_instance_free(work_interval_instance_t wii);
void work_interval_instance_clear(work_interval_instance_t wii);
void work_interval_instance_get_telemetry_data(work_interval_instance_t wii, work_interval_data_t data, size_t size);
int  work_interval_instance_start(work_interval_instance_t wii);
int  work_interval_instance_update(work_interval_instance_t wii);
int  work_interval_instance_finish(work_interval_instance_t wii);
#define work_interval_instance_set_start(w, t)      ((void)((w)->wii_start = (t)))
#define work_interval_instance_set_deadline(w, t)   ((void)((w)->wii_deadline = (t)))
#define work_interval_instance_set_finish(w, t)     ((void)((w)->wii_finish = (t)))
#define work_interval_instance_set_complexity(w, c) ((void)(c))
#endif
