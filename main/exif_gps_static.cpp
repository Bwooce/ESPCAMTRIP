#include "exif_gps_static.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_log.h"

static const char* TAG = "exif_gps";

StaticEXIFHeader StaticEXIFGPS::exif_header;
bool StaticEXIFGPS::initialized = false;
bool StaticEXIFGPS::gps_valid = false;

static inline uint16_t to_be16(uint16_t v) {
    return static_cast<uint16_t>((v << 8) | (v >> 8));
}

bool StaticEXIFGPS::init() {
    initializeHeader();
    initialized = true;
    gps_valid = false;
    ESP_LOGI(TAG, "Static EXIF GPS initialized (%u bytes)", (unsigned)sizeof(StaticEXIFHeader));
    return true;
}

uint32_t StaticEXIFGPS::calculateOffset(const void* field) {
    const uint8_t* base = reinterpret_cast<const uint8_t*>(&exif_header.tiff_byte_order);
    const uint8_t* target = reinterpret_cast<const uint8_t*>(field);
    return static_cast<uint32_t>(target - base);
}

void StaticEXIFGPS::initializeHeader() {
    memset(&exif_header, 0, sizeof(StaticEXIFHeader));

    // JPEG APP1 marker (0xFF 0xE1) and big-endian length (excludes 2-byte marker)
    exif_header.app1_marker = 0xE1FF;
    exif_header.app1_length_be = to_be16(static_cast<uint16_t>(sizeof(StaticEXIFHeader) - 2));

    // EXIF identifier ("Exif\0\0")
    memcpy(exif_header.exif_id, "Exif\0\0", 6);

    // TIFF header
    exif_header.tiff_byte_order = TIFF_LITTLE_ENDIAN;
    exif_header.tiff_magic = TIFF_MAGIC;
    exif_header.ifd0_offset = 8;

    // IFD0
    exif_header.ifd0_count = 4;

    exif_header.make_tag = 0x010F;
    exif_header.make_type = TIFF_ASCII;
    exif_header.make_count = 13;
    exif_header.make_offset = calculateOffset(exif_header.camera_make);

    exif_header.model_tag = 0x0110;
    exif_header.model_type = TIFF_ASCII;
    exif_header.model_count = 7;
    exif_header.model_offset = calculateOffset(exif_header.camera_model);

    exif_header.datetime_tag = 0x0132;
    exif_header.datetime_type = TIFF_ASCII;
    exif_header.datetime_count = 20;
    exif_header.datetime_offset = calculateOffset(exif_header.datetime);

    exif_header.gps_ifd_tag = 0x8825;
    exif_header.gps_ifd_type = TIFF_LONG;
    exif_header.gps_ifd_count = 1;
    exif_header.gps_ifd_offset = calculateOffset(&exif_header.gps_entry_count);

    exif_header.next_ifd = 0;

    // GPS IFD
    exif_header.gps_entry_count = 8;

    // Entry 1: GPSVersionID = 2.2.0.0 (inline 4 bytes)
    exif_header.gps_version_tag = 0x0000;
    exif_header.gps_version_type = TIFF_BYTE;
    exif_header.gps_version_count = 4;
    exif_header.gps_version_data[0] = 2;
    exif_header.gps_version_data[1] = 2;
    exif_header.gps_version_data[2] = 0;
    exif_header.gps_version_data[3] = 0;

    // Entry 2: GPSLatitudeRef (inline 2 bytes: 'N'/'S', '\0')
    exif_header.gps_lat_ref_tag = 0x0001;
    exif_header.gps_lat_ref_type = TIFF_ASCII;
    exif_header.gps_lat_ref_count = 2;
    exif_header.gps_lat_ref_inline[0] = 'N';
    exif_header.gps_lat_ref_inline[1] = '\0';

    // Entry 3: GPSLatitude
    exif_header.gps_lat_tag = 0x0002;
    exif_header.gps_lat_type = TIFF_RATIONAL;
    exif_header.gps_lat_count = 3;
    exif_header.gps_lat_offset = calculateOffset(exif_header.lat_degrees);

    // Entry 4: GPSLongitudeRef (inline 2 bytes: 'E'/'W', '\0')
    exif_header.gps_lon_ref_tag = 0x0003;
    exif_header.gps_lon_ref_type = TIFF_ASCII;
    exif_header.gps_lon_ref_count = 2;
    exif_header.gps_lon_ref_inline[0] = 'E';
    exif_header.gps_lon_ref_inline[1] = '\0';

    // Entry 5: GPSLongitude
    exif_header.gps_lon_tag = 0x0004;
    exif_header.gps_lon_type = TIFF_RATIONAL;
    exif_header.gps_lon_count = 3;
    exif_header.gps_lon_offset = calculateOffset(exif_header.lon_degrees);

    // Entry 6: GPSAltitudeRef (inline 1 byte)
    exif_header.gps_alt_ref_tag = 0x0005;
    exif_header.gps_alt_ref_type = TIFF_BYTE;
    exif_header.gps_alt_ref_count = 1;
    exif_header.gps_alt_ref_inline[0] = 0;

    // Entry 7: GPSAltitude
    exif_header.gps_alt_tag = 0x0006;
    exif_header.gps_alt_type = TIFF_RATIONAL;
    exif_header.gps_alt_count = 1;
    exif_header.gps_alt_offset = calculateOffset(exif_header.altitude);

    // Entry 8: GPSTimeStamp
    exif_header.gps_time_tag = 0x0007;
    exif_header.gps_time_type = TIFF_RATIONAL;
    exif_header.gps_time_count = 3;
    exif_header.gps_time_offset = calculateOffset(exif_header.time_hour);

    exif_header.gps_next_ifd = 0;

    memcpy(exif_header.camera_make, "XIAO ESP32S3", 13);
    memcpy(exif_header.camera_model, "OV2640", 7);
    memcpy(exif_header.datetime, "0000:00:00 00:00:00", 20);
}

