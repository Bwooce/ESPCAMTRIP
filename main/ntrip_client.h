#ifndef NTRIP_CLIENT_H
#define NTRIP_CLIENT_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string>
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"

#define RTCM_PREAMBLE      0xD3
#define RTCM_MIN_LENGTH    6
#define RTCM_MAX_LENGTH    1029
#define RTCM_HEADER_LENGTH 3

class NtripClient {
public:
    struct Statistics {
        uint32_t messagesReceived;
        uint32_t messagesValidated;
        uint32_t messagesForwarded;
        uint32_t connectionAttempts;
        uint32_t bytesReceived;
        uint32_t lastMessageTime;
        bool connected;
        bool rtcmDataReceived;
    };

    static bool init();
    static void startClient();
    static void stopClient();
    static bool isConnected();
    static bool isReceivingRTCM();
    static Statistics getStatistics();
    static void printStatistics();
    static const char* getRtcmMessageDescription(int messageType);

    static bool tryAtlasDiscovery(double latitude, double longitude);
    static bool tryAtlasDiscoveryWithLivePosition();

    static void notifyActivity();
    static bool isIdle();

private:
    static uint32_t calculateCRC24Q(const uint8_t* buf, int len);
    static bool validateRtcmMessage(const uint8_t* buffer, int length);
    static int extractRtcmMessageType(const uint8_t* buffer, int length);
    static bool shouldRelayMessage(int messageType);
    static void processRtcmData(const uint8_t* buffer, size_t size);

    static bool connectToNtrip();
    static void disconnectNtrip();
    static void sendGgaToNtrip();
    static std::string createAuthHeader();

    static esp_tls_t* tlsConn;
    static Statistics stats;
    static uint32_t lastGgaTime;
    static uint32_t lastActivity;
    static bool clientRunning;

    static uint8_t rtcmBuffer[RTCM_MAX_LENGTH + RTCM_HEADER_LENGTH + 3];
    static int rtcmBufferIndex;
    static bool inMessage;
    static portMUX_TYPE ntripMux;
    static const uint32_t crc24qtab[256];

    friend void ntripClientTask(void* parameter);
};

void ntripClientTask(void* parameter);

#endif // NTRIP_CLIENT_H
