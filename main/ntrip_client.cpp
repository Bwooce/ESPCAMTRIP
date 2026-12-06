#include "ntrip_client.h"
#include "app_time.h"
#include "config.h"
#include "gps_manager.h"
#include "mavlink_manager.h"
#include "system_state.h"
#include "wifi_manager.h"

#include <stdio.h>
#include <string.h>

#include "esp_crt_bundle.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "mbedtls/base64.h"
#include "sdkconfig.h"

#if CONFIG_ESPCAMTRIP_NTRIP_ATLAS_ENABLED
#include "ntrip_atlas_espidf.h"
#endif

static const char* TAG = "ntrip";

esp_tls_t* NtripClient::tlsConn = nullptr;
NtripClient::Statistics NtripClient::stats = {};
uint32_t NtripClient::lastGgaTime = 0;
uint32_t NtripClient::lastActivity = 0;
bool NtripClient::clientRunning = false;
uint8_t NtripClient::rtcmBuffer[RTCM_MAX_LENGTH + RTCM_HEADER_LENGTH + 3];
int NtripClient::rtcmBufferIndex = 0;
bool NtripClient::inMessage = false;
portMUX_TYPE NtripClient::ntripMux = portMUX_INITIALIZER_UNLOCKED;

const uint32_t NtripClient::crc24qtab[256] = {
    0x000000, 0x864CFB, 0x8AD50D, 0x0C99F6, 0x93E6E1, 0x15AA1A, 0x1933EC, 0x9F7F17,
    0xA18139, 0x27CDC2, 0x2B5434, 0xAD18CF, 0x3267D8, 0xB42B23, 0xB8B2D5, 0x3EFE2E,
    0xC54E89, 0x430272, 0x4F9B84, 0xC9D77F, 0x56A868, 0xD0E493, 0xDC7D65, 0x5A319E,
    0x64CFB0, 0xE2834B, 0xEE1ABD, 0x685646, 0xF72951, 0x7165AA, 0x7DFC5C, 0xFBB0A7,
    0x0CD1E9, 0x8A9D12, 0x8604E4, 0x00481F, 0x9F3708, 0x197BF3, 0x15E205, 0x93AEFE,
    0xAD50D0, 0x2B1C2B, 0x2785DD, 0xA1C926, 0x3EB631, 0xB8FACA, 0xB4633C, 0x322FC7,
    0xC99F60, 0x4FD39B, 0x434A6D, 0xC50696, 0x5A7981, 0xDC357A, 0xD0AC8C, 0x56E077,
    0x681E59, 0xEE52A2, 0xE2CB54, 0x6487AF, 0xFBF8B8, 0x7DB443, 0x712DB5, 0xF7614E,
    0x19A3D2, 0x9FEF29, 0x9376DF, 0x153A24, 0x8A4533, 0x0C09C8, 0x00903E, 0x86DCC5,
    0xB822EB, 0x3E6E10, 0x32F7E6, 0xB4BB1D, 0x2BC40A, 0xAD88F1, 0xA11107, 0x275DFC,
    0xDCED5B, 0x5AA1A0, 0x563856, 0xD074AD, 0x4F0BBA, 0xC94741, 0xC5DEB7, 0x43924C,
    0x7D6C62, 0xFB2099, 0xF7B96F, 0x71F594, 0xEE8A83, 0x68C678, 0x645F8E, 0xE21375,
    0x15723B, 0x933EC0, 0x9FA736, 0x19EBCD, 0x8694DA, 0x00D821, 0x0C41D7, 0x8A0D2C,
    0xB4F302, 0x32BFF9, 0x3E260F, 0xB86AF4, 0x2715E3, 0xA15918, 0xADC0EE, 0x2B8C15,
    0xD03CB2, 0x567049, 0x5AE9BF, 0xDCA544, 0x43DA53, 0xC596A8, 0xC90F5E, 0x4F43A5,
    0x71BD8B, 0xF7F170, 0xFB6886, 0x7D247D, 0xE25B6A, 0x641791, 0x688E67, 0xEEC29C,
    0x3347A4, 0xB50B5F, 0xB992A9, 0x3FDE52, 0xA0A145, 0x26EDBE, 0x2A7448, 0xAC38B3,
    0x92C69D, 0x148A66, 0x181390, 0x9E5F6B, 0x01207C, 0x876C87, 0x8BF571, 0x0DB98A,
    0xF6092D, 0x7045D6, 0x7CDC20, 0xFA90DB, 0x65EFCC, 0xE3A337, 0xEF3AC1, 0x69763A,
    0x578814, 0xD1C4EF, 0xDD5D19, 0x5B11E2, 0xC46EF5, 0x42220E, 0x4EBBF8, 0xC8F703,
    0x3F964D, 0xB9DAB6, 0xB54340, 0x330FBB, 0xAC70AC, 0x2A3C57, 0x26A5A1, 0xA0E95A,
    0x9E1774, 0x185B8F, 0x14C279, 0x928E82, 0x0DF195, 0x8BBD6E, 0x872498, 0x016863,
    0xFAD8C4, 0x7C943F, 0x700DC9, 0xF64132, 0x693E25, 0xEF72DE, 0xE3EB28, 0x65A7D3,
    0x5B59FD, 0xDD1506, 0xD18CF0, 0x57C00B, 0xC8BF1C, 0x4EF3E7, 0x426A11, 0xC426EA,
    0x2AE476, 0xACA88D, 0xA0317B, 0x267D80, 0xB90297, 0x3F4E6C, 0x33D79A, 0xB59B61,
    0x8B654F, 0x0D29B4, 0x01B042, 0x87FCB9, 0x1883AE, 0x9ECF55, 0x9256A3, 0x141A58,
    0xEFAAFF, 0x69E604, 0x657FF2, 0xE33309, 0x7C4C1E, 0xFA00E5, 0xF69913, 0x70D5E8,
    0x4E2BC6, 0xC8673D, 0xC4FECB, 0x42B230, 0xDDCD27, 0x5B81DC, 0x57182A, 0xD154D1,
    0x26359F, 0xA07964, 0xACE092, 0x2AAC69, 0xB5D37E, 0x339F85, 0x3F0673, 0xB94A88,
    0x87B4A6, 0x01F85D, 0x0D61AB, 0x8B2D50, 0x145247, 0x921EBC, 0x9E874A, 0x18CBB1,
    0xE37B16, 0x6537ED, 0x69AE1B, 0xEFE2E0, 0x709DF7, 0xF6D10C, 0xFA48FA, 0x7C0401,
    0x42FA2F, 0xC4B6D4, 0xC82F22, 0x4E63D9, 0xD11CCE, 0x575035, 0x5BC9C3, 0xDD8538
};

