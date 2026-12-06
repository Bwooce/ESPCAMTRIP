#include "gps_manager.h"
#include "app_time.h"
#include "config.h"
#include "mavlink_manager.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_log.h"
#include "sdkconfig.h"

static const char* TAG = "gps_mgr";

bool GPSManager::initialized = false;
uart_port_t GPSManager::uart_port = UART_NUM_1;
GPSPosition GPSManager::currentPosition;
GPSStatistics GPSManager::stats;
char GPSManager::nmeaBuffer[256];
size_t GPSManager::bufferIndex = 0;

bool GPSManager::init() {
    if (initialized) return true;

    int baud = CONFIG_ESPCAMTRIP_GPS_UART_BAUD_RATE;
#if CONFIG_ESPCAMTRIP_RTCM_OUTPUT_RAW
    baud = CONFIG_ESPCAMTRIP_RTCM_RAW_BAUD_RATE;
#endif

    uart_config_t cfg = {};
    cfg.baud_rate = baud;
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_DEFAULT;

    esp_err_t err = uart_driver_install(uart_port, 2048, 2048, 0, nullptr, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "GPS UART1 driver install failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_ERROR_CHECK(uart_param_config(uart_port, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(
        uart_port,
        Config::pins.RTCM_UART_TX,
        Config::pins.GPS_UART_RX,
        UART_PIN_NO_CHANGE,
        UART_PIN_NO_CHANGE
    ));

    reset();
    initialized = true;
    ESP_LOGI(TAG, "GPS UART1 initialized (TX=GPIO%d RX=GPIO%d @ %d baud)",
             Config::pins.RTCM_UART_TX, Config::pins.GPS_UART_RX, baud);
    return true;
}

void GPSManager::reset() {
    currentPosition = GPSPosition{};
    stats = GPSStatistics{};
    bufferIndex = 0;
}

bool GPSManager::sendRawRTCM(const uint8_t* data, size_t len) {
    if (!initialized || !data || len == 0) return false;
    int written = uart_write_bytes(uart_port, reinterpret_cast<const char*>(data), len);
    return written == static_cast<int>(len);
}

void GPSManager::update() {
    if (!initialized) return;

#if CONFIG_ESPCAMTRIP_GPS_INPUT_MAVLINK
    MavlinkGpsSample sample = {};
    if (MAVLinkManager::pollGpsSample(sample) && sample.valid) {
        currentPosition.latitude = sample.latitude;
        currentPosition.longitude = sample.longitude;
        currentPosition.altitude = sample.altitude_msl;
        currentPosition.hdop = sample.hdop;
        currentPosition.satellites = sample.satellites;
        // Map MAVLink GPS_FIX_TYPE to NMEA fix quality
        switch (sample.fix_type) {
            case 6: currentPosition.fixQuality = GPS_FIX_RTK_FIXED; currentPosition.accuracy = 0.02f; break;
            case 5: currentPosition.fixQuality = GPS_FIX_RTK_FLOAT; currentPosition.accuracy = 0.20f; break;
            case 4: currentPosition.fixQuality = GPS_FIX_DGPS;      currentPosition.accuracy = 1.0f; break;
            case 3:
            case 2: currentPosition.fixQuality = GPS_FIX_GPS;       currentPosition.accuracy = 2.5f; break;
            default: currentPosition.fixQuality = GPS_FIX_INVALID;  currentPosition.accuracy = 999.0f; break;
        }
        currentPosition.lastUpdate = app_millis();
        currentPosition.valid = (currentPosition.fixQuality >= GPS_FIX_GPS);
        stats.messagesReceived++;
        stats.messagesProcessed++;
        stats.lastMessageTime = currentPosition.lastUpdate;
    }
#else
    uint8_t rx[128];
    int n = uart_read_bytes(uart_port, rx, sizeof(rx), 0);
    for (int i = 0; i < n; i++) {
        char c = static_cast<char>(rx[i]);
        if (c == '$') {
            bufferIndex = 0;
        }
        if (bufferIndex < sizeof(nmeaBuffer) - 1) {
            nmeaBuffer[bufferIndex++] = c;
        }
        if (c == '\n' && bufferIndex > 6) {
            nmeaBuffer[bufferIndex] = '\0';
            stats.messagesReceived++;
            stats.lastMessageTime = app_millis();
            if (parseNMEA(nmeaBuffer)) {
                stats.messagesProcessed++;
            } else {
                stats.parseErrors++;
            }
            bufferIndex = 0;
        }
    }
#endif

    if (!isPositionFresh(Config::gps.GPS_TIMEOUT)) {
        currentPosition.valid = false;
    }
}

