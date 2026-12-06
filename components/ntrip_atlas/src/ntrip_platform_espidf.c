/*
 * Native ESP-IDF Platform Backend for NTRIP Atlas
 *
 * Uses esp_tls (with esp_crt_bundle for HTTPS and plaintext TCP for HTTP),
 * NVS (FNV-1a hashed keys) for credential/failure persistence, esp_log, and esp_timer.
 */

#include "ntrip_atlas_espidf.h"
#include "ntrip_atlas_config.h"
#include "ntrip_generated_services.h"
#include "ntrip_stream_parser.h"

#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <sys/time.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "esp_crt_bundle.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "ntrip_atlas";

#define NVS_CRED_NS "ntripcreds"
#define NVS_FAIL_NS "ntripfail"

static int espidf_http_stream(
    const char* host,
    uint16_t port,
    uint8_t ssl,
    const char* path,
    ntrip_stream_callback_t on_data,
    void* user_context,
    uint32_t timeout_ms
) {
    if (!host || !path || !on_data) {
        return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    }

    esp_tls_cfg_t cfg = {0};
    cfg.timeout_ms = (int)timeout_ms;
    if (ssl) {
        cfg.crt_bundle_attach = esp_crt_bundle_attach;
    } else {
        cfg.is_plain_tcp = true;
    }

    esp_tls_t* tls = esp_tls_init();
    if (!tls) {
        return NTRIP_ATLAS_ERROR_NO_MEMORY;
    }

    int conn = esp_tls_conn_new_sync(host, (int)strlen(host), (int)port, &cfg, tls);
    if (conn != 1) {
        esp_tls_conn_destroy(tls);
        return NTRIP_ATLAS_ERROR_NO_NETWORK;
    }

    // Use HTTP/1.0 so casters do not send Transfer-Encoding: chunked framing
    char request[320];
    int req_len = snprintf(
        request, sizeof(request),
        "GET %s HTTP/1.0\r\n"
        "Host: %s\r\n"
        "User-Agent: NTRIP-Atlas/2.0\r\n"
        "Accept: */*\r\n"
        "Connection: close\r\n\r\n",
        path, host
    );
    if (req_len <= 0 || req_len >= (int)sizeof(request)) {
        esp_tls_conn_destroy(tls);
        return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    }

    int64_t start_us = esp_timer_get_time();
    int64_t timeout_us = (int64_t)timeout_ms * 1000LL;

    size_t written = 0;
    while (written < (size_t)req_len) {
        if ((esp_timer_get_time() - start_us) >= timeout_us) {
            esp_tls_conn_destroy(tls);
            return NTRIP_ATLAS_ERROR_TIMEOUT;
        }
        ssize_t w = esp_tls_conn_write(tls, request + written, (size_t)req_len - written);
        if (w > 0) {
            written += (size_t)w;
        } else if (w == ESP_TLS_ERR_SSL_WANT_WRITE || w == ESP_TLS_ERR_SSL_WANT_READ) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            esp_tls_conn_destroy(tls);
            return NTRIP_ATLAS_ERROR_NO_NETWORK;
        }
    }

    // Heap-allocate chunk buffer to minimize stack pressure during TLS calls
    char* chunk_buffer = (char*)malloc(NTRIP_TCP_CHUNK_SIZE);
    if (!chunk_buffer) {
        esp_tls_conn_destroy(tls);
        return NTRIP_ATLAS_ERROR_NO_MEMORY;
    }

    int header_state = 0;
    bool status_checked = false;
    char status_line[64] = {0};
    size_t status_pos = 0;
    int result = NTRIP_ATLAS_ERROR_TIMEOUT;

    while ((esp_timer_get_time() - start_us) < timeout_us) {
        ssize_t r = esp_tls_conn_read(tls, chunk_buffer, NTRIP_TCP_CHUNK_SIZE);
        if (r > 0) {
            size_t body_offset = 0;
            if (header_state < 4) {
                for (ssize_t i = 0; i < r && header_state < 4; i++) {
                    char c = chunk_buffer[i];
                    if (!status_checked) {
                        if (c == '\n') {
                            status_line[status_pos] = '\0';
                            status_checked = true;
                            if (strstr(status_line, "200") == NULL) {
                                result = NTRIP_ATLAS_ERROR_INVALID_RESPONSE;
                                goto done;
                            }
                        } else if (status_pos < sizeof(status_line) - 1) {
                            status_line[status_pos++] = c;
                        }
                    }

                    if (c == '\r' && header_state == 0) header_state = 1;
                    else if (c == '\n' && header_state == 1) header_state = 2;
                    else if (c == '\r' && header_state == 2) header_state = 3;
                    else if (c == '\n' && header_state == 3) {
                        header_state = 4;
                        body_offset = (size_t)(i + 1);
                    } else if (c != '\r' && c != '\n') {
                        header_state = 0;
                    }
                }
            }

            if (header_state == 4 && body_offset < (size_t)r) {
                int cb_res = on_data(chunk_buffer + body_offset, (size_t)r - body_offset, user_context);
                if (cb_res != 0) {
                    result = NTRIP_ATLAS_SUCCESS;
                    break;
                }
            }
        } else if (r == 0) {
            result = NTRIP_ATLAS_SUCCESS;
            break;
        } else if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            result = NTRIP_ATLAS_ERROR_NO_NETWORK;
            break;
        }
    }

