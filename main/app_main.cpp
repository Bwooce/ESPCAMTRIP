#include "app_time.h"
#include "apriltag_manager.h"
#include "camera_manager.h"
#include "camera_mode_manager.h"
#include "config.h"
#include "exif_gps_static.h"
#include "gps_manager.h"
#include "mavlink_manager.h"
#include "ntrip_client.h"
#include "power_manager.h"
#include "psram_manager.h"
#include "storage_manager.h"
#include "system_state.h"
#include "upload_manager.h"
#include "wifi_manager.h"

#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "psa/crypto.h"

static const char* TAG = "espcamtrip";

static constexpr uint32_t LANDING_MODE_TIMEOUT_MS = 3 * 60 * 1000;

static TaskHandle_t cameraTaskHandle = nullptr;
static TaskHandle_t uploadTaskHandle = nullptr;
static TaskHandle_t ntripTaskHandle = nullptr;

static uint32_t lastDebounceTime = 0;
static int lastCaptureState = 1;
static int lastUploadState = 1;
static uint32_t landingModeStartTime = 0;
static bool landingModeActive = false;

static void setStatusLed(bool on) {
    if (Config::pins.LED_STATUS_PIN >= 0) {
        gpio_set_level(static_cast<gpio_num_t>(Config::pins.LED_STATUS_PIN), on ? 1 : 0);
    }
}

static void initButtonsAndLed() {
    if (Config::pins.CAPTURE_TRIGGER_PIN >= 0) {
        gpio_config_t io = {};
        io.pin_bit_mask = (1ULL << Config::pins.CAPTURE_TRIGGER_PIN);
        io.mode = GPIO_MODE_INPUT;
        io.pull_up_en = GPIO_PULLUP_ENABLE;
        gpio_config(&io);
    }
    if (Config::pins.UPLOAD_TRIGGER_PIN >= 0) {
        gpio_config_t io = {};
        io.pin_bit_mask = (1ULL << Config::pins.UPLOAD_TRIGGER_PIN);
        io.mode = GPIO_MODE_INPUT;
        io.pull_up_en = GPIO_PULLUP_ENABLE;
        gpio_config(&io);
    }
    if (Config::pins.LED_STATUS_PIN >= 0) {
        gpio_config_t io = {};
        io.pin_bit_mask = (1ULL << Config::pins.LED_STATUS_PIN);
        io.mode = GPIO_MODE_OUTPUT;
        gpio_config(&io);
        setStatusLed(false);
    }
}

static void handleButtons() {
    int capState = (Config::pins.CAPTURE_TRIGGER_PIN >= 0)
                       ? gpio_get_level(static_cast<gpio_num_t>(Config::pins.CAPTURE_TRIGGER_PIN))
                       : 1;
    int uplState = (Config::pins.UPLOAD_TRIGGER_PIN >= 0)
                       ? gpio_get_level(static_cast<gpio_num_t>(Config::pins.UPLOAD_TRIGGER_PIN))
                       : 1;

    uint32_t now = app_millis();
    if ((capState != lastCaptureState || uplState != lastUploadState) &&
        (now - lastDebounceTime > Config::timing.DEBOUNCE_DELAY)) {
        lastDebounceTime = now;

        if (lastCaptureState == 1 && capState == 0) {
            SystemState::updateActivity();
            CameraMode mode = CameraModeManager::getMode();
            switch (mode) {
                case Config::CAMERA_MODE_IDLE:
                    ESP_LOGI(TAG, "Mode transition: IDLE -> MISSION");
                    if (CameraModeManager::setMode(Config::CAMERA_MODE_MISSION) && cameraTaskHandle) {
                        xTaskNotify(cameraTaskHandle, 1, eSetValueWithOverwrite);
                    }
                    break;
                case Config::CAMERA_MODE_MISSION:
                    ESP_LOGI(TAG, "Mode transition: MISSION -> LANDING");
                    if (CameraModeManager::setMode(Config::CAMERA_MODE_LANDING) && cameraTaskHandle) {
                        xTaskNotify(cameraTaskHandle, 2, eSetValueWithOverwrite);
                        landingModeStartTime = now;
                        landingModeActive = true;
                    }
                    break;
                case Config::CAMERA_MODE_LANDING:
                    ESP_LOGI(TAG, "Mode transition: LANDING -> IDLE");
                    CameraModeManager::setMode(Config::CAMERA_MODE_IDLE);
                    landingModeActive = false;
                    break;
            }
        }

        if (lastUploadState == 1 && uplState == 0) {
            SystemState::updateActivity();
            if (uploadTaskHandle) {
                xTaskNotify(uploadTaskHandle, 1, eSetValueWithOverwrite);
            }
        }

        lastCaptureState = capState;
        lastUploadState = uplState;
    }
}