void StaticEXIFGPS::updateGPS(double latitude, double longitude, float altitude,
                              uint32_t timestamp, uint8_t fix_quality) {
    (void)fix_quality;
    if (!initialized) return;

    double abs_lat = fabs(latitude);
    uint32_t lat_deg = static_cast<uint32_t>(abs_lat);
    double lat_min_f = (abs_lat - lat_deg) * 60.0;
    uint32_t lat_min = static_cast<uint32_t>(lat_min_f);
    uint32_t lat_sec = static_cast<uint32_t>((lat_min_f - lat_min) * 60.0 * GPS_COORD_SCALE);

    exif_header.lat_degrees[0] = lat_deg;
    exif_header.lat_degrees[1] = 1;
    exif_header.lat_minutes[0] = lat_min;
    exif_header.lat_minutes[1] = 1;
    exif_header.lat_seconds[0] = lat_sec;
    exif_header.lat_seconds[1] = GPS_COORD_SCALE;
    exif_header.gps_lat_ref_inline[0] = (latitude >= 0.0) ? 'N' : 'S';

    double abs_lon = fabs(longitude);
    uint32_t lon_deg = static_cast<uint32_t>(abs_lon);
    double lon_min_f = (abs_lon - lon_deg) * 60.0;
    uint32_t lon_min = static_cast<uint32_t>(lon_min_f);
    uint32_t lon_sec = static_cast<uint32_t>((lon_min_f - lon_min) * 60.0 * GPS_COORD_SCALE);

    exif_header.lon_degrees[0] = lon_deg;
    exif_header.lon_degrees[1] = 1;
    exif_header.lon_minutes[0] = lon_min;
    exif_header.lon_minutes[1] = 1;
    exif_header.lon_seconds[0] = lon_sec;
    exif_header.lon_seconds[1] = GPS_COORD_SCALE;
    exif_header.gps_lon_ref_inline[0] = (longitude >= 0.0) ? 'E' : 'W';

    exif_header.gps_alt_ref_inline[0] = (altitude < 0.0f) ? 1 : 0;
    exif_header.altitude[0] = static_cast<uint32_t>(fabsf(altitude) * GPS_ALT_SCALE);
    exif_header.altitude[1] = GPS_ALT_SCALE;

    time_t ts = (timestamp > 0) ? static_cast<time_t>(timestamp) : time(nullptr);
    struct tm tm_utc = {};
    gmtime_r(&ts, &tm_utc);

    char dt_tmp[32];
    snprintf(dt_tmp, sizeof(dt_tmp),
             "%04d:%02d:%02d %02d:%02d:%02d",
             (tm_utc.tm_year + 1900) % 10000, (tm_utc.tm_mon + 1) % 100, tm_utc.tm_mday % 100,
             tm_utc.tm_hour % 100, tm_utc.tm_min % 100, tm_utc.tm_sec % 100);
    memcpy(exif_header.datetime, dt_tmp, sizeof(exif_header.datetime));
    exif_header.datetime[sizeof(exif_header.datetime) - 1] = '\0';

    exif_header.time_hour[0] = static_cast<uint32_t>(tm_utc.tm_hour);
    exif_header.time_hour[1] = 1;
    exif_header.time_minute[0] = static_cast<uint32_t>(tm_utc.tm_min);
    exif_header.time_minute[1] = 1;
    exif_header.time_second[0] = static_cast<uint32_t>(tm_utc.tm_sec);
    exif_header.time_second[1] = 1;

    gps_valid = true;
}