done:
    free(chunk_buffer);
    esp_tls_conn_destroy(tls);
    return result;
}

static int espidf_send_nmea(void* connection, const char* nmea_sentence) {
    if (!connection || !nmea_sentence) {
        return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    }
    esp_tls_t* tls = (esp_tls_t*)connection;
    size_t len = strlen(nmea_sentence);
    size_t written = 0;
    int64_t start_us = esp_timer_get_time();
    while (written < len) {
        if ((esp_timer_get_time() - start_us) > 5000000LL) {
            return NTRIP_ATLAS_ERROR_TIMEOUT;
        }
        ssize_t w = esp_tls_conn_write(tls, nmea_sentence + written, len - written);
        if (w > 0) {
            written += (size_t)w;
        } else if (w == ESP_TLS_ERR_SSL_WANT_WRITE || w == ESP_TLS_ERR_SSL_WANT_READ) {
            vTaskDelay(pdMS_TO_TICKS(10));
        } else {
            return NTRIP_ATLAS_ERROR_PLATFORM;
        }
    }
    return NTRIP_ATLAS_SUCCESS;
}

static void make_nvs_key(const char* prefix, const char* id, char* out, size_t out_size) {
    // Hash with 32-bit FNV-1a so keys fit within NVS 15-char limit without prefix collisions
    uint32_t hash = 2166136261u;
    if (id) {
        for (const unsigned char* p = (const unsigned char*)id; *p; p++) {
            hash ^= *p;
            hash *= 16777619u;
        }
    }
    snprintf(out, out_size, "%s%08lx", prefix, (unsigned long)hash);
}

static int espidf_store_credential(const char* key, const char* value) {
    if (!key || !value) return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    nvs_handle_t h;
    if (nvs_open(NVS_CRED_NS, NVS_READWRITE, &h) != ESP_OK) return NTRIP_ATLAS_ERROR_PLATFORM;
    char nvs_key[16];
    make_nvs_key("c_", key, nvs_key, sizeof(nvs_key));
    esp_err_t err = nvs_set_str(h, nvs_key, value);
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return (err == ESP_OK) ? NTRIP_ATLAS_SUCCESS : NTRIP_ATLAS_ERROR_PLATFORM;
}

static int espidf_load_credential(const char* key, char* value, size_t max_len) {
    if (!key || !value || max_len == 0) return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    nvs_handle_t h;
    if (nvs_open(NVS_CRED_NS, NVS_READONLY, &h) != ESP_OK) return NTRIP_ATLAS_ERROR_NOT_FOUND;
    char nvs_key[16];
    make_nvs_key("c_", key, nvs_key, sizeof(nvs_key));
    size_t required = max_len;
    esp_err_t err = nvs_get_str(h, nvs_key, value, &required);
    nvs_close(h);
    return (err == ESP_OK) ? NTRIP_ATLAS_SUCCESS : NTRIP_ATLAS_ERROR_NOT_FOUND;
}