static void cameraTask(void* parameter) {
    (void)parameter;
    uint32_t notifyVal = 0;
    uint32_t landingFrames = 0;

    while (true) {
        if (xTaskNotifyWait(0, 0xFFFFFFFF, &notifyVal, pdMS_TO_TICKS(50))) {
            CameraMode mode = CameraModeManager::getMode();
            if (notifyVal == 1 && mode == Config::CAMERA_MODE_MISSION) {
                CameraManager::startCapture();
            } else if (notifyVal == 2 && mode == Config::CAMERA_MODE_LANDING) {
                CameraManager::stopCapture();
                landingFrames = 0;
            }
        }

        CameraMode mode = CameraModeManager::getMode();
        if (mode == Config::CAMERA_MODE_MISSION) {
            if (SystemState::isCapturing() && CameraModeManager::shouldCapture()) {
                CameraModeManager::recordCaptureStart();
                bool ok = CameraManager::isGeotaggingEnabled()
                              ? CameraManager::captureGeotaggedPhoto()
                              : CameraManager::capturePhoto();
                CameraModeManager::recordCaptureComplete(ok);
                SystemState::setLastCaptureTime(app_millis());
            }
        } else if (mode == Config::CAMERA_MODE_LANDING) {
            if (CameraModeManager::shouldCapture()) {
                CameraModeManager::recordCaptureStart();
                camera_fb_t* fb = esp_camera_fb_get();
                if (fb) {
                    if (AprilTagManager::isInitialized() && AprilTagManager::isEnabled()) {
                        int detected = AprilTagManager::processFrame(fb);
                        landingFrames++;
                        if (detected > 0) {
                            AprilTagDetection det = AprilTagManager::getLastDetection();
                            ESP_LOGI(TAG, "LANDING: AprilTag ID=%d at (%.1f, %.1f) margin=%.1f",
                                     det.id, det.center_x, det.center_y, det.decision_margin);
                            if (MAVLinkManager::isInitialized() && MAVLinkManager::isEnabled()) {
                                MAVLinkManager::sendLandingTarget(det);
                            }
                        } else if (landingFrames % 100 == 0) {
                            ESP_LOGI(TAG, "LANDING: processed %lu frames, no tag",
                                     (unsigned long)landingFrames);
                        }
                    }
                    esp_camera_fb_return(fb);
                    CameraModeManager::recordCaptureComplete(true);
                } else {
                    CameraModeManager::recordCaptureComplete(false);
                }
            }
        }

        app_delay_ms(10);
    }
}

static void uploadTask(void* parameter) {
    (void)parameter;
    uint32_t notifyVal = 0;
    uint32_t lastAutoUpload = app_millis();

    while (true) {
        if (xTaskNotifyWait(0, 0xFFFFFFFF, &notifyVal, pdMS_TO_TICKS(1000))) {
            if (notifyVal == 1) {
                bool wasCapturing = SystemState::isCapturing();
                if (wasCapturing) CameraManager::stopCapture();
                UploadManager::uploadPendingDirectories();
                StorageManager::performCleanup();
                if (wasCapturing) CameraManager::startCapture();
            }
        }

        if (Config::upload.AUTO_UPLOAD && (app_millis() - lastAutoUpload > 3600000U)) {
            lastAutoUpload = app_millis();
            if (uploadTaskHandle) {
                xTaskNotify(uploadTaskHandle, 1, eSetValueWithOverwrite);
            }
        }
    }
}