bool NtripClient::init() {
    memset(&stats, 0, sizeof(stats));
    rtcmBufferIndex = 0;
    inMessage = false;
    lastGgaTime = 0;
    lastActivity = app_millis();

#if CONFIG_ESPCAMTRIP_NTRIP_ATLAS_ENABLED
    ntrip_atlas_init_espidf();
#endif

#if CONFIG_ESPCAMTRIP_RTCM_OUTPUT_RAW
    ESP_LOGI(TAG, "NTRIP client initialized (output: RAW UART1)");
#else
    ESP_LOGI(TAG, "NTRIP client initialized (output: MAVLink v2 GPS_RTCM_DATA)");
#endif
    return true;
}

void NtripClient::startClient() {
    portENTER_CRITICAL(&ntripMux);
    clientRunning = true;
    stats.connected = false;
    stats.rtcmDataReceived = false;
    portEXIT_CRITICAL(&ntripMux);
}

void NtripClient::stopClient() {
    portENTER_CRITICAL(&ntripMux);
    clientRunning = false;
    stats.connected = false;
    portEXIT_CRITICAL(&ntripMux);
    disconnectNtrip();
}

void NtripClient::disconnectNtrip() {
    if (tlsConn) {
        esp_tls_conn_destroy(tlsConn);
        tlsConn = nullptr;
    }
    portENTER_CRITICAL(&ntripMux);
    stats.connected = false;
    portEXIT_CRITICAL(&ntripMux);
}

