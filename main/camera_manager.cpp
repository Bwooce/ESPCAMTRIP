#include "camera_manager.h"
#include "config.h"
#include "exif_gps_static.h"
#include "gps_manager.h"
#include "psram_manager.h"
#include "storage_manager.h"
#include "system_state.h"
#include "wifi_manager.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include "cJSON.h"
#include "esp_log.h"

static const char* TAG = "camera_mgr";

bool CameraManager::initialized = false;
bool CameraManager::capturing = false;
int CameraManager::photoCount = 0;
std::string CameraManager::currentDirectory;
bool CameraManager::geotaggingEnabled = false;

camera_config_t CameraManager::getDefaultCameraConfig() {
    camera_config_t config = {};
    config.ledc_channel = LEDC_CHANNEL_0;
    config.ledc_timer = LEDC_TIMER_0;
    config.pin_d0 = Config::cameraPins.Y2_GPIO_NUM;
    config.pin_d1 = Config::cameraPins.Y3_GPIO_NUM;
    config.pin_d2 = Config::cameraPins.Y4_GPIO_NUM;
    config.pin_d3 = Config::cameraPins.Y5_GPIO_NUM;
    config.pin_d4 = Config::cameraPins.Y6_GPIO_NUM;
    config.pin_d5 = Config::cameraPins.Y7_GPIO_NUM;
    config.pin_d6 = Config::cameraPins.Y8_GPIO_NUM;
    config.pin_d7 = Config::cameraPins.Y9_GPIO_NUM;
    config.pin_xclk = Config::cameraPins.XCLK_GPIO_NUM;
    config.pin_pclk = Config::cameraPins.PCLK_GPIO_NUM;
    config.pin_vsync = Config::cameraPins.VSYNC_GPIO_NUM;
    config.pin_href = Config::cameraPins.HREF_GPIO_NUM;
    config.pin_sccb_sda = Config::cameraPins.SIOD_GPIO_NUM;
    config.pin_sccb_scl = Config::cameraPins.SIOC_GPIO_NUM;
    config.pin_pwdn = Config::cameraPins.PWDN_GPIO_NUM;
    config.pin_reset = Config::cameraPins.RESET_GPIO_NUM;
    config.xclk_freq_hz = static_cast<int>(Config::camera.XCLK_FREQ);
    config.pixel_format = PIXFORMAT_JPEG;
    config.frame_size = Config::camera.FRAME_SIZE;
    config.jpeg_quality = Config::camera.JPEG_QUALITY;
    config.fb_count = PSRAMManager::isAvailable() ? 2 : 1;
    config.fb_location = PSRAMManager::isAvailable() ? CAMERA_FB_IN_PSRAM : CAMERA_FB_IN_DRAM;
    config.grab_mode = CAMERA_GRAB_LATEST;
    return config;
}

bool CameraManager::init() {
    return initWithConfig(getDefaultCameraConfig());
}

bool CameraManager::initWithConfig(const camera_config_t& cfg) {
    if (initialized) {
        deinit();
    }
    esp_err_t err = esp_camera_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_camera_init failed: %s (0x%x)", esp_err_to_name(err), err);
        return false;
    }
    applyCameraSettings();
    initialized = true;
    ESP_LOGI(TAG, "Camera initialized (fmt=%d size=%d)", cfg.pixel_format, cfg.frame_size);
    return true;
}

void CameraManager::deinit() {
    if (initialized) {
        esp_camera_deinit();
        initialized = false;
        ESP_LOGI(TAG, "Camera deinitialized");
    }
}

void CameraManager::powerUp() {
    if (!initialized) init();
}

void CameraManager::powerDown() {
    if (initialized) deinit();
}

void CameraManager::applyCameraSettings() {
    sensor_t* s = esp_camera_sensor_get();
    if (!s) return;
    s->set_whitebal(s, 1);
    s->set_awb_gain(s, 1);
    s->set_exposure_ctrl(s, 1);
    s->set_gain_ctrl(s, 1);
}

bool CameraManager::setQuality(int quality) {
    if (!initialized) return false;
    sensor_t* s = esp_camera_sensor_get();
    return s && (s->set_quality(s, quality) == 0);
}

bool CameraManager::setFrameSize(framesize_t size) {
    if (!initialized) return false;
    sensor_t* s = esp_camera_sensor_get();
    return s && (s->set_framesize(s, size) == 0);
}

bool CameraManager::createCaptureDirectory() {
    if (!StorageManager::isMounted()) {
        ESP_LOGE(TAG, "Cannot create capture directory: SD card not mounted");
        return false;
    }
    currentDirectory = "/capture_" + WiFiManager::getCurrentTimestamp();
    if (!StorageManager::mkdir(currentDirectory)) {
        ESP_LOGE(TAG, "Failed to create directory %s", currentDirectory.c_str());
        return false;
    }
    SystemState::setCurrentDirectory(currentDirectory);
    return true;
}

