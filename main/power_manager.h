#ifndef POWER_MANAGER_H
#define POWER_MANAGER_H

#include <stdint.h>
#include "esp_pm.h"
#include "esp_adc/adc_oneshot.h"

class PowerManager {
public:
    static void init();
    static void coordinatePowerManagement();

    static float getBatteryVoltage();
    static uint8_t getBatteryPercentage();
    static bool isLowBattery();
    static bool isBatteryMonitoringAvailable() { return adcHandle != nullptr; }

private:
    static bool initialized;
    static uint32_t lastPowerCheck;
    static esp_pm_lock_handle_t cpuMaxLock;
    static bool cpuLockHeld;
    static adc_oneshot_unit_handle_t adcHandle;
    static adc_channel_t batteryChannel;
};

#endif // POWER_MANAGER_H
