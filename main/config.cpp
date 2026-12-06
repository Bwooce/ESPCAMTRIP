#include "config.h"
#include "storage_manager.h"
#include "cJSON.h"
#include "esp_log.h"
#include <vector>

static const char* TAG = "config";

namespace Config {

WiFiConfig wifi;
S3Config s3;
NtripConfig ntrip;
GPSConfig gps;
MAVLinkConfig mavlink;
PinConfig pins;
CameraPins cameraPins;
TimingConfig timing;
StorageConfig storage;
PowerConfig power;
UploadConfig upload;
CameraConfig camera;
CameraModeConfig cameraMode;
AprilTagConfig apriltag;

static void readStr(cJSON* obj, const char* key, std::string& dst) {
    if (!obj) return;
    cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsString(item) && item->valuestring) {
        dst = item->valuestring;
    }
}

static void readBool(cJSON* obj, const char* key, bool& dst) {
    if (!obj) return;
    cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsBool(item)) {
        dst = cJSON_IsTrue(item);
    }
}

static void readInt(cJSON* obj, const char* key, int& dst) {
    if (!obj) return;
    cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(item)) {
        dst = item->valueint;
    }
}

static void readU32(cJSON* obj, const char* key, uint32_t& dst) {
    if (!obj) return;
    cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(item) && item->valueint >= 0) {
        dst = static_cast<uint32_t>(item->valueint);
    }
}

static void readFloat(cJSON* obj, const char* key, float& dst) {
    if (!obj) return;
    cJSON* item = cJSON_GetObjectItemCaseSensitive(obj, key);
    if (cJSON_IsNumber(item)) {
        dst = static_cast<float>(item->valuedouble);
    }
}

bool loadFromFile() {
    if (!StorageManager::isMounted()) {
        ESP_LOGW(TAG, "SD card not mounted; using default configuration");
        return false;
    }

    if (!StorageManager::exists(storage.CONFIG_FILE)) {
        ESP_LOGW(TAG, "Config file %s not found; using defaults", storage.CONFIG_FILE);
        return false;
    }

    std::vector<uint8_t> raw;
    if (!StorageManager::readFileAtomic(storage.CONFIG_FILE, raw) || raw.empty()) {
        ESP_LOGE(TAG, "Failed to read config file %s", storage.CONFIG_FILE);
        return false;
    }
    raw.push_back('\0');

    cJSON* root = cJSON_Parse(reinterpret_cast<const char*>(raw.data()));
    if (!root) {
        ESP_LOGE(TAG, "Failed to parse JSON in %s", storage.CONFIG_FILE);
        return false;
    }

    cJSON* jwifi = cJSON_GetObjectItemCaseSensitive(root, "wifi");
    readStr(jwifi, "ssid", wifi.ssid);
    readStr(jwifi, "password", wifi.password);

    cJSON* js3 = cJSON_GetObjectItemCaseSensitive(root, "s3");
    readStr(js3, "access_key", s3.access_key);
    readStr(js3, "secret_key", s3.secret_key);
    readStr(js3, "region", s3.region);
    readStr(js3, "bucket", s3.bucket);

    cJSON* jntrip = cJSON_GetObjectItemCaseSensitive(root, "ntrip");
    readBool(jntrip, "enabled", ntrip.enabled);
    readStr(jntrip, "server", ntrip.server);
    readInt(jntrip, "port", ntrip.port);
    readStr(jntrip, "mountpoint", ntrip.mountpoint);
    readStr(jntrip, "username", ntrip.username);
    readStr(jntrip, "password", ntrip.password);
    readStr(jntrip, "gga_message", ntrip.gga_message);
    readBool(jntrip, "use_ssl", ntrip.use_ssl);

    cJSON* jgps = cJSON_GetObjectItemCaseSensitive(root, "gps");
    readBool(jgps, "enabled", gps.enabled);
    readBool(jgps, "enable_geotagging", gps.enable_geotagging);
    readBool(jgps, "debug_output", gps.debug_output);

    cJSON* jmav = cJSON_GetObjectItemCaseSensitive(root, "mavlink");
    readBool(jmav, "enabled", mavlink.enabled);
    readBool(jmav, "send_landing_target", mavlink.send_landing_target);
    readBool(jmav, "send_rtcm_data", mavlink.send_rtcm_data);

    cJSON* jtiming = cJSON_GetObjectItemCaseSensitive(root, "timing");
    readU32(jtiming, "CAPTURE_INTERVAL", timing.CAPTURE_INTERVAL);

    cJSON* jstorage = cJSON_GetObjectItemCaseSensitive(root, "storage");
    readU32(jstorage, "DIRECTORY_RETENTION_DAYS", storage.DIRECTORY_RETENTION_DAYS);

    cJSON* jpower = cJSON_GetObjectItemCaseSensitive(root, "power");
    readBool(jpower, "ENABLE_OPTIMIZATION", power.ENABLE_OPTIMIZATION);
    readBool(jpower, "SLEEP_BETWEEN_CAPTURES", power.SLEEP_BETWEEN_CAPTURES);
    readBool(jpower, "CAMERA_POWER_MANAGEMENT", power.CAMERA_POWER_MANAGEMENT);
    readU32(jpower, "IDLE_TIMEOUT_MS", power.IDLE_TIMEOUT_MS);
    readU32(jpower, "DEEP_SLEEP_TIMEOUT_MS", power.DEEP_SLEEP_TIMEOUT_MS);
    readU32(jpower, "CPU_FREQ_CAPTURE", power.CPU_FREQ_CAPTURE);
    readU32(jpower, "CPU_FREQ_NORMAL", power.CPU_FREQ_NORMAL);
    readU32(jpower, "CPU_FREQ_IDLE", power.CPU_FREQ_IDLE);

    cJSON* jupload = cJSON_GetObjectItemCaseSensitive(root, "upload");
    readBool(jupload, "AUTO_UPLOAD", upload.AUTO_UPLOAD);
    readBool(jupload, "DELETE_AFTER_UPLOAD", upload.DELETE_AFTER_UPLOAD);

    cJSON* jcam = cJSON_GetObjectItemCaseSensitive(root, "camera");
    if (jcam) {
        int q = camera.JPEG_QUALITY;
        readInt(jcam, "JPEG_QUALITY", q);
        if (q >= 0 && q <= 63) camera.JPEG_QUALITY = static_cast<uint8_t>(q);
        int fs = static_cast<int>(camera.FRAME_SIZE);
        readInt(jcam, "FRAME_SIZE", fs);
        if (fs >= 0 && fs < FRAMESIZE_INVALID) camera.FRAME_SIZE = static_cast<framesize_t>(fs);
    }

    cJSON* jat = cJSON_GetObjectItemCaseSensitive(root, "apriltag");
    readBool(jat, "enabled", apriltag.enabled);
    readFloat(jat, "quad_decimate", apriltag.quad_decimate);
    readFloat(jat, "decision_margin", apriltag.decision_margin);
    readFloat(jat, "tag_size_m", apriltag.tag_size_m);
    readFloat(jat, "focal_length_px", apriltag.focal_length_px);

    cJSON_Delete(root);
    ESP_LOGI(TAG, "Configuration loaded from %s", storage.CONFIG_FILE);
    printConfig();
    return true;
}