bool GPSManager::validateChecksum(const char* sentence) {
    if (!sentence || sentence[0] != '$') return false;
    const char* star = strchr(sentence, '*');
    if (!star || strlen(star) < 3) return false;
    uint8_t cs = 0;
    for (const char* p = sentence + 1; p < star; p++) {
        cs ^= static_cast<uint8_t>(*p);
    }
    unsigned int expected = 0;
    if (sscanf(star + 1, "%2x", &expected) != 1) return false;
    return cs == static_cast<uint8_t>(expected);
}

double GPSManager::parseCoordinate(const char* coord, const char* hemisphere) {
    if (!coord || !coord[0] || !hemisphere || !hemisphere[0]) return 0.0;
    double raw = strtod(coord, nullptr);
    int deg = static_cast<int>(raw / 100.0);
    double mins = raw - deg * 100.0;
    double val = deg + mins / 60.0;
    if (hemisphere[0] == 'S' || hemisphere[0] == 'W') val = -val;
    return val;
}

bool GPSManager::parseNMEA(const char* sentence) {
    if (!validateChecksum(sentence)) {
        stats.checksumErrors++;
        return false;
    }
    if (strlen(sentence) < 7) return false;
    if (strncmp(sentence + 3, "GGA", 3) == 0) return parseGGA(sentence);
    if (strncmp(sentence + 3, "RMC", 3) == 0) return parseRMC(sentence);
    return true;
}