bool NtripClient::isConnected() {
    portENTER_CRITICAL(&ntripMux);
    bool c = stats.connected;
    portEXIT_CRITICAL(&ntripMux);
    return c;
}

bool NtripClient::isReceivingRTCM() {
    portENTER_CRITICAL(&ntripMux);
    bool r = stats.rtcmDataReceived && (app_millis() - stats.lastMessageTime < Config::ntrip.RTCM_TIMEOUT);
    portEXIT_CRITICAL(&ntripMux);
    return r;
}

NtripClient::Statistics NtripClient::getStatistics() {
    portENTER_CRITICAL(&ntripMux);
    Statistics copy = stats;
    portEXIT_CRITICAL(&ntripMux);
    return copy;
}

void NtripClient::printStatistics() {
    Statistics s = getStatistics();
    ESP_LOGI(TAG, "NTRIP: connected=%d rx_msgs=%lu valid=%lu fwd=%lu bytes=%lu attempts=%lu",
             s.connected, (unsigned long)s.messagesReceived, (unsigned long)s.messagesValidated,
             (unsigned long)s.messagesForwarded, (unsigned long)s.bytesReceived,
             (unsigned long)s.connectionAttempts);
}

void NtripClient::notifyActivity() {
    portENTER_CRITICAL(&ntripMux);
    lastActivity = app_millis();
    portEXIT_CRITICAL(&ntripMux);
    SystemState::updateNtripActivity();
}

bool NtripClient::isIdle() {
    portENTER_CRITICAL(&ntripMux);
    uint32_t last = lastActivity;
    portEXIT_CRITICAL(&ntripMux);
    return (app_millis() - last) > 5000;
}

uint32_t NtripClient::calculateCRC24Q(const uint8_t* buf, int len) {
    uint32_t crc = 0;
    for (int i = 0; i < len; i++) {
        crc = ((crc << 8) & 0xFFFFFF) ^ crc24qtab[(crc >> 16) ^ buf[i]];
    }
    return crc & 0xFFFFFF;
}

bool NtripClient::validateRtcmMessage(const uint8_t* buffer, int length) {
    if (length < RTCM_MIN_LENGTH || buffer[0] != RTCM_PREAMBLE) return false;
    int msgLen = ((buffer[1] & 0x03) << 8) | buffer[2];
    if (msgLen > RTCM_MAX_LENGTH || length < msgLen + RTCM_HEADER_LENGTH + 3) return false;

    uint32_t calc = calculateCRC24Q(buffer, msgLen + RTCM_HEADER_LENGTH);
    uint32_t recv = (static_cast<uint32_t>(buffer[msgLen + RTCM_HEADER_LENGTH]) << 16) |
                    (static_cast<uint32_t>(buffer[msgLen + RTCM_HEADER_LENGTH + 1]) << 8) |
                    static_cast<uint32_t>(buffer[msgLen + RTCM_HEADER_LENGTH + 2]);
    return calc == recv;
}

int NtripClient::extractRtcmMessageType(const uint8_t* buffer, int length) {
    if (length < 6 || buffer[0] != RTCM_PREAMBLE) return -1;
    return (buffer[3] << 4) | ((buffer[4] >> 4) & 0x0F);
}

bool NtripClient::shouldRelayMessage(int messageType) {
    static const uint16_t kL1List[] = {
        1005, 1006, 1019, 1020, 1033, 1042, 1044, 1046,
        1074, 1075, 1084, 1085, 1094, 1095, 1114, 1115, 1124, 1125
    };
    for (uint16_t t : kL1List) {
        if (t == messageType) return true;
    }
#if CONFIG_ESPCAMTRIP_RTCM_RELAY_ALL_BANDS
    static const uint16_t kL2L5List[] = {
        1076, 1077, 1086, 1087, 1096, 1097, 1116, 1117, 1126, 1127, 1128, 1129, 1136, 1137, 1230
    };
    for (uint16_t t : kL2L5List) {
        if (t == messageType) return true;
    }
#endif
    return false;
}