static void performHealthCheck() {
    ESP_LOGI(TAG, "=== Health Check (uptime %lu s) ===", (unsigned long)(app_millis() / 1000));
    PSRAMManager::printMemoryStatus();
    ESP_LOGI(TAG, "WiFi: connected=%d RSSI=%d dBm IP=%s",
             WiFiManager::isConnected(), WiFiManager::getRSSI(), WiFiManager::getIPAddress().c_str());

    if (StorageManager::isMounted()) {
        uint64_t total = 0, used = 0;
        StorageManager::getSpaceInfo(total, used);
        ESP_LOGI(TAG, "SD: %.2f / %.2f GB used",
                 used / (1024.0 * 1024.0 * 1024.0), total / (1024.0 * 1024.0 * 1024.0));
    } else {
        ESP_LOGW(TAG, "SD: not mounted");
    }

    GPSManager::printStatus();
    NtripClient::printStatistics();
    MAVLinkManager::printStatistics();
    CameraModeManager::printStats();
}

static void initializeSystem() {
    esp_err_t nvs_ret = nvs_flash_init();
    if (nvs_ret == ESP_ERR_NVS_NO_FREE_PAGES || nvs_ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_ret);
    psa_crypto_init();

    PSRAMManager::init();
    initButtonsAndLed();
    SystemState::init();
    StaticEXIFGPS::init();

    // Graceful boot: continue without reboot loop if SD or WiFi is unavailable
    if (StorageManager::init()) {
        Config::loadFromFile();
        UploadManager::loadTracking();
        StorageManager::performCleanup();
    } else {
        ESP_LOGW(TAG, "Continuing without SD card (NTRIP/AprilTag/MAVLink remain active)");
    }

    if (WiFiManager::connectWiFi()) {
        WiFiManager::initializeTime();
        setStatusLed(true);
    }

    if (Config::gps.enabled) {
        GPSManager::init();
    }

    if (Config::mavlink.enabled) {
        MAVLinkManager::init();
    }

    CameraModeManager::init();
    if (Config::gps.enabled && Config::gps.enable_geotagging) {
        CameraManager::enableGeotagging(true);
    }

    if (Config::power.ENABLE_OPTIMIZATION) {
        PowerManager::init();
    }
}

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "=== ESPCAMTRIP v3.0.0 (Native ESP-IDF 6.1.1) ===");
    ESP_LOGI(TAG, "Free internal heap: %u bytes",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

    initializeSystem();

    // Camera + AprilTag task on Core 0 (12 KB stack for AprilTag detection)
    xTaskCreatePinnedToCore(cameraTask, "CameraTask", 12288, nullptr, 2, &cameraTaskHandle, 0);

    // S3 Upload task on Core 0 (8 KB stack for TLS + SigV4)
    xTaskCreatePinnedToCore(uploadTask, "UploadTask", 8192, nullptr, 1, &uploadTaskHandle, 0);

    // NTRIP + NTRIP Atlas task on Core 1 (12 KB stack for TLS + cert bundle)
    if (Config::ntrip.enabled) {
        xTaskCreatePinnedToCore(ntripClientTask, "NTRIPClient", 12288, nullptr, 2, &ntripTaskHandle, 1);
    }

    ESP_LOGI(TAG, "System ready");

    uint32_t lastHealthCheck = app_millis();
    while (true) {
        if (Config::gps.enabled) {
            GPSManager::update();
        }
        CameraModeManager::update();
        MAVLinkManager::update();
        handleButtons();

        if (landingModeActive && (app_millis() - landingModeStartTime > LANDING_MODE_TIMEOUT_MS)) {
            ESP_LOGI(TAG, "Landing mode timeout; returning to IDLE");
            CameraModeManager::setMode(Config::CAMERA_MODE_IDLE);
            landingModeActive = false;
        }

        if (app_millis() - lastHealthCheck > 30000U) {
            performHealthCheck();
            lastHealthCheck = app_millis();
        }

        PowerManager::coordinatePowerManagement();
        app_delay_ms(10);
    }
}