bool saveToFile() {
    if (!StorageManager::isMounted()) {
        return false;
    }

    cJSON* root = cJSON_CreateObject();
    if (!root) return false;

    cJSON* jwifi = cJSON_AddObjectToObject(root, "wifi");
    cJSON_AddStringToObject(jwifi, "ssid", wifi.ssid.c_str());
    cJSON_AddStringToObject(jwifi, "password", wifi.password.c_str());

    cJSON* js3 = cJSON_AddObjectToObject(root, "s3");
    cJSON_AddStringToObject(js3, "access_key", s3.access_key.c_str());
    cJSON_AddStringToObject(js3, "secret_key", s3.secret_key.c_str());
    cJSON_AddStringToObject(js3, "region", s3.region.c_str());
    cJSON_AddStringToObject(js3, "bucket", s3.bucket.c_str());

    cJSON* jntrip = cJSON_AddObjectToObject(root, "ntrip");
    cJSON_AddBoolToObject(jntrip, "enabled", ntrip.enabled);
    cJSON_AddStringToObject(jntrip, "server", ntrip.server.c_str());
    cJSON_AddNumberToObject(jntrip, "port", ntrip.port);
    cJSON_AddStringToObject(jntrip, "mountpoint", ntrip.mountpoint.c_str());
    cJSON_AddStringToObject(jntrip, "username", ntrip.username.c_str());
    cJSON_AddStringToObject(jntrip, "password", ntrip.password.c_str());
    cJSON_AddStringToObject(jntrip, "gga_message", ntrip.gga_message.c_str());
    cJSON_AddBoolToObject(jntrip, "use_ssl", ntrip.use_ssl);

    cJSON* jtiming = cJSON_AddObjectToObject(root, "timing");
    cJSON_AddNumberToObject(jtiming, "CAPTURE_INTERVAL", timing.CAPTURE_INTERVAL);

    cJSON* jcam = cJSON_AddObjectToObject(root, "camera");
    cJSON_AddNumberToObject(jcam, "JPEG_QUALITY", camera.JPEG_QUALITY);
    cJSON_AddNumberToObject(jcam, "FRAME_SIZE", static_cast<int>(camera.FRAME_SIZE));

    char* printed = cJSON_Print(root);
    cJSON_Delete(root);
    if (!printed) return false;

    bool ok = StorageManager::writeFileAtomic(
        storage.CONFIG_FILE,
        reinterpret_cast<const uint8_t*>(printed),
        strlen(printed)
    );
    cJSON_free(printed);
    return ok;
}

void printConfig() {
    ESP_LOGI(TAG, "WiFi SSID: %s", wifi.ssid.empty() ? "<unset>" : wifi.ssid.c_str());
    ESP_LOGI(TAG, "S3: bucket=%s region=%s",
             s3.bucket.empty() ? "<unset>" : s3.bucket.c_str(),
             s3.region.c_str());
    ESP_LOGI(TAG, "NTRIP: enabled=%d server=%s:%d/%s ssl=%d",
             ntrip.enabled,
             ntrip.server.empty() ? "<atlas>" : ntrip.server.c_str(),
             ntrip.port,
             ntrip.mountpoint.c_str(),
             ntrip.use_ssl);
    ESP_LOGI(TAG, "Camera: quality=%u frame_size=%d interval=%lu ms",
             camera.JPEG_QUALITY, static_cast<int>(camera.FRAME_SIZE),
             (unsigned long)timing.CAPTURE_INTERVAL);
    ESP_LOGI(TAG, "Pins: cap=%d upl=%d led=%d gps_tx=%d gps_rx=%d mav_tx=%d mav_rx=%d",
             pins.CAPTURE_TRIGGER_PIN, pins.UPLOAD_TRIGGER_PIN, pins.LED_STATUS_PIN,
             pins.RTCM_UART_TX, pins.GPS_UART_RX, pins.MAVLINK_UART_TX, pins.MAVLINK_UART_RX);
}

} // namespace Config
