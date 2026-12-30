/*
 * Mochi: stand-ins for the AppleMobileFileIntegrity and AppleImage4 kexts.
 *
 * XNU panics at boot when neither has registered. These implement a system
 * with no trust caches and no entitlements: lookups report "not found" and
 * entitlement checks fail, so nothing gains a privilege from them. Code
 * signatures are not enforced.
 */
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <mach/kern_return.h>
#include <kern/startup.h>
#include <libkern/amfi/amfi.h>
#include <libkern/img4/interface.h>

static const TCReturn_t tc_not_found = { .error = kTCReturnNotFound };
static const TCReturn_t tc_denied = { .error = kTCReturnError };

static TCReturn_t tc_loadModule(TrustCacheRuntime_t *r, const TCType_t t, TrustCache_t *c, const uintptr_t a, const size_t n) { return tc_denied; }
static TCReturn_t
tc_load(TrustCacheRuntime_t *r, TCType_t t, TrustCache_t *c, const uintptr_t p, const size_t pn,
    const uintptr_t m, const size_t mn)
{
	return tc_denied;
}
static TCReturn_t tc_query(const TrustCacheRuntime_t *r, TCQueryType_t t, const uint8_t h[kTCEntryHashSize], TrustCacheQueryToken_t *q) { return tc_not_found; }
static TCReturn_t tc_caps(const TrustCache_t *c, TCCapabilities_t *caps) { *caps = kTCCapabilityNone; return tc_denied; }
static TCReturn_t tc_qtype(const TrustCacheQueryToken_t *q, TCType_t *t) { return tc_denied; }
static TCReturn_t tc_qcaps(const TrustCacheQueryToken_t *q, TCCapabilities_t *c) { return tc_denied; }
static TCReturn_t tc_qhash(const TrustCacheQueryToken_t *q, uint8_t *h) { return tc_denied; }
static TCReturn_t tc_qflags(const TrustCacheQueryToken_t *q, uint64_t *f) { return tc_denied; }
static TCReturn_t tc_invalid(TrustCache_t *c, const uint8_t *a, size_t n) { return tc_denied; }
static TCReturn_t tc_uuid(const TrustCacheRuntime_t *r, const uint8_t u[kUUIDSize], const TrustCache_t **c) { return tc_not_found; }
static TCReturn_t tc_extract(TrustCache_t *c, const uint8_t *a, size_t n) { return tc_denied; }
static TCReturn_t tc_getmod(const TrustCache_t *c, const uint8_t **a, size_t *n) { return tc_denied; }
static TCReturn_t tc_getuuid(const TrustCache_t *c, uint8_t u[kUUIDSize]) { return tc_denied; }

static void ent_invalidate(void *e) { }
static void *ent_asdict(void *e) { return NULL; }
static bool ent_transmuted(void *e, const CS_GenericBlob **b) { return false; }
static bool ent_xml(void *e, CS_GenericBlob **b) { return false; }
static bool no_blob(const uint8_t **p, size_t *n) { return false; }
static void *no_object(CEQueryContext_t c) { return NULL; }

static kern_return_t
ent_adjust_mon(void *e, const CEQueryContext_t c, const void *m, const char *i, const uint32_t f)
{
	return KERN_SUCCESS;
}
static kern_return_t ent_adjust(void *e, struct cs_blob *b) { return KERN_SUCCESS; }
static kern_return_t ent_bool(const void *e, const char *n) { return KERN_DENIED; }
static kern_return_t ent_bool_p(const proc_t p, const char *n) { return KERN_DENIED; }
static kern_return_t ent_str(const void *e, const char *n, const char *v) { return KERN_DENIED; }
static kern_return_t ent_str_p(const proc_t p, const char *n, const char *v) { return KERN_DENIED; }
static kern_return_t ent_copy(const void *e, const char *n, void **o) { return KERN_DENIED; }
static kern_return_t ent_copy_p(const proc_t p, const char *n, void **o) { return KERN_DENIED; }

static const amfi_t mochi_amfi = {
	.OSEntitlements_invalidate = ent_invalidate,
	.OSEntitlements_asdict = ent_asdict,
	.OSEntitlements_get_transmuted = ent_transmuted,
	.OSEntitlements_get_xml = ent_xml,
	.get_legacy_profile_exemptions = no_blob,
	.get_udid = no_blob,
	.query_context_to_object = no_object,
	.TrustCache = {
		.version = TRUST_CACHE_INTERFACE_VERSION,
		.loadModule = tc_loadModule,
		.load = tc_load,
		.query = tc_query,
		.getCapabilities = tc_caps,
		.queryGetTCType = tc_qtype,
		.queryGetCapabilities = tc_qcaps,
		.queryGetHashType = tc_qhash,
		.queryGetFlags = tc_qflags,
		.queryGetConstraintCategory = tc_qhash,
		.constructInvalid = tc_invalid,
		.checkRuntimeForUUID = tc_uuid,
		.extractModule = tc_extract,
		.getModule = tc_getmod,
		.getUUID = tc_getuuid,
	},
	.OSEntitlements = {
		.version = OSENTITLEMENTS_INTERFACE_VERSION,
		.adjustContextWithMonitor = ent_adjust_mon,
		.adjustContextWithoutMonitor = ent_adjust,
		.queryEntitlementBoolean = ent_bool,
		.queryEntitlementBooleanWithProc = ent_bool_p,
		.queryEntitlementString = ent_str,
		.queryEntitlementStringWithProc = ent_str_p,
		.copyEntitlementAsOSObject = ent_copy,
		.copyEntitlementAsOSObjectWithProc = ent_copy_p,
	},
};

/* Version 0 advertises none of the optional Image4 entry points. */
static const img4_interface_t mochi_img4 = { .i4if_version = 0 };

static void
mochi_security_register(void)
{
	amfi_interface_register(&mochi_amfi);
	img4_interface_register(&mochi_img4);
}
STARTUP(SYSCTL, STARTUP_RANK_LAST, mochi_security_register);
