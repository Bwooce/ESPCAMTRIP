#ifndef CAMERA_MODE_MANAGER_H
#define CAMERA_MODE_MANAGER_H

#include <stdint.h>
#include "config.h"
#include "esp_camera.h"

using CameraMode = Config::CameraMode;

class CameraModeManager {
public:
    struct ModeStats {
        uint32_t captureCount = 0;
        uint32_t frameDrops = 0;
        uint32_t avgCaptureTime = 0;
        uint32_t maxCaptureTime = 0;
        uint64_t totalCaptureTime = 0;
        void reset() {
            captureCount = 0;
            frameDrops = 0;
            avgCaptureTime = 0;
            maxCaptureTime = 0;
            totalCaptureTime = 0;
        }
    };

    static bool init();
    static void update();

    static bool setMode(CameraMode mode);
    static CameraMode getMode() { return currentMode; }

    static bool shouldCapture();
    static uint32_t getCaptureInterval();
    static void recordCaptureStart();
    static void recordCaptureComplete(bool success);

    static const char* getModeString(CameraMode mode);
    static void printStats();

private:
    static CameraMode currentMode;
    static uint32_t lastCaptureTime;
    static uint32_t captureStartTime;
    static ModeStats missionStats;
    static ModeStats landingStats;

    static camera_config_t getMissionCameraConfig();
    static camera_config_t getLandingCameraConfig();
};

#endif // CAMERA_MODE_MANAGER_H
