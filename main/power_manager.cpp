#include "power_manager.h"
#include "app_time.h"
#include "config.h"
#include "system_state.h"

#include "esp_log.h"
#include "esp_wifi.h"

static const char* TAG = "power_mgr";

bool PowerManager::initialized = false;
uint32_t PowerManager::lastPowerCheck = 0;
esp_pm_lock_handle_t PowerManager::cpuMaxLock = nullptr;
bool PowerManager::cpuLockHeld = false;
adc_oneshot_unit_handle_t PowerManager::adcHandle = nullptr;
adc_channel_t PowerManager::batteryChannel = ADC_CHANNEL_0;

static constexpr float BATTERY_VOLTAGE_DIVIDER_RATIO = 2.0f;

void PowerManager::init() {
    ESP_LOGI(TAG, "Initializing power management...");

    if (Config::power.ENABLE_OPTIMIZATION) {
        esp_pm_config_t pm_config = {};
        pm_config.max_freq_mhz = static_cast<int>(Config::power.CPU_FREQ_CAPTURE);
        pm_config.min_freq_mhz = static_cast<int>(Config::power.CPU_FREQ_IDLE);
        pm_config.light_sleep_enable = false; // Keep WiFi/UART responsive; DFS handles CPU scaling

        esp_err_t ret = esp_pm_configure(&pm_config);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "DFS enabled (%lu-%lu MHz)",
                     (unsigned long)Config::power.CPU_FREQ_IDLE,
                     (unsigned long)Config::power.CPU_FREQ_CAPTURE);
            esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "camera_max", &cpuMaxLock);
        } else {
            ESP_LOGW(TAG, "esp_pm_configure returned %s", esp_err_to_name(ret));
        }
    }

    // Optional battery ADC monitoring (ESP32-S3 ADC1 covers GPIO 1..10 only)
    int adc_pin = Config::pins.BATTERY_ADC_PIN;
    if (adc_pin >= 1 && adc_pin <= 10) {
        adc_oneshot_unit_init_cfg_t unit_cfg = {};
        unit_cfg.unit_id = ADC_UNIT_1;
        if (adc_oneshot_new_unit(&unit_cfg, &adcHandle) == ESP_OK) {
            batteryChannel = static_cast<adc_channel_t>(adc_pin - 1);
            adc_oneshot_chan_cfg_t chan_cfg = {};
            chan_cfg.atten = ADC_ATTEN_DB_12;
            chan_cfg.bitwidth = ADC_BITWIDTH_12;
            if (adc_oneshot_config_channel(adcHandle, batteryChannel, &chan_cfg) == ESP_OK) {
                ESP_LOGI(TAG, "Battery ADC monitoring enabled on GPIO%d (ADC1_CH%d)",
                         adc_pin, static_cast<int>(batteryChannel));
            } else {
                adc_oneshot_del_unit(adcHandle);
                adcHandle = nullptr;
            }
        }
    } else {
        ESP_LOGI(TAG, "Battery ADC monitoring disabled (BATTERY_ADC_PIN=%d)", adc_pin);
    }

    initialized = true;
    lastPowerCheck = app_millis();
}

void PowerManager::coordinatePowerManagement() {
    if (!initialized || !Config::power.ENABLE_OPTIMIZATION) return;

    uint32_t now = app_millis();
    if (now - lastPowerCheck < 1000) return;
    lastPowerCheck = now;

    bool needMaxCpu = SystemState::isCapturing() || SystemState::isCameraInUse();
    if (cpuMaxLock) {
        if (needMaxCpu && !cpuLockHeld) {
            esp_pm_lock_acquire(cpuMaxLock);
            cpuLockHeld = true;
        } else if (!needMaxCpu && cpuLockHeld) {
            esp_pm_lock_release(cpuMaxLock);
            cpuLockHeld = false;
        }
    }

    if (isLowBattery()) {
        ESP_LOGW(TAG, "Low battery detected (%.2f V)", getBatteryVoltage());
    }
}

float PowerManager::getBatteryVoltage() {
    if (!adcHandle) return 0.0f;
    int raw = 0;
    if (adc_oneshot_read(adcHandle, batteryChannel, &raw) != ESP_OK) {
        return 0.0f;
    }
    return (static_cast<float>(raw) / 4095.0f) * 3.3f * BATTERY_VOLTAGE_DIVIDER_RATIO;
}

uint8_t PowerManager::getBatteryPercentage() {
    if (!adcHandle) return 100;
    float v = getBatteryVoltage();
    if (v >= 4.2f) return 100;
    if (v <= 3.0f) return 0;
    return static_cast<uint8_t>(((v - 3.0f) / 1.2f) * 100.0f);
}

bool PowerManager::isLowBattery() {
    return adcHandle != nullptr && getBatteryPercentage() < 20;
}