bool GPSManager::parseGGA(const char* sentence) {
    char buf[256];
    strncpy(buf, sentence, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char* fields[16] = {nullptr};
    int nf = 0;
    char* p = buf;
    while (nf < 16) {
        fields[nf++] = p;
        char* comma = strchr(p, ',');
        if (!comma) break;
        *comma = '\0';
        p = comma + 1;
    }
    if (nf < 10) return false;

    int qual = atoi(fields[6]);
    if (qual <= 0) {
        currentPosition.fixQuality = GPS_FIX_INVALID;
        currentPosition.valid = false;
        return true;
    }

    currentPosition.latitude = parseCoordinate(fields[2], fields[3]);
    currentPosition.longitude = parseCoordinate(fields[4], fields[5]);
    currentPosition.fixQuality = static_cast<uint8_t>(qual);
    currentPosition.satellites = static_cast<uint8_t>(atoi(fields[7]));
    currentPosition.hdop = static_cast<float>(atof(fields[8]));
    currentPosition.altitude = static_cast<float>(atof(fields[9]));
    if (nf > 13 && fields[13][0] != '\0') {
        currentPosition.ageOfDiff = static_cast<float>(atof(fields[13]));
    }
    currentPosition.accuracy = (qual == GPS_FIX_RTK_FIXED) ? 0.02f :
                               (qual == GPS_FIX_RTK_FLOAT) ? 0.25f :
                               (currentPosition.hdop * 2.5f);
    currentPosition.timestamp = static_cast<uint32_t>(time(nullptr));
    currentPosition.lastUpdate = app_millis();
    currentPosition.valid = (fabs(currentPosition.latitude) <= 90.0 &&
                             fabs(currentPosition.longitude) <= 180.0 &&
                             (currentPosition.latitude != 0.0 || currentPosition.longitude != 0.0));
    return true;
}

bool GPSManager::parseRMC(const char* sentence) {
    char buf[256];
    strncpy(buf, sentence, sizeof(buf) - 1);
    buf[sizeof(buf) - 1] = '\0';

    char* fields[14] = {nullptr};
    int nf = 0;
    char* p = buf;
    while (nf < 14) {
        fields[nf++] = p;
        char* comma = strchr(p, ',');
        if (!comma) break;
        *comma = '\0';
        p = comma + 1;
    }
    if (nf < 9 || fields[2][0] != 'A') return false;

    currentPosition.speed = static_cast<float>(atof(fields[7])) * 0.514444f; // knots -> m/s
    currentPosition.course = static_cast<float>(atof(fields[8]));
    return true;
}

bool GPSManager::isPositionFresh(uint32_t maxAgeMs) {
    if (currentPosition.lastUpdate == 0) return false;
    return (app_millis() - currentPosition.lastUpdate) < maxAgeMs;
}

GPSPosition GPSManager::getPosition() { return currentPosition; }
bool GPSManager::hasValidFix() { return currentPosition.valid && isPositionFresh(Config::gps.GPS_TIMEOUT); }
bool GPSManager::hasRTKFix() {
    return hasValidFix() &&
           (currentPosition.fixQuality == GPS_FIX_RTK_FIXED ||
            currentPosition.fixQuality == GPS_FIX_RTK_FLOAT);
}
uint8_t GPSManager::getFixQuality() { return currentPosition.fixQuality; }
uint8_t GPSManager::getSatelliteCount() { return currentPosition.satellites; }
float GPSManager::getHorizontalAccuracy() { return currentPosition.accuracy; }

std::string GPSManager::getFixQualityString(uint8_t quality) {
    switch (quality) {
        case GPS_FIX_GPS:       return "GPS";
        case GPS_FIX_DGPS:      return "DGPS";
        case GPS_FIX_PPS:       return "PPS";
        case GPS_FIX_RTK_FIXED: return "RTK_FIXED";
        case GPS_FIX_RTK_FLOAT: return "RTK_FLOAT";
        default:                return "NO_FIX";
    }
}

std::string GPSManager::generateGGAMessage() {
    if (!hasValidFix()) {
        return Config::ntrip.gga_message;
    }

    time_t now = time(nullptr);
    struct tm tm_utc = {};
    gmtime_r(&now, &tm_utc);

    double abs_lat = fabs(currentPosition.latitude);
    int lat_deg = static_cast<int>(abs_lat);
    double lat_min = (abs_lat - lat_deg) * 60.0;
    char ns = (currentPosition.latitude >= 0.0) ? 'N' : 'S';

    double abs_lon = fabs(currentPosition.longitude);
    int lon_deg = static_cast<int>(abs_lon);
    double lon_min = (abs_lon - lon_deg) * 60.0;
    char ew = (currentPosition.longitude >= 0.0) ? 'E' : 'W';

    char body[128];
    snprintf(body, sizeof(body),
             "GPGGA,%02d%02d%02d.00,%02d%07.4f,%c,%03d%07.4f,%c,%u,%02u,%.1f,%.2f,M,0.0,M,,",
             tm_utc.tm_hour, tm_utc.tm_min, tm_utc.tm_sec,
             lat_deg, lat_min, ns,
             lon_deg, lon_min, ew,
             currentPosition.fixQuality,
             currentPosition.satellites,
             currentPosition.hdop,
             currentPosition.altitude);

    uint8_t cs = 0;
    for (const char* p = body; *p; p++) cs ^= static_cast<uint8_t>(*p);

    char full[144];
    snprintf(full, sizeof(full), "$%s*%02X", body, cs);
    return std::string(full);
}

void GPSManager::printStatus() {
    if (hasValidFix()) {
        ESP_LOGI(TAG, "GPS: %s sats=%u lat=%.7f lon=%.7f alt=%.2f m hdop=%.2f",
                 getFixQualityString(currentPosition.fixQuality).c_str(),
                 currentPosition.satellites,
                 currentPosition.latitude, currentPosition.longitude,
                 currentPosition.altitude, currentPosition.hdop);
    } else {
        ESP_LOGI(TAG, "GPS: No fix (rx=%lu ok=%lu err=%lu)",
                 (unsigned long)stats.messagesReceived,
                 (unsigned long)stats.messagesProcessed,
                 (unsigned long)stats.parseErrors);
    }
}
