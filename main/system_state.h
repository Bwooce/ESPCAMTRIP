#ifndef SYSTEM_STATE_H
#define SYSTEM_STATE_H

#include <stdint.h>
#include <string>
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

class SystemState {
public:
    static void init();

    static bool isCapturing();
    static void setCapturing(bool state);
    static bool isCameraInUse();
    static void setCameraInUse(bool inUse);

    static std::string getCurrentDirectory();
    static void setCurrentDirectory(const std::string& dir);

    static uint32_t getLastCaptureTime();
    static void setLastCaptureTime(uint32_t timeMs);
    static uint32_t getLastActivityTime();
    static void updateActivity();

    static int getPhotoCount();
    static void incrementPhotoCount();
    static void resetPhotoCount();

    static void updateNtripActivity();
    static bool isNtripIdle();
    static uint32_t getLastNtripActivity();

    static bool isSystemIdle();
    static void printStatus();

private:
    static bool capturing;
    static bool cameraInUse;
    static std::string currentDirectory;
    static uint32_t lastCaptureTime;
    static uint32_t lastActivityTime;
    static int photoCount;

    static volatile bool ntripServerActive;
    static volatile uint32_t lastNtripActivity;

    static portMUX_TYPE stateMux;
};

#endif // SYSTEM_STATE_H
