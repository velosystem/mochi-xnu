/* See dispatch_prefix.h. */
#include <stdlib.h>
#include <string.h>

work_interval_instance_t
work_interval_instance_alloc(work_interval_t wi)
{
	work_interval_instance_t wii = calloc(1, sizeof(*wii));
	if (wii) {
		wii->wii_interval = wi;
	}
	return wii;
}

void
work_interval_instance_free(work_interval_instance_t wii)
{
	free(wii);
}

void
work_interval_instance_clear(work_interval_instance_t wii)
{
	wii->wii_start = wii->wii_deadline = wii->wii_finish = 0;
}

void
work_interval_instance_get_telemetry_data(work_interval_instance_t wii, work_interval_data_t data, size_t size)
{
	(void)wii;
	memset(data, 0, size);
}

/* The kernel takes a report when a round is over, so its beginning is only remembered. */
int
work_interval_instance_start(work_interval_instance_t wii)
{
	(void)wii;
	return 0;
}

int
work_interval_instance_update(work_interval_instance_t wii)
{
	(void)wii;
	return 0;
}

int
work_interval_instance_finish(work_interval_instance_t wii)
{
	return work_interval_notify(wii->wii_interval, wii->wii_start, wii->wii_finish, wii->wii_deadline,
	           wii->wii_deadline, 0);
}
