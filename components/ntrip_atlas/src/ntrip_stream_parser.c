/*
 * NTRIP Sourcetable Streaming Parser (ESP-IDF hardened)
 *
 * Parses NTRIP STR; lines incrementally without buffering the full sourcetable.
 * Uses strchr() field stepping so empty semicolon fields (;;) do not shift columns.
 */

#include "ntrip_stream_parser.h"
#include "ntrip_atlas_config.h"

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#define STREAM_LINE_BUF_SIZE 512

struct ntrip_stream_parser_state_t {
    double user_lat;
    double user_lon;
    const ntrip_selection_criteria_t* criteria;
    const ntrip_service_config_t* service;

    ntrip_mountpoint_t best_mountpoint;
    bool has_best;
    uint8_t best_score;

    char line_buffer[STREAM_LINE_BUF_SIZE];
    size_t line_pos;
    bool discarding_long_line;

    uint32_t lines_processed;
    uint32_t str_entries_found;
    bool end_of_table;
};

static bool matches_rtcm3(const char* fmt) {
    if (!fmt) return false;
    return (strstr(fmt, "RTCM 3") != NULL) ||
           (strstr(fmt, "RTCM3") != NULL) ||
           (strstr(fmt, "rtcm3") != NULL) ||
           (strstr(fmt, "rtcm 3") != NULL);
}

static bool parse_str_line(
    const char* line,
    double user_lat,
    double user_lon,
    const ntrip_service_config_t* service,
    ntrip_mountpoint_t* mp
) {
    if (!line || strncmp(line, "STR;", 4) != 0 || !mp) {
        return false;
    }

    memset(mp, 0, sizeof(*mp));
    mp->service = service;

    // Extract up to 19 semicolon-delimited fields without collapsing empty fields
    const char* fields[19] = {0};
    size_t lens[19] = {0};
    int count = 0;
    const char* p = line;

    while (count < 19) {
        const char* sep = strchr(p, ';');
        fields[count] = p;
        if (sep) {
            lens[count] = (size_t)(sep - p);
            count++;
            p = sep + 1;
        } else {
            lens[count] = strlen(p);
            count++;
            break;
        }
    }

    // Need at least through longitude (field 10)
    if (count < 11 || lens[1] == 0) {
        return false;
    }

    // Field 1: mountpoint
    size_t copy_len = lens[1] < sizeof(mp->mountpoint) - 1 ? lens[1] : sizeof(mp->mountpoint) - 1;
    memcpy(mp->mountpoint, fields[1], copy_len);
    mp->mountpoint[copy_len] = '\0';

    // Field 2: identifier
    copy_len = lens[2] < sizeof(mp->identifier) - 1 ? lens[2] : sizeof(mp->identifier) - 1;
    memcpy(mp->identifier, fields[2], copy_len);
    mp->identifier[copy_len] = '\0';

    // Field 3: format (e.g. "RTCM 3.2" or "RTCM3")
    copy_len = lens[3] < sizeof(mp->format) - 1 ? lens[3] : sizeof(mp->format) - 1;
    memcpy(mp->format, fields[3], copy_len);
    mp->format[copy_len] = '\0';

    // Field 4: format details
    copy_len = lens[4] < sizeof(mp->format_details) - 1 ? lens[4] : sizeof(mp->format_details) - 1;
    memcpy(mp->format_details, fields[4], copy_len);
    mp->format_details[copy_len] = '\0';

    // Field 6: nav system
    copy_len = lens[6] < sizeof(mp->nav_system) - 1 ? lens[6] : sizeof(mp->nav_system) - 1;
    memcpy(mp->nav_system, fields[6], copy_len);
    mp->nav_system[copy_len] = '\0';

    // Fields 9, 10: latitude, longitude
    char numbuf[32];
    if (lens[9] > 0 && lens[9] < sizeof(numbuf)) {
        memcpy(numbuf, fields[9], lens[9]);
        numbuf[lens[9]] = '\0';
        mp->latitude = strtod(numbuf, NULL);
    }
    if (lens[10] > 0 && lens[10] < sizeof(numbuf)) {
        memcpy(numbuf, fields[10], lens[10]);
        numbuf[lens[10]] = '\0';
        mp->longitude = strtod(numbuf, NULL);
    }

    // Field 11: nmea required (0 or 1)
    if (count > 11 && lens[11] > 0) {
        mp->nmea_required = (fields[11][0] == '1') ? 1 : 0;
    }

    // Field 15: authentication (N, B, D)
    if (count > 15 && lens[15] > 0) {
        char a = (char)toupper((unsigned char)fields[15][0]);
        if (a == 'N') mp->authentication = NTRIP_AUTH_NONE;
        else if (a == 'B') mp->authentication = NTRIP_AUTH_BASIC;
        else if (a == 'D') mp->authentication = NTRIP_AUTH_DIGEST;
    }

    // Field 16: fee (N or Y)
    if (count > 16 && lens[16] > 0) {
        mp->fee_required = (toupper((unsigned char)fields[16][0]) == 'Y') ? 1 : 0;
    }

    // Field 17: bitrate
    if (count > 17 && lens[17] > 0 && lens[17] < sizeof(numbuf)) {
        memcpy(numbuf, fields[17], lens[17]);
        numbuf[lens[17]] = '\0';
        mp->bitrate = (uint16_t)atoi(numbuf);
    }

    // VRS mountpoints often advertise (0.0, 0.0) with nmea_required=1
    if (mp->latitude == 0.0 && mp->longitude == 0.0) {
        if (mp->nmea_required) {
            mp->distance_km = 5.0; // Treat VRS as local virtual base
        } else {
            return false;
        }
    } else if (fabs(mp->latitude) > 90.0 || fabs(mp->longitude) > 180.0) {
        return false;
    } else {
        mp->distance_km = ntrip_atlas_calculate_distance(user_lat, user_lon, mp->latitude, mp->longitude);
    }

    return true;
}

