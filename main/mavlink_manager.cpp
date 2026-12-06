#include "mavlink_manager.h"
#include "app_time.h"
#include "apriltag_manager.h"
#include "config.h"

#include <algorithm>
#include <math.h>
#include <string.h>
#include "esp_log.h"

static const char* TAG = "mavlink";

bool MAVLinkManager::initialized = false;
bool MAVLinkManager::enabled = false;
uart_port_t MAVLinkManager::uart_port = UART_NUM_2;
SemaphoreHandle_t MAVLinkManager::tx_mutex = nullptr;
uint8_t MAVLinkManager::sequence = 0;
uint8_t MAVLinkManager::rtcm_seq_id = 0;
uint32_t MAVLinkManager::last_heartbeat_ms = 0;
uint32_t MAVLinkManager::messages_sent = 0;
uint32_t MAVLinkManager::landing_targets_sent = 0;
uint32_t MAVLinkManager::rtcm_packets_sent = 0;

// Official MAVLink v2 wire layouts (fields ordered largest-to-smallest, extensions at end)
struct __attribute__((packed)) mav_heartbeat_v2_t {
    uint32_t custom_mode;
    uint8_t type;
    uint8_t autopilot;
    uint8_t base_mode;
    uint8_t system_status;
    uint8_t mavlink_version;
};

struct __attribute__((packed)) mav_landing_target_v2_t {
    // Base v1 fields (30 bytes)
    uint64_t time_usec;
    float angle_x;
    float angle_y;
    float distance;
    float size_x;
    float size_y;
    uint8_t target_num;
    uint8_t frame;
    // MAVLink v2 extension fields (30 bytes, exact ArduPilot wire order)
    float x;
    float y;
    float z;
    float q[4];
    uint8_t type;
    uint8_t position_valid;
};

struct __attribute__((packed)) mav_gps_rtcm_data_v2_t {
    uint8_t flags;
    uint8_t len;
    uint8_t data[180];
};

static_assert(sizeof(mav_heartbeat_v2_t) == 9, "HEARTBEAT payload must be 9 bytes");
static_assert(sizeof(mav_landing_target_v2_t) == 60, "LANDING_TARGET v2 payload must be 60 bytes");
static_assert(sizeof(mav_gps_rtcm_data_v2_t) == 182, "GPS_RTCM_DATA payload must be 182 bytes");

void MAVLinkManager::crcAccumulate(uint8_t b, uint16_t* crc) {
    uint8_t tmp = b ^ static_cast<uint8_t>(*crc & 0xFF);
    tmp ^= static_cast<uint8_t>(tmp << 4);
    *crc = static_cast<uint16_t>((*crc >> 8) ^ (static_cast<uint16_t>(tmp) << 8) ^
                                 (static_cast<uint16_t>(tmp) << 3) ^ (tmp >> 4));
}

uint16_t MAVLinkManager::crcCalculate(const uint8_t* data, size_t len, uint8_t crc_extra) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; i++) {
        crcAccumulate(data[i], &crc);
    }
    crcAccumulate(crc_extra, &crc);
    return crc;
}

uint16_t MAVLinkManager::packV2Message(uint8_t* out_buf, size_t out_buf_size,
                                       uint8_t sysid, uint8_t compid, uint8_t seq,
                                       uint32_t msgid, uint8_t crc_extra,
                                       const uint8_t* payload, uint8_t payload_len) {
    // MAVLink v2 zero-truncation of trailing zero bytes (min 1 byte)
    while (payload_len > 1 && payload[payload_len - 1] == 0) {
        payload_len--;
    }

    const size_t total_len = 10 + payload_len + 2; // 10-byte v2 header + payload + 2-byte CRC
    if (!out_buf || out_buf_size < total_len) return 0;

    out_buf[0] = MAVLINK_V2_STX;
    out_buf[1] = payload_len;
    out_buf[2] = 0; // incompat_flags
    out_buf[3] = 0; // compat_flags
    out_buf[4] = seq;
    out_buf[5] = sysid;
    out_buf[6] = compid;
    out_buf[7] = static_cast<uint8_t>(msgid & 0xFF);
    out_buf[8] = static_cast<uint8_t>((msgid >> 8) & 0xFF);
    out_buf[9] = static_cast<uint8_t>((msgid >> 16) & 0xFF);

    if (payload && payload_len > 0) {
        memcpy(out_buf + 10, payload, payload_len);
    }

    uint16_t crc = crcCalculate(out_buf + 1, 9 + payload_len, crc_extra);
    out_buf[10 + payload_len] = static_cast<uint8_t>(crc & 0xFF);
    out_buf[10 + payload_len + 1] = static_cast<uint8_t>((crc >> 8) & 0xFF);
    return static_cast<uint16_t>(total_len);
}

