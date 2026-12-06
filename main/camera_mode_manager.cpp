#include "camera_mode_manager.h"
#include "app_time.h"
#include "apriltag_manager.h"
#include "camera_manager.h"
#include "psram_manager.h"
#include "esp_log.h"

static const char* TAG = "cam_mode";

CameraMode CameraModeManager::currentMode = Config::CAMERA_MODE_IDLE;
uint32_t CameraModeManager::lastCaptureTime = 0;
uint32_t CameraModeManager::captureStartTime = 0;
CameraModeManager::ModeStats CameraModeManager::missionStats;
CameraModeManager::ModeStats CameraModeManager::landingStats;

bool CameraModeManager::init() {
    missionStats.reset();
    landingStats.reset();
    currentMode = Config::CAMERA_MODE_IDLE;
    lastCaptureTime = 0;

    if (Config::apriltag.enabled) {
        AprilTagManager::init();
    }
    ESP_LOGI(TAG, "CameraModeManager initialized (mode=%s)", getModeString(currentMode));
    return true;
}

void CameraModeManager::update() {
    // Reserved for future auto-mode switching
}

camera_config_t CameraModeManager::getMissionCameraConfig() {
    camera_config_t cfg = CameraManager::getDefaultCameraConfig();
    cfg.pixel_format = Config::cameraMode.MISSION_PIXEL_FORMAT;
    cfg.frame_size = Config::cameraMode.MISSION_FRAME_SIZE;
    cfg.jpeg_quality = Config::cameraMode.MISSION_JPEG_QUALITY;
    return cfg;
}

camera_config_t CameraModeManager::getLandingCameraConfig() {
    camera_config_t cfg = CameraManager::getDefaultCameraConfig();
    cfg.pixel_format = Config::cameraMode.LANDING_PIXEL_FORMAT;
    cfg.frame_size = Config::cameraMode.LANDING_FRAME_SIZE;
    cfg.jpeg_quality = Config::cameraMode.LANDING_JPEG_QUALITY;
    return cfg;
}

bool CameraModeManager::setMode(CameraMode mode) {
    if (mode == currentMode) return true;
    ESP_LOGI(TAG, "Camera mode: %s -> %s", getModeString(currentMode), getModeString(mode));

    switch (mode) {
        case Config::CAMERA_MODE_IDLE:
            CameraManager::stopCapture();
            if (Config::power.CAMERA_POWER_MANAGEMENT) {
                CameraManager::powerDown();
            }
            currentMode = mode;
            return true;

        case Config::CAMERA_MODE_MISSION:
            if (!CameraManager::initWithConfig(getMissionCameraConfig())) {
                return false;
            }
            currentMode = mode;
            lastCaptureTime = 0;
            return true;

        case Config::CAMERA_MODE_LANDING:
            CameraManager::stopCapture();
            if (!CameraManager::initWithConfig(getLandingCameraConfig())) {
                return false;
            }
            currentMode = mode;
            lastCaptureTime = 0;
            return true;
    }
    return false;
}

uint32_t CameraModeManager::getCaptureInterval() {
    if (currentMode == Config::CAMERA_MODE_MISSION) {
        return Config::timing.CAPTURE_INTERVAL;
    }
    if (currentMode == Config::CAMERA_MODE_LANDING) {
        return Config::cameraMode.LANDING_CAPTURE_INTERVAL;
    }
    return UINT32_MAX;
}

bool CameraModeManager::shouldCapture() {
    if (currentMode == Config::CAMERA_MODE_IDLE) return false;
    uint32_t now = app_millis();
    return (lastCaptureTime == 0) || ((now - lastCaptureTime) >= getCaptureInterval());
}

void CameraModeManager::recordCaptureStart() {
    captureStartTime = app_millis();
    lastCaptureTime = captureStartTime;
}

void CameraModeManager::recordCaptureComplete(bool success) {
    ModeStats* st = (currentMode == Config::CAMERA_MODE_LANDING) ? &landingStats : &missionStats;
    uint32_t elapsed = app_millis() - captureStartTime;
    if (success) {
        st->captureCount++;
        st->totalCaptureTime += elapsed;
        st->avgCaptureTime = static_cast<uint32_t>(st->totalCaptureTime / st->captureCount);
        if (elapsed > st->maxCaptureTime) st->maxCaptureTime = elapsed;
    } else {
        st->frameDrops++;
    }
}

const char* CameraModeManager::getModeString(CameraMode mode) {
    switch (mode) {
        case Config::CAMERA_MODE_IDLE:    return "IDLE";
        case Config::CAMERA_MODE_MISSION: return "MISSION";
        case Config::CAMERA_MODE_LANDING: return "LANDING";
        default:                          return "UNKNOWN";
    }
}

void CameraModeManager::printStats() {
    ESP_LOGI(TAG, "Mode=%s | Mission: ok=%lu drop=%lu avg=%lu ms | Landing: ok=%lu drop=%lu avg=%lu ms",
             getModeString(currentMode),
             (unsigned long)missionStats.captureCount, (unsigned long)missionStats.frameDrops,
             (unsigned long)missionStats.avgCaptureTime,
             (unsigned long)landingStats.captureCount, (unsigned long)landingStats.frameDrops,
             (unsigned long)landingStats.avgCaptureTime);
}
