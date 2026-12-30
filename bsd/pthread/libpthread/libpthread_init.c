//
//  pthread.c
//  pthread
//
//  Created by Matt Wright on 9/13/12.
//  Copyright (c) 2012 Matt Wright. All rights reserved.
//

#include <kern/thread.h>
#include <sys/param.h>
#include <sys/kernel_types.h>
#include <sys/systm.h>
#include <kern/kern_types.h>
#include <kern/debug.h>
#include <kern/startup.h>
#include "kern_internal.h"


/* Mochi: `pthread_kern` and current_uthread() are the kernel's own. */

const struct pthread_functions_s pthread_internal_functions = {
	.pthread_init = _pthread_init,
	.pth_proc_hashinit = _pth_proc_hashinit,
	.pth_proc_hashdelete = _pth_proc_hashdelete,
	.bsdthread_create = _bsdthread_create,
	.bsdthread_register = _bsdthread_register,
	.bsdthread_terminate = _bsdthread_terminate,
	.thread_selfid = _thread_selfid,

	.psynch_mutexwait = _psynch_mutexwait,
	.psynch_mutexdrop = _psynch_mutexdrop,
	.psynch_cvbroad = _psynch_cvbroad,
	.psynch_cvsignal = _psynch_cvsignal,
	.psynch_cvwait = _psynch_cvwait,
	.psynch_cvclrprepost = _psynch_cvclrprepost,
	.psynch_rw_longrdlock = _psynch_rw_longrdlock,
	.psynch_rw_rdlock = _psynch_rw_rdlock,
	.psynch_rw_unlock = _psynch_rw_unlock,
	.psynch_rw_wrlock = _psynch_rw_wrlock,
	.psynch_rw_yieldwrlock = _psynch_rw_yieldwrlock,

	.pthread_find_owner = _pthread_find_owner,
	.pthread_get_thread_kwq = _pthread_get_thread_kwq,

	.workq_create_threadstack = workq_create_threadstack,
	.workq_destroy_threadstack = workq_destroy_threadstack,
	.workq_setup_thread = workq_setup_thread,
	.workq_handle_stack_events = workq_handle_stack_events,
	.workq_markfree_threadstack = workq_markfree_threadstack,
};

/* Mochi: linked into the kernel, so this takes the place of kmod start/stop. */
__startup_func
static void
pthread_builtin_register(void)
{
	pthread_callbacks_t callbacks;

	pthread_kext_register((pthread_functions_t)&pthread_internal_functions, &callbacks);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_MIDDLE, pthread_builtin_register);