bool MAVLinkManager::init() {
    if (!Config::mavlink.enabled) {
        ESP_LOGI(TAG, "MAVLink disabled in configuration");
        return false;
    }
    if (initialized) return true;

    tx_mutex = xSemaphoreCreateMutex();
    if (!tx_mutex) return false;

    uart_config_t cfg = {};
    cfg.baud_rate = static_cast<int>(Config::mavlink.BAUD_RATE);
    cfg.data_bits = UART_DATA_8_BITS;
    cfg.parity = UART_PARITY_DISABLE;
    cfg.stop_bits = UART_STOP_BITS_1;
    cfg.flow_ctrl = UART_HW_FLOWCTRL_DISABLE;
    cfg.source_clk = UART_SCLK_DEFAULT;

    esp_err_t err = uart_driver_install(uart_port, 2048, 2048, 0, nullptr, 0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "uart_driver_install failed: %s", esp_err_to_name(err));
        return false;
    }
    ESP_ERROR_CHECK(uart_param_config(uart_port, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(
        uart_port,
        Config::pins.MAVLINK_UART_TX,
        Config::pins.MAVLINK_UART_RX,
        UART_PIN_NO_CHANGE,
        UART_PIN_NO_CHANGE
    ));

    initialized = true;
    enabled = true;
    last_heartbeat_ms = 0;

    ESP_LOGI(TAG, "MAVLink v2 initialized on UART2 (TX=GPIO%d RX=GPIO%d @ %lu baud)",
             Config::pins.MAVLINK_UART_TX, Config::pins.MAVLINK_UART_RX,
             (unsigned long)Config::mavlink.BAUD_RATE);

    sendHeartbeat();
    return true;
}

void MAVLinkManager::deinit() {
    if (!initialized) return;
    uart_driver_delete(uart_port);
    if (tx_mutex) {
        vSemaphoreDelete(tx_mutex);
        tx_mutex = nullptr;
    }
    initialized = false;
    enabled = false;
}

bool MAVLinkManager::sendFrame(const uint8_t* frame, size_t len) {
    if (!initialized || !enabled || !tx_mutex || !frame || len == 0) return false;
    if (xSemaphoreTake(tx_mutex, pdMS_TO_TICKS(50)) != pdTRUE) return false;
    int written = uart_write_bytes(uart_port, reinterpret_cast<const char*>(frame), len);
    xSemaphoreGive(tx_mutex);
    if (written == static_cast<int>(len)) {
        messages_sent++;
        return true;
    }
    return false;
}

void MAVLinkManager::update() {
    if (!initialized || !enabled) return;
    uint32_t now = app_millis();
    if (now - last_heartbeat_ms >= Config::mavlink.HEARTBEAT_INTERVAL) {
        sendHeartbeat();
        last_heartbeat_ms = now;
    }
}

bool MAVLinkManager::sendHeartbeat() {
    if (!initialized || !enabled) return false;

    mav_heartbeat_v2_t hb = {};
    hb.custom_mode = 0;
    hb.type = 30;            // MAV_TYPE_CAMERA
    hb.autopilot = 8;        // MAV_AUTOPILOT_INVALID
    hb.base_mode = 0;
    hb.system_status = 4;    // MAV_STATE_ACTIVE
    hb.mavlink_version = 3;

    uint8_t frame[32];
    uint16_t len = packV2Message(
        frame, sizeof(frame),
        Config::mavlink.SYSTEM_ID, Config::mavlink.COMPONENT_ID, sequence++,
        MAVLINK_MSG_ID_HEARTBEAT, MAVLINK_CRC_EXTRA_HEARTBEAT,
        reinterpret_cast<const uint8_t*>(&hb), sizeof(hb)
    );
    return (len > 0) && sendFrame(frame, len);
}