const char* NtripClient::getRtcmMessageDescription(int messageType) {
    switch (messageType) {
        case 1005: return "Stationary RTK ARP";
        case 1006: return "Stationary RTK ARP + Height";
        case 1033: return "Receiver/Antenna Descriptor";
        case 1074: return "GPS MSM4";
        case 1077: return "GPS MSM7";
        case 1084: return "GLONASS MSM4";
        case 1087: return "GLONASS MSM7";
        case 1094: return "Galileo MSM4";
        case 1097: return "Galileo MSM7";
        case 1124: return "BeiDou MSM4";
        case 1127: return "BeiDou MSM7";
        case 1230: return "GLONASS Code-Phase Biases";
        default:   return "RTCM3";
    }
}

void NtripClient::processRtcmData(const uint8_t* buffer, size_t size) {
    portENTER_CRITICAL(&ntripMux);
    stats.bytesReceived += static_cast<uint32_t>(size);
    portEXIT_CRITICAL(&ntripMux);

    for (size_t i = 0; i < size; i++) {
        uint8_t byte = buffer[i];
        if (!inMessage) {
            if (byte == RTCM_PREAMBLE) {
                rtcmBuffer[0] = byte;
                rtcmBufferIndex = 1;
                inMessage = true;
            }
            continue;
        }

        if (rtcmBufferIndex >= static_cast<int>(sizeof(rtcmBuffer))) {
            inMessage = false;
            rtcmBufferIndex = 0;
            continue;
        }

        rtcmBuffer[rtcmBufferIndex++] = byte;

        if (rtcmBufferIndex >= RTCM_MIN_LENGTH) {
            int msgLen = ((rtcmBuffer[1] & 0x03) << 8) | rtcmBuffer[2];
            int totalLen = msgLen + RTCM_HEADER_LENGTH + 3;
            if (msgLen > RTCM_MAX_LENGTH || totalLen > static_cast<int>(sizeof(rtcmBuffer))) {
                inMessage = false;
                rtcmBufferIndex = 0;
                continue;
            }

            if (rtcmBufferIndex >= totalLen) {
                portENTER_CRITICAL(&ntripMux);
                stats.messagesReceived++;
                portEXIT_CRITICAL(&ntripMux);

                if (validateRtcmMessage(rtcmBuffer, totalLen)) {
                    int msgType = extractRtcmMessageType(rtcmBuffer, totalLen);
                    portENTER_CRITICAL(&ntripMux);
                    stats.messagesValidated++;
                    portEXIT_CRITICAL(&ntripMux);

                    if (shouldRelayMessage(msgType)) {
                        bool sent = false;
#if CONFIG_ESPCAMTRIP_RTCM_OUTPUT_RAW
                        sent = GPSManager::sendRawRTCM(rtcmBuffer, static_cast<size_t>(totalLen));
#else
                        sent = MAVLinkManager::sendRTCMData(rtcmBuffer, static_cast<uint16_t>(totalLen));
#endif
                        if (sent) {
                            portENTER_CRITICAL(&ntripMux);
                            stats.messagesForwarded++;
                            stats.rtcmDataReceived = true;
                            stats.lastMessageTime = app_millis();
                            portEXIT_CRITICAL(&ntripMux);
                        }
                    }
                }
                inMessage = false;
                rtcmBufferIndex = 0;
            }
        }
    }
}

std::string NtripClient::createAuthHeader() {
    if (Config::ntrip.username.empty() && Config::ntrip.password.empty()) {
        return "";
    }
    std::string creds = Config::ntrip.username + ":" + Config::ntrip.password;
    size_t out_len = 0;
    mbedtls_base64_encode(nullptr, 0, &out_len,
                          reinterpret_cast<const unsigned char*>(creds.data()), creds.size());
    std::string b64(out_len, '\0');
    if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(&b64[0]), b64.size(), &out_len,
                              reinterpret_cast<const unsigned char*>(creds.data()), creds.size()) == 0) {
        b64.resize(out_len);
        return "Authorization: Basic " + b64 + "\r\n";
    }
    return "";
}

