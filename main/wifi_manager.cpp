#include "wifi_manager.h"
#include "app_time.h"
#include "config.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"

static const char* TAG = "wifi_mgr";

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

bool WiFiManager::initialized = false;
bool WiFiManager::connected = false;
uint32_t WiFiManager::connectionStartTime = 0;
uint32_t WiFiManager::disconnectCount = 0;
bool WiFiManager::timeSynchronized = false;
EventGroupHandle_t WiFiManager::wifiEventGroup = nullptr;
portMUX_TYPE WiFiManager::wifiMux = portMUX_INITIALIZER_UNLOCKED;
char WiFiManager::ipStr[16] = "0.0.0.0";

void WiFiManager::eventHandler(void* arg, esp_event_base_t event_base, int32_t event_id, void* event_data) {
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        portENTER_CRITICAL(&wifiMux);
        if (connected) {
            disconnectCount++;
        }
        connected = false;
        portEXIT_CRITICAL(&wifiMux);
        xEventGroupClearBits(wifiEventGroup, WIFI_CONNECTED_BIT);
        ESP_LOGW(TAG, "WiFi disconnected; reconnecting");
        esp_wifi_connect();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = static_cast<ip_event_got_ip_t*>(event_data);
        snprintf(ipStr, sizeof(ipStr), IPSTR, IP2STR(&event->ip_info.ip));
        portENTER_CRITICAL(&wifiMux);
        connected = true;
        connectionStartTime = app_millis();
        portEXIT_CRITICAL(&wifiMux);
        xEventGroupSetBits(wifiEventGroup, WIFI_CONNECTED_BIT);
        ESP_LOGI(TAG, "WiFi connected, IP=%s", ipStr);
    }
}

bool WiFiManager::init() {
    if (initialized) return true;

    wifiEventGroup = xEventGroupCreate();
    if (!wifiEventGroup) return false;

    ESP_ERROR_CHECK(esp_netif_init());
    esp_err_t ev = esp_event_loop_create_default();
    if (ev != ESP_OK && ev != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Event loop init failed: %s", esp_err_to_name(ev));
        return false;
    }

    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
        return false;
    }

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &eventHandler, nullptr, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &eventHandler, nullptr, nullptr));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    initialized = true;
    return true;
}

bool WiFiManager::connectWiFi() {
    if (Config::wifi.ssid.empty()) {
        ESP_LOGW(TAG, "WiFi SSID not configured; skipping WiFi connect");
        return false;
    }

    if (!init()) return false;

    wifi_config_t wifi_config = {};
    strncpy(reinterpret_cast<char*>(wifi_config.sta.ssid),
            Config::wifi.ssid.c_str(), sizeof(wifi_config.sta.ssid) - 1);
    strncpy(reinterpret_cast<char*>(wifi_config.sta.password),
            Config::wifi.password.c_str(), sizeof(wifi_config.sta.password) - 1);
    wifi_config.sta.threshold.authmode = Config::wifi.password.empty()
                                             ? WIFI_AUTH_OPEN
                                             : WIFI_AUTH_WPA2_PSK;

    ESP_LOGI(TAG, "Connecting to WiFi SSID: %s", Config::wifi.ssid.c_str());
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    esp_wifi_set_ps(WIFI_PS_NONE);

    EventBits_t bits = xEventGroupWaitBits(
        wifiEventGroup,
        WIFI_CONNECTED_BIT,
        pdFALSE,
        pdFALSE,
        pdMS_TO_TICKS(Config::wifi.CONNECTION_TIMEOUT)
    );

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "WiFi ready, RSSI=%d dBm", getRSSI());
        return true;
    }

    ESP_LOGW(TAG, "WiFi connection timed out (will keep retrying in background)");
    return false;
}

void WiFiManager::disconnectWiFi() {
    if (!initialized) return;
    esp_wifi_disconnect();
    portENTER_CRITICAL(&wifiMux);
    connected = false;
    portEXIT_CRITICAL(&wifiMux);
}

bool WiFiManager::isConnected() {
    portENTER_CRITICAL(&wifiMux);
    bool v = connected;
    portEXIT_CRITICAL(&wifiMux);
    return v;
}

int WiFiManager::getRSSI() {
    if (!isConnected()) return -127;
    wifi_ap_record_t ap = {};
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.rssi;
    }
    return -127;
}

std::string WiFiManager::getIPAddress() {
    return std::string(ipStr);
}

bool WiFiManager::initializeTime() {
    if (!isConnected()) {
        ESP_LOGW(TAG, "Skipping SNTP sync (WiFi not connected)");
        return false;
    }

    if (esp_sntp_enabled()) {
        esp_sntp_stop();
    }
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_setservername(1, "time.google.com");
    esp_sntp_init();

    timeSynchronized = waitForTimeSync(10000);
    if (timeSynchronized) {
        ESP_LOGI(TAG, "SNTP time synchronized: %s", getCurrentTimestamp().c_str());
    } else {
        ESP_LOGW(TAG, "SNTP time sync timed out (continuing in background)");
    }
    return timeSynchronized;
}

bool WiFiManager::waitForTimeSync(uint32_t timeoutMs) {
    uint32_t start = app_millis();
    while ((app_millis() - start) < timeoutMs) {
        time_t now = time(nullptr);
        if (now > 1700000000) {
            return true;
        }
        app_delay_ms(200);
    }
    return false;
}

bool WiFiManager::isTimeSynchronized() {
    if (!timeSynchronized && time(nullptr) > 1700000000) {
        timeSynchronized = true;
    }
    return timeSynchronized;
}

std::string WiFiManager::getCurrentTimestamp() {
    time_t now = time(nullptr);
    struct tm tm_utc = {};
    gmtime_r(&now, &tm_utc);
    char buf[32];
    if (now > 1700000000) {
        strftime(buf, sizeof(buf), "%Y%m%d_%H%M%S", &tm_utc);
    } else {
        snprintf(buf, sizeof(buf), "boot_%08lu", (unsigned long)(app_millis() / 1000));
    }
    return std::string(buf);
}

void WiFiManager::checkConnection() {
    if (initialized && !isConnected() && !Config::wifi.ssid.empty()) {
        esp_wifi_connect();
    }
}

uint32_t WiFiManager::getConnectionUptime() {
    if (!isConnected()) return 0;
    return (app_millis() - connectionStartTime) / 1000;
}

uint32_t WiFiManager::getDisconnectCount() {
    portENTER_CRITICAL(&wifiMux);
    uint32_t c = disconnectCount;
    portEXIT_CRITICAL(&wifiMux);
    return c;
}
