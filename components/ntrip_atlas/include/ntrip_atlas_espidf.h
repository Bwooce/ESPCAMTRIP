#ifndef NTRIP_ATLAS_ESPIDF_H
#define NTRIP_ATLAS_ESPIDF_H

#include "ntrip_atlas.h"
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

extern const ntrip_platform_t ntrip_platform_espidf;

/**
 * Initialize NTRIP Atlas with the native ESP-IDF platform backend
 * (esp_tls, NVS credential/failure storage, esp_log, esp_timer).
 */
bool ntrip_atlas_init_espidf(void);

/**
 * Discover the best NTRIP caster and mountpoint for a geographic location
 * using the compiled-in 122-service database and live streaming sourcetable
 * queries over ESP-IDF esp_tls.
 */
ntrip_atlas_error_t ntrip_atlas_discover_best(
    double latitude,
    double longitude,
    ntrip_best_service_t* best_service
);

#ifdef __cplusplus
}
#endif

#endif // NTRIP_ATLAS_ESPIDF_H
