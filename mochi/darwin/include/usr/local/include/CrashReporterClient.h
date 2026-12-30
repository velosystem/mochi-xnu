/*
 * Mochi: the last words of a dying process, for a crash reporter. There is none
 * here, so each source file only keeps its own message, for a debugger to read.
 */
#ifndef _CRASHREPORTERCLIENT_H
#define _CRASHREPORTERCLIENT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
struct crashreporter_annotations_t {
	uint64_t version, message, signature_string, backtrace, message2, thread, dialog_mode, abort_cause;
};
static struct crashreporter_annotations_t gCRAnnotations __attribute__((used)) = { 5 };
#define CRSetCrashLogMessage(m)  ((void)(gCRAnnotations.message = (uint64_t)(uintptr_t)(m)))
#define CRSetCrashLogMessage2(m) ((void)(gCRAnnotations.message2 = (uint64_t)(uintptr_t)(m)))
#define CRGetCrashLogMessage()   ((const char *)(uintptr_t)gCRAnnotations.message)
#define CRSetCrashLogCause(c)    ((void)(gCRAnnotations.abort_cause = (uint64_t)(c)))
#ifdef __cplusplus
}
#endif
#endif
