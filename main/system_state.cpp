#include "system_state.h"
#include "app_time.h"
#include "config.h"
#include "esp_log.h"

static const char* TAG = "sys_state";

bool SystemState::capturing = false;
bool SystemState::cameraInUse = false;
std::string SystemState::currentDirectory;
uint32_t SystemState::lastCaptureTime = 0;
uint32_t SystemState::lastActivityTime = 0;
int SystemState::photoCount = 0;
volatile bool SystemState::ntripServerActive = false;
volatile uint32_t SystemState::lastNtripActivity = 0;
portMUX_TYPE SystemState::stateMux = portMUX_INITIALIZER_UNLOCKED;

void SystemState::init() {
    uint32_t now = app_millis();
    portENTER_CRITICAL(&stateMux);
    capturing = false;
    cameraInUse = false;
    lastCaptureTime = 0;
    lastActivityTime = now;
    photoCount = 0;
    ntripServerActive = false;
    lastNtripActivity = now;
    portEXIT_CRITICAL(&stateMux);
    currentDirectory.clear();
}

bool SystemState::isCapturing() {
    portENTER_CRITICAL(&stateMux);
    bool v = capturing;
    portEXIT_CRITICAL(&stateMux);
    return v;
}

void SystemState::setCapturing(bool state) {
    portENTER_CRITICAL(&stateMux);
    capturing = state;
    if (state) lastActivityTime = app_millis();
    portEXIT_CRITICAL(&stateMux);
}

bool SystemState::isCameraInUse() {
    portENTER_CRITICAL(&stateMux);
    bool v = cameraInUse;
    portEXIT_CRITICAL(&stateMux);
    return v;
}

void SystemState::setCameraInUse(bool inUse) {
    portENTER_CRITICAL(&stateMux);
    cameraInUse = inUse;
    if (inUse) lastActivityTime = app_millis();
    portEXIT_CRITICAL(&stateMux);
}

std::string SystemState::getCurrentDirectory() {
    return currentDirectory;
}

void SystemState::setCurrentDirectory(const std::string& dir) {
    currentDirectory = dir;
}

uint32_t SystemState::getLastCaptureTime() {
    portENTER_CRITICAL(&stateMux);
    uint32_t v = lastCaptureTime;
    portEXIT_CRITICAL(&stateMux);
    return v;
}

void SystemState::setLastCaptureTime(uint32_t timeMs) {
    portENTER_CRITICAL(&stateMux);
    lastCaptureTime = timeMs;
    lastActivityTime = timeMs;
    portEXIT_CRITICAL(&stateMux);
}

uint32_t SystemState::getLastActivityTime() {
    portENTER_CRITICAL(&stateMux);
    uint32_t v = lastActivityTime;
    portEXIT_CRITICAL(&stateMux);
    return v;
}

void SystemState::updateActivity() {
    portENTER_CRITICAL(&stateMux);
    lastActivityTime = app_millis();
    portEXIT_CRITICAL(&stateMux);
}

int SystemState::getPhotoCount() {
    portENTER_CRITICAL(&stateMux);
    int v = photoCount;
    portEXIT_CRITICAL(&stateMux);
    return v;
}

void SystemState::incrementPhotoCount() {
    portENTER_CRITICAL(&stateMux);
    photoCount++;
    portEXIT_CRITICAL(&stateMux);
}

void SystemState::resetPhotoCount() {
    portENTER_CRITICAL(&stateMux);
    photoCount = 0;
    portEXIT_CRITICAL(&stateMux);
}

void SystemState::updateNtripActivity() {
    portENTER_CRITICAL(&stateMux);
    ntripServerActive = true;
    lastNtripActivity = app_millis();
    portEXIT_CRITICAL(&stateMux);
}

bool SystemState::isNtripIdle() {
    portENTER_CRITICAL(&stateMux);
    uint32_t last = lastNtripActivity;
    portEXIT_CRITICAL(&stateMux);
    return (app_millis() - last) > 5000;
}

uint32_t SystemState::getLastNtripActivity() {
    portENTER_CRITICAL(&stateMux);
    uint32_t last = lastNtripActivity;
    portEXIT_CRITICAL(&stateMux);
    return last;
}

bool SystemState::isSystemIdle() {
    portENTER_CRITICAL(&stateMux);
    bool cap = capturing;
    bool cam = cameraInUse;
    uint32_t last = lastActivityTime;
    portEXIT_CRITICAL(&stateMux);
    if (cap || cam) return false;
    return (app_millis() - last) > Config::power.IDLE_TIMEOUT_MS;
}

void SystemState::printStatus() {
    ESP_LOGI(TAG, "capturing=%d cam_in_use=%d photos=%d idle=%d ntrip_idle=%d dir=%s",
             isCapturing(), isCameraInUse(), getPhotoCount(),
             isSystemIdle(), isNtripIdle(), currentDirectory.c_str());
}
