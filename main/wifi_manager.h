#ifndef WIFI_MANAGER_H
#define WIFI_MANAGER_H

#include <stdint.h>
#include <string>
#include "esp_event.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/portmacro.h"

class WiFiManager {
public:
    static bool init();
    static bool connectWiFi();
    static void disconnectWiFi();
    static bool isConnected();
    static int getRSSI();
    static std::string getIPAddress();

    static bool initializeTime();
    static bool isTimeSynchronized();
    static std::string getCurrentTimestamp();

    static void checkConnection();
    static uint32_t getConnectionUptime();
    static uint32_t getDisconnectCount();

private:
    static bool initialized;
    static bool connected;
    static uint32_t connectionStartTime;
    static uint32_t disconnectCount;
    static bool timeSynchronized;
    static EventGroupHandle_t wifiEventGroup;
    static portMUX_TYPE wifiMux;
    static char ipStr[16];

    static void eventHandler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data);
    static bool waitForTimeSync(uint32_t timeoutMs);
};

#endif // WIFI_MANAGER_H
