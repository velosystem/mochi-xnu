/* Mochi: feature flags are read from a database that is not public. All have their default. */
#ifndef __OS_FEATURE_PRIVATE_H__
#define __OS_FEATURE_PRIVATE_H__
#include <stdbool.h>
#define os_feature_enabled(domain, feature) false
#define os_feature_enabled_simple(domain, feature, fallback) ((bool)(fallback))
#define os_feature_enabled_simple_impl(domain, feature, fallback) ((bool)(fallback))
#endif
