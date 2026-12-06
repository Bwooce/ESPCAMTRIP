#ifndef CAMERA_MANAGER_H
#define CAMERA_MANAGER_H

#include <stdint.h>
#include <string>
#include "esp_camera.h"

class CameraManager {
public:
    static bool init();
    static bool initWithConfig(const camera_config_t& cfg);
    static void deinit();
    static bool isInitialized() { return initialized; }

    static void powerUp();
    static void powerDown();

    static bool startCapture();
    static void stopCapture();
    static bool capturePhoto();
    static bool captureGeotaggedPhoto();

    static bool setQuality(int quality);
    static bool setFrameSize(framesize_t size);

    static int getPhotoCount() { return photoCount; }
    static std::string getCurrentDirectory() { return currentDirectory; }
    static bool enableGeotagging(bool enable) { geotaggingEnabled = enable; return true; }
    static bool isGeotaggingEnabled() { return geotaggingEnabled; }

    static camera_config_t getDefaultCameraConfig();

private:
    static bool initialized;
    static bool capturing;
    static int photoCount;
    static std::string currentDirectory;
    static bool geotaggingEnabled;

    static void applyCameraSettings();
    static bool createCaptureDirectory();
    static std::string generateFilename();
    static std::string generateGeotaggedFilename();
    static bool saveGPSMetadata(const std::string& photoFilename);
};

#endif // CAMERA_MANAGER_H
