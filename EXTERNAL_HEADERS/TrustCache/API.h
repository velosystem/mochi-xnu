/*
 * Mochi: source-compatible stand-in for Apple's unpublished libTrustCache.
 *
 * Declares only what xnu references.  There is no trust cache implementation
 * behind it: every query reports "not found" and nothing can be loaded.
 */
#ifndef _MOCHI_TRUSTCACHE_API_H_
#define _MOCHI_TRUSTCACHE_API_H_

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifndef kUUIDSize
#define kUUIDSize 16
#endif
#define kTCEntryHashSize 20

typedef uint32_t TCType_t;
enum {
	kTCTypeStatic = 0,
	kTCTypeEngineering,
	kTCTypeLegacy,
	kTCTypeDTRS,
	kTCTypeLTRS,
	kTCTypeCryptex1BootOS,
	kTCTypeCryptex1BootApp,
	kTCTypeTotal,
	kTCTypeInvalid = 0xff,
};

typedef uint32_t TCQueryType_t;
enum {
	kTCQueryTypeAll = 0,
	kTCQueryTypeStatic,
	kTCQueryTypeEngineering,
	kTCQueryTypeLoadable,
	kTCQueryTypeTotal,
};

typedef uint32_t TCCapabilities_t;
enum { kTCCapabilityNone = 0 };

enum {
	kTCReturnSuccess = 0,
	kTCReturnError,
	kTCReturnNotFound,
	kTCReturnDuplicate,
};

typedef struct _TCReturn {
	uint8_t component;
	uint8_t error;
	uint16_t uniqueError;
} TCReturn_t;

typedef struct _TrustCache {
	struct _TrustCache *next;
	TCType_t type;
	const void *module;
	size_t moduleSize;
} TrustCache_t;

typedef struct _TrustCacheRuntime { TrustCache_t *head; bool allowEngineeringTC; } TrustCacheRuntime_t;
typedef struct _TrustCacheMutableRuntime { TrustCache_t *head; } TrustCacheMutableRuntime_t;

typedef struct _TrustCacheQueryToken {
	const TrustCache_t *trustCache;
	const void *trustCacheEntry;
} TrustCacheQueryToken_t;

typedef struct _TCTypeConfig { const char *entitlementValue; } TCTypeConfig_t;

/* A non-NULL value makes callers require that entitlement, so loads are denied. */
static const TCTypeConfig_t TCTypeConfig[kTCTypeTotal] __attribute__((unused)) = {
	[kTCTypeDTRS] = { "personalized.trust-cache" },
	[kTCTypeLTRS] = { "personalized.trust-cache" },
	[kTCTypeCryptex1BootOS] = { "cryptex1.boot.os" },
	[kTCTypeCryptex1BootApp] = { "cryptex1.boot.app" },
};

#define trustCacheInitializeRuntime(rt, mrt, second, eng, legacy, img4) \
	do { (void)(rt); (void)(mrt); (void)(second); (void)(eng); (void)(legacy); } while (0)

#endif /* _MOCHI_TRUSTCACHE_API_H_ */