bool NtripClient::tryAtlasDiscovery(double latitude, double longitude) {
#if CONFIG_ESPCAMTRIP_NTRIP_ATLAS_ENABLED
    ESP_LOGI(TAG, "Running NTRIP Atlas discovery for (%.5f, %.5f)...", latitude, longitude);
    ntrip_best_service_t best = {};
    if (ntrip_atlas_discover_best(latitude, longitude, &best) == NTRIP_ATLAS_SUCCESS) {
        Config::ntrip.server = best.server;
        Config::ntrip.port = best.port;
        Config::ntrip.mountpoint = best.mountpoint;
        Config::ntrip.use_ssl = (best.ssl != 0);
        ESP_LOGI(TAG, "Atlas selected %s:%d/%s (%.1f km, ssl=%d)",
                 Config::ntrip.server.c_str(), Config::ntrip.port,
                 Config::ntrip.mountpoint.c_str(), best.distance_km, Config::ntrip.use_ssl);
        return true;
    }
    ESP_LOGW(TAG, "NTRIP Atlas found no reachable service");
#else
    (void)latitude;
    (void)longitude;
#endif
    return false;
}

bool NtripClient::tryAtlasDiscoveryWithLivePosition() {
    if (!GPSManager::hasValidFix()) return false;
    GPSPosition pos = GPSManager::getPosition();
    return tryAtlasDiscovery(pos.latitude, pos.longitude);
}

bool NtripClient::connectToNtrip() {
    disconnectNtrip();

    // If no manual server is configured, try NTRIP Atlas discovery
    if (Config::ntrip.server.empty() || Config::ntrip.mountpoint.empty()) {
        if (!tryAtlasDiscoveryWithLivePosition()) {
            ESP_LOGW(TAG, "No NTRIP server configured and no live GPS fix for Atlas discovery");
            return false;
        }
    }

    portENTER_CRITICAL(&ntripMux);
    stats.connectionAttempts++;
    portEXIT_CRITICAL(&ntripMux);

    ESP_LOGI(TAG, "Connecting to NTRIP caster %s:%d/%s (ssl=%d)",
             Config::ntrip.server.c_str(), Config::ntrip.port,
             Config::ntrip.mountpoint.c_str(), Config::ntrip.use_ssl);

    esp_tls_cfg_t cfg = {};
    cfg.timeout_ms = 10000;
    if (Config::ntrip.use_ssl) {
        cfg.crt_bundle_attach = esp_crt_bundle_attach;
    } else {
        cfg.is_plain_tcp = true;
    }

    tlsConn = esp_tls_init();
    if (!tlsConn) return false;

    int rc = esp_tls_conn_new_sync(
        Config::ntrip.server.c_str(),
        static_cast<int>(Config::ntrip.server.size()),
        Config::ntrip.port,
        &cfg,
        tlsConn
    );
    if (rc != 1) {
        ESP_LOGE(TAG, "Failed to connect to NTRIP caster");
        disconnectNtrip();
        return false;
    }

    std::string req = "GET /" + Config::ntrip.mountpoint + " HTTP/1.1\r\n"
                    + "Host: " + Config::ntrip.server + "\r\n"
                    + "Ntrip-Version: Ntrip/2.0\r\n"
                    + "User-Agent: NTRIP ESPCAMTRIP/3.0\r\n"
                    + createAuthHeader()
                    + "Connection: keep-alive\r\n\r\n";

    size_t written = 0;
    while (written < req.size()) {
        ssize_t w = esp_tls_conn_write(tlsConn, req.data() + written, req.size() - written);
        if (w > 0) {
            written += static_cast<size_t>(w);
        } else if (w == ESP_TLS_ERR_SSL_WANT_WRITE || w == ESP_TLS_ERR_SSL_WANT_READ) {
            app_delay_ms(10);
        } else {
            disconnectNtrip();
            return false;
        }
    }

    // Read response status line + headers without consuming trailing RTCM bytes
    uint8_t resp[512];
    size_t resp_len = 0;
    uint32_t start = app_millis();
    int body_offset = -1;
    bool status_ok = false;

    while (app_millis() - start < 10000 && resp_len < sizeof(resp) - 1) {
        ssize_t r = esp_tls_conn_read(tlsConn, resp + resp_len, sizeof(resp) - 1 - resp_len);
        if (r > 0) {
            resp_len += static_cast<size_t>(r);
            resp[resp_len] = '\0';
            char* resp_str = reinterpret_cast<char*>(resp);

            // NTRIP v1: "ICY 200 OK\r\n" has NO headers after the status line
            if (strncmp(resp_str, "ICY 200 OK", 10) == 0) {
                char* eol = strstr(resp_str, "\r\n");
                if (eol) {
                    status_ok = true;
                    body_offset = static_cast<int>((eol + 2) - resp_str);
                    break;
                }
            } else if (strstr(resp_str, "200 OK") != nullptr) {
                char* hdr_end = strstr(resp_str, "\r\n\r\n");
                if (hdr_end) {
                    status_ok = true;
                    body_offset = static_cast<int>((hdr_end + 4) - resp_str);
                    break;
                }
            } else if (strchr(resp_str, '\n') != nullptr) {
                ESP_LOGE(TAG, "NTRIP caster rejected request: %.80s", resp_str);
                disconnectNtrip();
                return false;
            }
        } else if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) {
            app_delay_ms(20);
        } else {
            disconnectNtrip();
            return false;
        }
    }

    if (!status_ok) {
        ESP_LOGE(TAG, "NTRIP handshake timed out");
        disconnectNtrip();
        return false;
    }

    portENTER_CRITICAL(&ntripMux);
    stats.connected = true;
    stats.lastMessageTime = app_millis();
    portEXIT_CRITICAL(&ntripMux);
    ESP_LOGI(TAG, "Connected to NTRIP caster");

    // Process any RTCM bytes that arrived in the same packet as the HTTP/ICY response
    if (body_offset >= 0 && static_cast<size_t>(body_offset) < resp_len) {
        processRtcmData(resp + body_offset, resp_len - static_cast<size_t>(body_offset));
    }

    lastGgaTime = 0; // Send initial GGA right away
    sendGgaToNtrip();
    return true;
}