static int espidf_store_failure_data(const char* service_id, const ntrip_service_failure_t* failure) {
    if (!service_id || !failure) return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    nvs_handle_t h;
    if (nvs_open(NVS_FAIL_NS, NVS_READWRITE, &h) != ESP_OK) return NTRIP_ATLAS_ERROR_PLATFORM;
    char nvs_key[16];
    make_nvs_key("f_", service_id, nvs_key, sizeof(nvs_key));
    esp_err_t err = nvs_set_blob(h, nvs_key, failure, sizeof(ntrip_service_failure_t));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return (err == ESP_OK) ? NTRIP_ATLAS_SUCCESS : NTRIP_ATLAS_ERROR_PLATFORM;
}

static int espidf_load_failure_data(const char* service_id, ntrip_service_failure_t* failure) {
    if (!service_id || !failure) return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    nvs_handle_t h;
    if (nvs_open(NVS_FAIL_NS, NVS_READONLY, &h) != ESP_OK) return NTRIP_ATLAS_ERROR_NOT_FOUND;
    char nvs_key[16];
    make_nvs_key("f_", service_id, nvs_key, sizeof(nvs_key));
    size_t len = sizeof(ntrip_service_failure_t);
    esp_err_t err = nvs_get_blob(h, nvs_key, failure, &len);
    nvs_close(h);
    return (err == ESP_OK && len == sizeof(ntrip_service_failure_t))
        ? NTRIP_ATLAS_SUCCESS : NTRIP_ATLAS_ERROR_NOT_FOUND;
}

static int espidf_clear_failure_data(const char* service_id) {
    if (!service_id) return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    nvs_handle_t h;
    if (nvs_open(NVS_FAIL_NS, NVS_READWRITE, &h) != ESP_OK) return NTRIP_ATLAS_ERROR_PLATFORM;
    char nvs_key[16];
    make_nvs_key("f_", service_id, nvs_key, sizeof(nvs_key));
    nvs_erase_key(h, nvs_key);
    nvs_commit(h);
    nvs_close(h);
    return NTRIP_ATLAS_SUCCESS;
}

static void espidf_log_message(int level, const char* message) {
    if (!message) return;
    switch (level) {
        case 0: ESP_LOGE(TAG, "%s", message); break;
        case 1: ESP_LOGW(TAG, "%s", message); break;
        case 2: ESP_LOGI(TAG, "%s", message); break;
        default: ESP_LOGD(TAG, "%s", message); break;
    }
}

static uint32_t espidf_get_time_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000ULL);
}

static uint32_t espidf_get_time_seconds(void) {
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint32_t)tv.tv_sec;
}

const ntrip_platform_t ntrip_platform_espidf = {
    .interface_version = 2,
    .http_stream = espidf_http_stream,
    .send_nmea = espidf_send_nmea,
    .store_credential = espidf_store_credential,
    .load_credential = espidf_load_credential,
    .store_failure_data = espidf_store_failure_data,
    .load_failure_data = espidf_load_failure_data,
    .clear_failure_data = espidf_clear_failure_data,
    .log_message = espidf_log_message,
    .get_time_ms = espidf_get_time_ms,
    .get_time_seconds = espidf_get_time_seconds
};

static bool s_atlas_initialized = false;

bool ntrip_atlas_init_espidf(void) {
    if (s_atlas_initialized) return true;
    size_t count = 0;
    (void)get_generated_services(&count);
    ESP_LOGI(TAG, "Initialized NTRIP Atlas ESP-IDF backend (%u compiled services)", (unsigned)count);
    s_atlas_initialized = true;
    return true;
}

static bool is_valid_hostname(const char* host) {
    if (!host || host[0] == '\0') return false;
    if (strstr(host, "example.") || strstr(host, "placeholder") ||
        strstr(host, "contact-sales") || strstr(host, "register.") ||
        strstr(host, "TBD")) {
        return false;
    }
    return strchr(host, '.') != NULL;
}

