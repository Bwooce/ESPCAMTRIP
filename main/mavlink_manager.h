#ifndef MAVLINK_MANAGER_H
#define MAVLINK_MANAGER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

struct AprilTagDetection;

// MAVLink v2 protocol constants
#define MAVLINK_V2_STX                   0xFD
#define MAVLINK_V1_STX                   0xFE
#define MAVLINK_MSG_ID_HEARTBEAT         0
#define MAVLINK_MSG_ID_GPS_RAW_INT       24
#define MAVLINK_MSG_ID_GLOBAL_POS_INT    33
#define MAVLINK_MSG_ID_LANDING_TARGET    149
#define MAVLINK_MSG_ID_GPS_RTCM_DATA     233

#define MAVLINK_CRC_EXTRA_HEARTBEAT      50
#define MAVLINK_CRC_EXTRA_GPS_RAW_INT    24
#define MAVLINK_CRC_EXTRA_GLOBAL_POS_INT 104
#define MAVLINK_CRC_EXTRA_LANDING_TARGET 200
#define MAVLINK_CRC_EXTRA_GPS_RTCM_DATA  35

#define MAV_FRAME_BODY_FRD               12
#define LANDING_TARGET_TYPE_FIDUCIAL     2

struct MavlinkGpsSample {
    double latitude;
    double longitude;
    float altitude_msl;
    float hdop;
    uint8_t fix_type;
    uint8_t satellites;
    bool valid;
};

class MAVLinkManager {
public:
    static bool init();
    static void deinit();
    static bool isInitialized() { return initialized; }
    static bool isEnabled() { return enabled; }
    static void setEnabled(bool en) { enabled = en; }

    static void update();

    static bool sendHeartbeat();
    static bool sendLandingTarget(const AprilTagDetection& detection);
    static bool sendRTCMData(const uint8_t* rtcm_data, uint16_t length);

    // Poll incoming MAVLink GPS frames (for GPS_INPUT_MAVLINK mode)
    static bool pollGpsSample(MavlinkGpsSample& out);

    // Exposed for unit testing / verification
    static uint16_t packV2Message(uint8_t* out_buf, size_t out_buf_size,
                                  uint8_t sysid, uint8_t compid, uint8_t seq,
                                  uint32_t msgid, uint8_t crc_extra,
                                  const uint8_t* payload, uint8_t payload_len);
    static uint16_t crcCalculate(const uint8_t* data, size_t len, uint8_t crc_extra);

    static uint32_t getMessagesSent() { return messages_sent; }
    static uint32_t getLandingTargetsSent() { return landing_targets_sent; }
    static uint32_t getRtcmPacketsSent() { return rtcm_packets_sent; }
    static void printStatistics();

private:
    static bool initialized;
    static bool enabled;
    static uart_port_t uart_port;
    static SemaphoreHandle_t tx_mutex;
    static uint8_t sequence;
    static uint8_t rtcm_seq_id;
    static uint32_t last_heartbeat_ms;
    static uint32_t messages_sent;
    static uint32_t landing_targets_sent;
    static uint32_t rtcm_packets_sent;

    static void crcAccumulate(uint8_t b, uint16_t* crc);
    static void rotationMatrixToQuaternion(const float R[3][3], float q[4]);
    static bool sendFrame(const uint8_t* frame, size_t len);
};

#endif // MAVLINK_MANAGER_H