void NtripClient::sendGgaToNtrip() {
    if (!tlsConn) return;
    uint32_t now = app_millis();
    if (lastGgaTime != 0 && (now - lastGgaTime) < Config::ntrip.GGA_INTERVAL) return;

    std::string gga = GPSManager::generateGGAMessage();
    if (gga.empty()) return;
    if (gga.back() != '\n') gga += "\r\n";

    ssize_t w = esp_tls_conn_write(tlsConn, gga.data(), gga.size());
    if (w > 0) {
        lastGgaTime = now;
    }
}

void ntripClientTask(void* parameter) {
    (void)parameter;
    esp_task_wdt_add(nullptr);

    NtripClient::init();
    NtripClient::startClient();

    uint8_t rx_buf[1024];

    while (true) {
        esp_task_wdt_reset();

        if (!WiFiManager::isConnected()) {
            NtripClient::disconnectNtrip();
            app_delay_ms(1000);
            continue;
        }

        if (!NtripClient::tlsConn) {
            if (!NtripClient::connectToNtrip()) {
                app_delay_ms(Config::wifi.RECONNECT_DELAY);
                continue;
            }
        }

        NtripClient::sendGgaToNtrip();

        ssize_t r = esp_tls_conn_read(NtripClient::tlsConn, rx_buf, sizeof(rx_buf));
        if (r > 0) {
            NtripClient::processRtcmData(rx_buf, static_cast<size_t>(r));
            NtripClient::notifyActivity();
        } else if (r == 0) {
            ESP_LOGW(TAG, "NTRIP caster closed connection");
            NtripClient::disconnectNtrip();
            app_delay_ms(1000);
        } else if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) {
            app_delay_ms(10);
        } else {
            ESP_LOGW(TAG, "NTRIP read error (%d), reconnecting", static_cast<int>(r));
            NtripClient::disconnectNtrip();
            app_delay_ms(1000);
        }
    }
}