bool CameraManager::startCapture() {
    if (!initialized && !init()) return false;
    if (!StorageManager::ensureMinimumSpace()) {
        ESP_LOGE(TAG, "Insufficient SD card space");
        return false;
    }
    if (!createCaptureDirectory()) return false;

    capturing = true;
    photoCount = 0;
    SystemState::setCapturing(true);
    SystemState::setCameraInUse(true);
    ESP_LOGI(TAG, "Capture started in %s", currentDirectory.c_str());
    return true;
}

void CameraManager::stopCapture() {
    capturing = false;
    SystemState::setCapturing(false);
    SystemState::setCameraInUse(false);
    ESP_LOGI(TAG, "Capture stopped (%d photos)", photoCount);
}

std::string CameraManager::generateFilename() {
    char buf[128];
    snprintf(buf, sizeof(buf), "%s/photo_%04d.jpg", currentDirectory.c_str(), photoCount);
    return std::string(buf);
}

std::string CameraManager::generateGeotaggedFilename() {
    if (!GPSManager::hasValidFix()) {
        return generateFilename();
    }
    GPSPosition pos = GPSManager::getPosition();
    char ns = (pos.latitude >= 0.0) ? 'N' : 'S';
    char ew = (pos.longitude >= 0.0) ? 'E' : 'W';
    const char* fixTag = (pos.fixQuality == GPS_FIX_RTK_FIXED) ? "RTK" :
                         (pos.fixQuality == GPS_FIX_RTK_FLOAT) ? "FLT" : "GPS";
    char buf[160];
    snprintf(buf, sizeof(buf), "%s/photo_%04d_%c%.4f_%c%.4f_%s.jpg",
             currentDirectory.c_str(), photoCount,
             ns, fabs(pos.latitude), ew, fabs(pos.longitude), fixTag);
    return std::string(buf);
}

bool CameraManager::capturePhoto() {
    if (!initialized || !capturing) return false;

    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) {
        ESP_LOGE(TAG, "esp_camera_fb_get failed");
        return false;
    }

    std::string filename = generateFilename();
    bool ok = StorageManager::writeFileAtomic(filename, fb->buf, fb->len);
    size_t len = fb->len;
    esp_camera_fb_return(fb);

    if (ok) {
        photoCount++;
        SystemState::incrementPhotoCount();
        ESP_LOGI(TAG, "Saved %s (%u bytes)", filename.c_str(), (unsigned)len);
    }
    return ok;
}

bool CameraManager::captureGeotaggedPhoto() {
    if (!initialized || !capturing) return false;
    if (!geotaggingEnabled || !GPSManager::hasValidFix()) {
        return capturePhoto();
    }

    camera_fb_t* fb = esp_camera_fb_get();
    if (!fb) {
        ESP_LOGE(TAG, "esp_camera_fb_get failed");
        return false;
    }

    GPSPosition pos = GPSManager::getPosition();
    StaticEXIFGPS::updateGPS(pos.latitude, pos.longitude, pos.altitude, pos.timestamp, pos.fixQuality);

    size_t max_size = fb->len + StaticEXIFGPS::getHeaderSize() + 16;
    uint8_t* out_buf = static_cast<uint8_t*>(PSRAMManager::allocateCameraBuffer(max_size));
    std::string filename = generateGeotaggedFilename();
    bool ok = false;

    if (out_buf) {
        memcpy(out_buf, fb->buf, fb->len);
        size_t final_len = StaticEXIFGPS::embedIntoJPEG(out_buf, fb->len, max_size);
        if (final_len > 0) {
            ok = StorageManager::writeFileAtomic(filename, out_buf, final_len);
        } else {
            ok = StorageManager::writeFileAtomic(filename, fb->buf, fb->len);
        }
        PSRAMManager::deallocate(out_buf);
    } else {
        ok = StorageManager::writeFileAtomic(filename, fb->buf, fb->len);
    }

    esp_camera_fb_return(fb);

    if (ok) {
        saveGPSMetadata(filename);
        photoCount++;
        SystemState::incrementPhotoCount();
        ESP_LOGI(TAG, "Saved geotagged photo %s", filename.c_str());
    }
    return ok;
}

bool CameraManager::saveGPSMetadata(const std::string& photoFilename) {
    GPSPosition pos = GPSManager::getPosition();
    cJSON* root = cJSON_CreateObject();
    if (!root) return false;

    cJSON_AddNumberToObject(root, "lat", pos.latitude);
    cJSON_AddNumberToObject(root, "lon", pos.longitude);
    cJSON_AddNumberToObject(root, "alt_m", pos.altitude);
    cJSON_AddNumberToObject(root, "hdop", pos.hdop);
    cJSON_AddNumberToObject(root, "accuracy_m", pos.accuracy);
    cJSON_AddNumberToObject(root, "satellites", pos.satellites);
    cJSON_AddStringToObject(root, "fix", GPSManager::getFixQualityString(pos.fixQuality).c_str());

    char* printed = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!printed) return false;

    std::string metaFile = photoFilename + ".json";
    bool ok = StorageManager::writeFileAtomic(
        metaFile, reinterpret_cast<const uint8_t*>(printed), strlen(printed));
    cJSON_free(printed);
    return ok;
}
