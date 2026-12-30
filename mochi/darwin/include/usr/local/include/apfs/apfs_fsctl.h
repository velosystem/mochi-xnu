/* Mochi: the calls that removefile makes for APFS volumes. Other file systems refuse them. */
#ifndef _APFS_FSCTL_H_
#define _APFS_FSCTL_H_
#include <stdint.h>
#include <sys/ioccom.h>
#define APFS_CLEAR_PURGEABLE	0
#define APFSIOC_MARK_PURGEABLE	_IOWR('J', 68, uint64_t)
#endif