static uint8_t score_mountpoint(const ntrip_mountpoint_t* mp, const ntrip_selection_criteria_t* criteria) {
    if (!mp) return 0;

    if (criteria) {
        if (criteria->max_distance_km > 0.0 && mp->distance_km > criteria->max_distance_km) {
            return 0;
        }
        if (criteria->free_only && mp->fee_required) {
            return 0;
        }
        if (criteria->min_bitrate > 0 && mp->bitrate > 0 && mp->bitrate < criteria->min_bitrate) {
            return 0;
        }
        if (criteria->required_formats[0] != '\0') {
            if (matches_rtcm3(criteria->required_formats)) {
                if (!matches_rtcm3(mp->format)) return 0;
            } else if (strstr(mp->format, criteria->required_formats) == NULL) {
                return 0;
            }
        }
    }

    int score = 0;
    if (mp->distance_km < 10.0) score += 50;
    else if (mp->distance_km < 25.0) score += 45;
    else if (mp->distance_km < 50.0) score += 38;
    else if (mp->distance_km < 100.0) score += 28;
    else if (mp->distance_km < 200.0) score += 15;
    else score += 5;

    if (matches_rtcm3(mp->format)) score += 30;
    if (strstr(mp->nav_system, "GPS") != NULL) score += 8;
    if (strstr(mp->nav_system, "GLO") != NULL || strstr(mp->nav_system, "GAL") != NULL) score += 7;
    if (mp->authentication == NTRIP_AUTH_NONE) score += 5;

    if (score > 100) score = 100;
    return (uint8_t)score;
}

static void process_line(ntrip_stream_parser_state_t* state, const char* line) {
    state->lines_processed++;
    if (strncmp(line, "ENDSOURCETABLE", 14) == 0) {
        state->end_of_table = true;
        return;
    }

    if (strncmp(line, "STR;", 4) != 0) {
        return;
    }

    state->str_entries_found++;
    ntrip_mountpoint_t mp;
    if (!parse_str_line(line, state->user_lat, state->user_lon, state->service, &mp)) {
        return;
    }

    uint8_t score = score_mountpoint(&mp, state->criteria);
    if (score == 0) return;

    mp.suitability_score = score;
    if (!state->has_best || score > state->best_score ||
        (score == state->best_score && mp.distance_km < state->best_mountpoint.distance_km)) {
        state->best_mountpoint = mp;
        state->best_score = score;
        state->has_best = true;
    }
}

static int stream_data_callback(const char* chunk, size_t len, void* user_context) {
    ntrip_stream_parser_state_t* state = (ntrip_stream_parser_state_t*)user_context;
    if (!state || !chunk) return -1;

    for (size_t i = 0; i < len; i++) {
        char c = chunk[i];
        if (state->discarding_long_line) {
            if (c == '\n') {
                state->discarding_long_line = false;
                state->line_pos = 0;
            }
            continue;
        }

        if (c == '\n') {
            if (state->line_pos > 0 && state->line_buffer[state->line_pos - 1] == '\r') {
                state->line_pos--;
            }
            state->line_buffer[state->line_pos] = '\0';
            if (state->line_pos > 0) {
                process_line(state, state->line_buffer);
            }
            state->line_pos = 0;
            if (state->end_of_table) {
                return 1; // Stop streaming
            }
        } else if (state->line_pos < sizeof(state->line_buffer) - 1) {
            state->line_buffer[state->line_pos++] = c;
        } else {
            // Line too long: discard until newline so remainder isn't parsed as a new line
            state->discarding_long_line = true;
            state->line_pos = 0;
        }
    }
    return 0;
}

int ntrip_query_service_streaming(
    const ntrip_platform_t* platform,
    const ntrip_service_config_t* service,
    double user_lat,
    double user_lon,
    const ntrip_selection_criteria_t* criteria,
    ntrip_mountpoint_t* result
) {
    if (!platform || !platform->http_stream || !service || !result) {
        return NTRIP_ATLAS_ERROR_INVALID_PARAM;
    }

    // Heap-allocate parser state to keep FreeRTOS task stack usage low
    ntrip_stream_parser_state_t* state =
        (ntrip_stream_parser_state_t*)calloc(1, sizeof(ntrip_stream_parser_state_t));
    if (!state) {
        return NTRIP_ATLAS_ERROR_NO_MEMORY;
    }

    state->user_lat = user_lat;
    state->user_lon = user_lon;
    state->criteria = criteria;
    state->service = service;

    int rc = platform->http_stream(
        service->base_url,
        service->port,
        service->ssl,
        "/",
        stream_data_callback,
        state,
        8000
    );

    if (state->line_pos > 0 && !state->end_of_table && !state->discarding_long_line) {
        state->line_buffer[state->line_pos] = '\0';
        process_line(state, state->line_buffer);
    }

    int out_rc = NTRIP_ATLAS_ERROR_NO_SERVICES;
    if (state->has_best) {
        *result = state->best_mountpoint;
        out_rc = NTRIP_ATLAS_SUCCESS;
    } else if (rc < 0) {
        out_rc = rc;
    }

    free(state);
    return out_rc;
}
