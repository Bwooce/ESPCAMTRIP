#ifndef CONFIG_H
#define CONFIG_H

#include <stdint.h>
#include <stddef.h>
#include <string>
#include "sdkconfig.h"
#include "esp_camera.h"

namespace Config {

struct WiFiConfig {
    std::string ssid;
    std::string password;
    uint32_t CONNECTION_TIMEOUT = 10000;
    uint32_t RECONNECT_DELAY = 5000;
    uint8_t MAX_RECONNECT_ATTEMPTS = 5;
};

struct S3Config {
    std::string access_key;
    std::string secret_key;
    std::string region = "ap-southeast-2";
    std::string bucket;
    size_t UPLOAD_BUFFER_SIZE = 4096;
    size_t MAX_UPLOAD_RETRIES = 3;
};

struct NtripConfig {
    bool enabled = true;
    std::string server;
    int port = 443;
    std::string mountpoint;
    std::string username;
    std::string password;
    std::string gga_message;
    bool use_ssl = true;
    uint32_t RTCM_TIMEOUT = 10000;
    uint32_t GGA_INTERVAL = 10000;
};

struct GPSConfig {
    bool enabled = true;
    uint32_t GPS_UPDATE_RATE = 5;
    uint32_t GPS_TIMEOUT = 5000;
    float MIN_HDOP = 2.0f;
    uint8_t MIN_SATELLITES = 4;
    bool enable_geotagging = true;
    bool debug_output = false;
};

struct MAVLinkConfig {
    bool enabled = true;
    uint32_t BAUD_RATE = CONFIG_ESPCAMTRIP_MAVLINK_UART_BAUD_RATE;
    uint8_t SYSTEM_ID = 1;
    uint8_t COMPONENT_ID = 100; // MAV_COMP_ID_CAMERA
    uint8_t TARGET_SYSTEM = 1;
    uint8_t TARGET_COMPONENT = 1;
    uint32_t HEARTBEAT_INTERVAL = 1000;
    bool send_landing_target = true;
    bool send_rtcm_data = true;
};

struct PinConfig {
    int8_t CAPTURE_TRIGGER_PIN = CONFIG_ESPCAMTRIP_PIN_CAPTURE_BTN;
    int8_t UPLOAD_TRIGGER_PIN = CONFIG_ESPCAMTRIP_PIN_UPLOAD_BTN;
    int8_t LED_STATUS_PIN = CONFIG_ESPCAMTRIP_PIN_LED_STATUS;
    int8_t RTCM_UART_TX = CONFIG_ESPCAMTRIP_PIN_GPS_UART_TX;
    int8_t GPS_UART_RX = CONFIG_ESPCAMTRIP_PIN_GPS_UART_RX;
    int8_t MAVLINK_UART_TX = CONFIG_ESPCAMTRIP_PIN_MAVLINK_UART_TX;
    int8_t MAVLINK_UART_RX = CONFIG_ESPCAMTRIP_PIN_MAVLINK_UART_RX;
    int8_t BATTERY_ADC_PIN = CONFIG_ESPCAMTRIP_PIN_BATTERY_ADC;
};

// XIAO ESP32S3 Sense DVP Camera pins
struct CameraPins {
    int8_t PWDN_GPIO_NUM = -1;
    int8_t RESET_GPIO_NUM = -1;
    uint8_t XCLK_GPIO_NUM = 10;
    uint8_t SIOD_GPIO_NUM = 40;
    uint8_t SIOC_GPIO_NUM = 39;
    uint8_t Y9_GPIO_NUM = 48;
    uint8_t Y8_GPIO_NUM = 11;
    uint8_t Y7_GPIO_NUM = 12;
    uint8_t Y6_GPIO_NUM = 14;
    uint8_t Y5_GPIO_NUM = 16;
    uint8_t Y4_GPIO_NUM = 18;
    uint8_t Y3_GPIO_NUM = 17;
    uint8_t Y2_GPIO_NUM = 15;
    uint8_t VSYNC_GPIO_NUM = 38;
    uint8_t HREF_GPIO_NUM = 47;
    uint8_t PCLK_GPIO_NUM = 13;
};

struct TimingConfig {
    uint32_t CAPTURE_INTERVAL = 500;
    uint32_t DEBOUNCE_DELAY = 50;
    uint32_t WATCHDOG_TIMEOUT = 15000;
};

struct StorageConfig {
    uint32_t MIN_FREE_SPACE_MB = 1024;
    uint32_t DIRECTORY_RETENTION_DAYS = 7;
    const char* MOUNT_POINT = "/sdcard";
    const char* UPLOAD_TRACKING_FILE = "/upload_status.txt";
    const char* CONFIG_FILE = "/config.json";
    const char* ERROR_LOG_FILE = "/error_log.txt";
};

struct PowerConfig {
    bool ENABLE_OPTIMIZATION = true;
    bool SLEEP_BETWEEN_CAPTURES = false;
    bool CAMERA_POWER_MANAGEMENT = true;
    uint32_t IDLE_TIMEOUT_MS = 30000;
    uint32_t DEEP_SLEEP_TIMEOUT_MS = 300000;
    uint32_t CPU_FREQ_CAPTURE = 240;
    uint32_t CPU_FREQ_NORMAL = 160;
    uint32_t CPU_FREQ_IDLE = 80;
};

struct UploadConfig {
    bool AUTO_UPLOAD = false;
    bool DELETE_AFTER_UPLOAD = false;
};

struct CameraConfig {
    uint8_t JPEG_QUALITY = 10;
    framesize_t FRAME_SIZE = FRAMESIZE_UXGA;
    uint32_t XCLK_FREQ = 20000000;
};

enum CameraMode {
    CAMERA_MODE_MISSION,
    CAMERA_MODE_LANDING,
    CAMERA_MODE_IDLE
};

struct CameraModeConfig {
    framesize_t MISSION_FRAME_SIZE = FRAMESIZE_UXGA;
    pixformat_t MISSION_PIXEL_FORMAT = PIXFORMAT_JPEG;
    uint32_t MISSION_CAPTURE_INTERVAL = 500;
    uint8_t MISSION_JPEG_QUALITY = 10;

    framesize_t LANDING_FRAME_SIZE = FRAMESIZE_VGA;
    pixformat_t LANDING_PIXEL_FORMAT = PIXFORMAT_GRAYSCALE;
    uint32_t LANDING_CAPTURE_INTERVAL = 100;
    uint8_t LANDING_JPEG_QUALITY = 15;

    CameraMode current_mode = CAMERA_MODE_IDLE;
    bool auto_switch_enabled = false;
};

struct AprilTagConfig {
    bool enabled = true;
    const char* family = "tag36h11";
    float quad_decimate = 2.0f;
    int nthreads = 1;
    float decision_margin = 10.0f;
    float tag_size_m = 0.165f;
    float focal_length_px = 500.0f;
    float cx = 320.0f;
    float cy = 240.0f;
    uint8_t target_detection_rate = 10;
    float max_detection_distance = 5.0f;
};

extern WiFiConfig wifi;
extern S3Config s3;
extern NtripConfig ntrip;
extern GPSConfig gps;
extern MAVLinkConfig mavlink;
extern PinConfig pins;
extern CameraPins cameraPins;
extern TimingConfig timing;
extern StorageConfig storage;
extern PowerConfig power;
extern UploadConfig upload;
extern CameraConfig camera;
extern CameraModeConfig cameraMode;
extern AprilTagConfig apriltag;

bool loadFromFile();
bool saveToFile();
void printConfig();

} // namespace Config

#endif // CONFIG_H