void MAVLinkManager::rotationMatrixToQuaternion(const float R[3][3], float q[4]) {
    float trace = R[0][0] + R[1][1] + R[2][2];
    if (trace > 0.0f) {
        float s = sqrtf(trace + 1.0f) * 2.0f;
        q[0] = 0.25f * s;
        q[1] = (R[2][1] - R[1][2]) / s;
        q[2] = (R[0][2] - R[2][0]) / s;
        q[3] = (R[1][0] - R[0][1]) / s;
    } else if (R[0][0] > R[1][1] && R[0][0] > R[2][2]) {
        float s = sqrtf(1.0f + R[0][0] - R[1][1] - R[2][2]) * 2.0f;
        q[0] = (R[2][1] - R[1][2]) / s;
        q[1] = 0.25f * s;
        q[2] = (R[0][1] + R[1][0]) / s;
        q[3] = (R[0][2] + R[2][0]) / s;
    } else if (R[1][1] > R[2][2]) {
        float s = sqrtf(1.0f + R[1][1] - R[0][0] - R[2][2]) * 2.0f;
        q[0] = (R[0][2] - R[2][0]) / s;
        q[1] = (R[0][1] + R[1][0]) / s;
        q[2] = 0.25f * s;
        q[3] = (R[1][2] + R[2][1]) / s;
    } else {
        float s = sqrtf(1.0f + R[2][2] - R[0][0] - R[1][1]) * 2.0f;
        q[0] = (R[1][0] - R[0][1]) / s;
        q[1] = (R[0][2] + R[2][0]) / s;
        q[2] = (R[1][2] + R[2][1]) / s;
        q[3] = 0.25f * s;
    }
    float norm = sqrtf(q[0]*q[0] + q[1]*q[1] + q[2]*q[2] + q[3]*q[3]);
    if (norm > 1e-6f) {
        q[0] /= norm; q[1] /= norm; q[2] /= norm; q[3] /= norm;
    } else {
        q[0] = 1.0f; q[1] = 0.0f; q[2] = 0.0f; q[3] = 0.0f;
    }
}

bool MAVLinkManager::sendLandingTarget(const AprilTagDetection& detection) {
    if (!initialized || !enabled || !Config::mavlink.send_landing_target) return false;

    float angle_x = 0.0f, angle_y = 0.0f, distance = 0.0f;
    if (!AprilTagManager::convertToMAVLinkTarget(detection, &angle_x, &angle_y, &distance)) {
        return false;
    }

    mav_landing_target_v2_t lt = {};
    lt.time_usec = app_micros();
    lt.angle_x = angle_x;
    lt.angle_y = angle_y;
    lt.distance = distance;
    lt.size_x = 0.0f;
    lt.size_y = 0.0f;
    lt.target_num = static_cast<uint8_t>(detection.id & 0xFF);
    lt.frame = MAV_FRAME_BODY_FRD;
    lt.type = LANDING_TARGET_TYPE_FIDUCIAL;

    if (detection.pose_valid) {
        lt.x = detection.translation[0];
        lt.y = detection.translation[1];
        lt.z = detection.translation[2];
        float q[4];
        rotationMatrixToQuaternion(detection.rotation, q);
        memcpy(lt.q, q, sizeof(q));
        lt.position_valid = 1;
    } else {
        lt.q[0] = 1.0f;
        lt.position_valid = 0;
    }

    uint8_t frame[96]; // 10 header + 60 payload + 2 CRC = 72 bytes max
    uint16_t len = packV2Message(
        frame, sizeof(frame),
        Config::mavlink.SYSTEM_ID, Config::mavlink.COMPONENT_ID, sequence++,
        MAVLINK_MSG_ID_LANDING_TARGET, MAVLINK_CRC_EXTRA_LANDING_TARGET,
        reinterpret_cast<const uint8_t*>(&lt), sizeof(lt)
    );
    if (len > 0 && sendFrame(frame, len)) {
        landing_targets_sent++;
        return true;
    }
    return false;
}

bool MAVLinkManager::sendRTCMData(const uint8_t* rtcm_data, uint16_t length) {
    if (!initialized || !enabled || !Config::mavlink.send_rtcm_data || !rtcm_data || length == 0) {
        return false;
    }

    // MAVLink GPS_RTCM_DATA supports up to 4 fragments of 180 bytes each (720 bytes max)
    if (length > 4 * 180) {
        ESP_LOGW(TAG, "RTCM message too large for MAVLink (%u > 720 bytes)", length);
        return false;
    }

    uint8_t seq_bits = static_cast<uint8_t>((rtcm_seq_id++ & 0x1F) << 3);
    bool fragmented = (length > 180);
    uint8_t frag_id = 0;
    uint16_t offset = 0;
    bool all_ok = true;

    while (offset < length) {
        uint8_t chunk = static_cast<uint8_t>(std::min<uint16_t>(180, length - offset));
        mav_gps_rtcm_data_v2_t pkt = {};
        pkt.flags = seq_bits;
        if (fragmented) {
            pkt.flags |= 0x01;
            pkt.flags |= static_cast<uint8_t>((frag_id & 0x03) << 1);
        }
        pkt.len = chunk;
        memcpy(pkt.data, rtcm_data + offset, chunk);

        uint8_t frame[220]; // 10 header + 182 payload + 2 CRC = 194 bytes max
        uint16_t frame_len = packV2Message(
            frame, sizeof(frame),
            Config::mavlink.SYSTEM_ID, Config::mavlink.COMPONENT_ID, sequence++,
            MAVLINK_MSG_ID_GPS_RTCM_DATA, MAVLINK_CRC_EXTRA_GPS_RTCM_DATA,
            reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt)
        );

        if (frame_len == 0 || !sendFrame(frame, frame_len)) {
            all_ok = false;
            break;
        }
        rtcm_packets_sent++;
        offset += chunk;
        frag_id++;
    }

    return all_ok;
}