ntrip_atlas_error_t ntrip_atlas_discover_best(
    double latitude,
    double longitude,
    ntrip_best_service_t* best_service
) {
    if (!best_service) return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    if (!s_atlas_initialized) ntrip_atlas_init_espidf();

    memset(best_service, 0, sizeof(*best_service));

    size_t service_count = 0;
    const ntrip_service_compact_t* services = get_generated_services(&service_count);
    if (!services || service_count == 0) {
        return NTRIP_ATLAS_ERROR_NO_SERVICES;
    }

    int16_t lat100 = (int16_t)(latitude * 100.0);
    int16_t lon100 = (int16_t)(longitude * 100.0);

    ntrip_selection_criteria_t criteria = {0};
    strncpy(criteria.required_formats, "RTCM 3", sizeof(criteria.required_formats) - 1);
    criteria.max_distance_km = 200.0;
    criteria.free_only = 1;
    criteria.max_auth = NTRIP_AUTH_BASIC;

    double best_dist = 1e9;
    bool found = false;
    int queried = 0;
    const int max_queries = 8;

    // Pass 0: regional non-paid casters covering (lat, lon); Pass 1: global non-paid casters
    for (int pass = 0; pass < 2 && queried < max_queries; pass++) {
        for (size_t i = 0; i < service_count && queried < max_queries; i++) {
            const ntrip_service_compact_t* svc = &services[i];
            bool is_global = (svc->flags & NTRIP_FLAG_GLOBAL_SERVICE) != 0;
            bool is_paid = (svc->flags & NTRIP_FLAG_PAID_SERVICE) != 0;

            if (is_paid) continue;
            if (pass == 0 && is_global) continue;
            if (pass == 1 && !is_global) continue;

            if (!is_global) {
                if (lat100 < svc->lat_min_deg100 || lat100 > svc->lat_max_deg100 ||
                    lon100 < svc->lon_min_deg100 || lon100 > svc->lon_max_deg100) {
                    continue;
                }
            }

            if (!is_valid_hostname(svc->hostname) || svc->port == 0) {
                continue;
            }

            ntrip_service_config_t cfg = {0};
            const char* prov = get_provider_name(svc->provider_index);
            strncpy(cfg.provider, prov ? prov : "Unknown", sizeof(cfg.provider) - 1);
            strncpy(cfg.base_url, svc->hostname, sizeof(cfg.base_url) - 1);
            cfg.port = svc->port;
            cfg.ssl = (svc->flags & NTRIP_FLAG_SSL) ? 1 : 0;
            cfg.quality_rating = svc->quality_rating;
            cfg.typical_free_access = 1;

            ESP_LOGI(TAG, "Querying candidate caster %s:%u (%s)", cfg.base_url, cfg.port, cfg.provider);
            queried++;

            ntrip_mountpoint_t mp = {0};
            int rc = ntrip_query_service_streaming(
                &ntrip_platform_espidf, &cfg, latitude, longitude, &criteria, &mp
            );
            if (rc == NTRIP_ATLAS_SUCCESS && mp.mountpoint[0] != '\0') {
                if (!found || mp.distance_km < best_dist) {
                    found = true;
                    best_dist = mp.distance_km;
                    strncpy(best_service->server, cfg.base_url, sizeof(best_service->server) - 1);
                    best_service->port = cfg.port;
                    best_service->ssl = cfg.ssl;
                    strncpy(best_service->mountpoint, mp.mountpoint, sizeof(best_service->mountpoint) - 1);
                    best_service->distance_km = mp.distance_km;
                    best_service->quality_score = mp.suitability_score;
                    best_service->mountpoint_latitude = mp.latitude;
                    best_service->mountpoint_longitude = mp.longitude;
                    strncpy(best_service->format, mp.format, sizeof(best_service->format) - 1);
                    best_service->nmea_required = mp.nmea_required;
                    ESP_LOGI(TAG, "Found mountpoint %s on %s:%u (%.1f km)",
                             best_service->mountpoint, best_service->server,
                             best_service->port, best_service->distance_km);
                }
            }
        }
    }

    return found ? NTRIP_ATLAS_SUCCESS : NTRIP_ATLAS_ERROR_NO_SERVICES;
}
