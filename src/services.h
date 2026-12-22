#ifndef KV_SERVICES_H
#define KV_SERVICES_H

#include <stdbool.h>

enum kv_config_flag {
    KV_REMOTE_READY = 1,
    KV_WEATHER_READY = 2,
#ifdef KV_OTA
    KV_OTA_ENABLED = 4,
    KV_OTA_READY = 8, /* Includes signing key. */
#endif
};
unsigned kv_config_flags(void);
/* With the remote worker stopped, before reading remote files. Returns false
 * if remote configuration is missing or the cache could not be isolated. */
bool kv_prepare_cache(void);
/* Check again after a fetch, before using its results. No writes. */
bool kv_cache_current(void);
/* kv_download_calendar returns 3 for HTTP 401/403. */

/* Status: 1 = set, 0 = absent, -1 = unreadable/corrupt.
 * Verify: 1 = match, 0 = mismatch, -1 = unavailable.
 * The caller verifies any existing password before replacing or removing it. */
int kv_auth_status(void);
int kv_auth_verify(const char *password);
bool kv_auth_save(const char *password);
bool kv_auth_remove(void);

#endif