bool MAVLinkManager::pollGpsSample(MavlinkGpsSample& out) {
    if (!initialized || !enabled) return false;

    static uint8_t rx_buf[300];
    static size_t rx_pos = 0;

    uint8_t byte_buf[64];
    int n = uart_read_bytes(uart_port, byte_buf, sizeof(byte_buf), 0);
    if (n <= 0) return false;

    bool got_sample = false;
    for (int i = 0; i < n; i++) {
        uint8_t b = byte_buf[i];
        if (rx_pos == 0) {
            if (b != MAVLINK_V2_STX && b != MAVLINK_V1_STX) continue;
        }
        if (rx_pos < sizeof(rx_buf)) {
            rx_buf[rx_pos++] = b;
        } else {
            rx_pos = 0;
            continue;
        }

        bool is_v2 = (rx_buf[0] == MAVLINK_V2_STX);
        size_t hdr_len = is_v2 ? 10 : 6;
        if (rx_pos < hdr_len) continue;

        uint8_t plen = rx_buf[1];
        size_t sig_len = (is_v2 && (rx_buf[2] & 0x01)) ? 13 : 0;
        size_t expected = hdr_len + plen + 2 + sig_len;
        if (expected > sizeof(rx_buf)) {
            rx_pos = 0;
            continue;
        }
        if (rx_pos < expected) continue;

        uint32_t msgid = is_v2
            ? (rx_buf[7] | (static_cast<uint32_t>(rx_buf[8]) << 8) | (static_cast<uint32_t>(rx_buf[9]) << 16))
            : rx_buf[5];

        uint8_t crc_extra = 0;
        bool relevant = false;
        if (msgid == MAVLINK_MSG_ID_GPS_RAW_INT) {
            crc_extra = MAVLINK_CRC_EXTRA_GPS_RAW_INT;
            relevant = true;
        } else if (msgid == MAVLINK_MSG_ID_GLOBAL_POS_INT) {
            crc_extra = MAVLINK_CRC_EXTRA_GLOBAL_POS_INT;
            relevant = true;
        }

        if (relevant) {
            uint16_t expected_crc = crcCalculate(rx_buf + 1, (hdr_len - 1) + plen, crc_extra);
            uint16_t rx_crc = static_cast<uint16_t>(rx_buf[hdr_len + plen]) |
                              (static_cast<uint16_t>(rx_buf[hdr_len + plen + 1]) << 8);
            if (expected_crc == rx_crc) {
                // Zero-extend MAVLink v2 truncated payload
                uint8_t payload[64] = {0};
                memcpy(payload, rx_buf + hdr_len, std::min<size_t>(plen, sizeof(payload)));

                if (msgid == MAVLINK_MSG_ID_GPS_RAW_INT) {
                    int32_t lat = 0, lon = 0, alt = 0;
                    uint16_t eph = 65535;
                    memcpy(&lat, payload + 8, 4);
                    memcpy(&lon, payload + 12, 4);
                    memcpy(&alt, payload + 16, 4);
                    memcpy(&eph, payload + 20, 2);
                    uint8_t fix_type = payload[28];
                    uint8_t sats = payload[29];
                    if (fix_type >= 2 && (lat != 0 || lon != 0)) {
                        out.latitude = lat * 1e-7;
                        out.longitude = lon * 1e-7;
                        out.altitude_msl = alt * 1e-3f;
                        out.hdop = (eph < 65535) ? (eph * 0.01f) : 99.9f;
                        out.fix_type = fix_type;
                        out.satellites = sats;
                        out.valid = true;
                        got_sample = true;
                    }
                } else if (msgid == MAVLINK_MSG_ID_GLOBAL_POS_INT) {
                    int32_t lat = 0, lon = 0, alt = 0;
                    memcpy(&lat, payload + 4, 4);
                    memcpy(&lon, payload + 8, 4);
                    memcpy(&alt, payload + 12, 4);
                    if (lat != 0 || lon != 0) {
                        out.latitude = lat * 1e-7;
                        out.longitude = lon * 1e-7;
                        out.altitude_msl = alt * 1e-3f;
                        out.valid = true;
                        got_sample = true;
                    }
                }
            }
        }
        rx_pos = 0;
    }

    return got_sample;
}

void MAVLinkManager::printStatistics() {
    ESP_LOGI(TAG, "MAVLink v2 stats: sent=%lu landing_targets=%lu rtcm_pkts=%lu",
             (unsigned long)messages_sent,
             (unsigned long)landing_targets_sent,
             (unsigned long)rtcm_packets_sent);
}