size_t StaticEXIFGPS::embedIntoJPEG(uint8_t* jpeg_buffer, size_t jpeg_size, size_t max_buffer_size) {
    if (!initialized || !jpeg_buffer || jpeg_size < 4) return 0;
    if (jpeg_buffer[0] != 0xFF || jpeg_buffer[1] != 0xD8) return 0; // Must start with SOI

    const size_t exif_size = sizeof(StaticEXIFHeader);
    if (jpeg_size + exif_size > max_buffer_size) {
        ESP_LOGE(TAG, "Buffer too small for EXIF (%u + %u > %u)",
                 (unsigned)jpeg_size, (unsigned)exif_size, (unsigned)max_buffer_size);
        return 0;
    }

    // Insert APP1 immediately after 2-byte JPEG SOI marker
    memmove(jpeg_buffer + 2 + exif_size, jpeg_buffer + 2, jpeg_size - 2);
    memcpy(jpeg_buffer + 2, &exif_header, exif_size);
    return jpeg_size + exif_size;
}

bool StaticEXIFGPS::hasValidGPS() {
    return initialized && gps_valid;
}

void StaticEXIFGPS::getCurrentGPS(double* lat, double* lon, float* alt) {
    if (lat) {
        double v = exif_header.lat_degrees[0] +
                   exif_header.lat_minutes[0] / 60.0 +
                   (static_cast<double>(exif_header.lat_seconds[0]) / GPS_COORD_SCALE) / 3600.0;
        *lat = (exif_header.gps_lat_ref_inline[0] == 'S') ? -v : v;
    }
    if (lon) {
        double v = exif_header.lon_degrees[0] +
                   exif_header.lon_minutes[0] / 60.0 +
                   (static_cast<double>(exif_header.lon_seconds[0]) / GPS_COORD_SCALE) / 3600.0;
        *lon = (exif_header.gps_lon_ref_inline[0] == 'W') ? -v : v;
    }
    if (alt) {
        float v = static_cast<float>(exif_header.altitude[0]) / GPS_ALT_SCALE;
        *alt = (exif_header.gps_alt_ref_inline[0] == 1) ? -v : v;
    }
}
