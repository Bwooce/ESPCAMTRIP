#ifndef GPS_MANAGER_H
#define GPS_MANAGER_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string>
#include "driver/uart.h"

#define GPS_FIX_INVALID     0
#define GPS_FIX_GPS         1
#define GPS_FIX_DGPS        2
#define GPS_FIX_PPS         3
#define GPS_FIX_RTK_FIXED   4
#define GPS_FIX_RTK_FLOAT   5

struct GPSPosition {
    double latitude = 0.0;
    double longitude = 0.0;
    float altitude = 0.0f;
    float accuracy = 999.0f;
    float speed = 0.0f;
    float course = 0.0f;
    uint8_t fixQuality = GPS_FIX_INVALID;
    uint8_t satellites = 0;
    float hdop = 99.99f;
    uint32_t timestamp = 0;
    uint32_t lastUpdate = 0;
    bool valid = false;
    float ageOfDiff = 0.0f;
};

struct GPSStatistics {
    uint32_t messagesReceived = 0;
    uint32_t messagesProcessed = 0;
    uint32_t parseErrors = 0;
    uint32_t checksumErrors = 0;
    uint32_t lastMessageTime = 0;
};

class GPSManager {
public:
    static bool init();
    static void update();
    static void reset();

    static GPSPosition getPosition();
    static bool hasValidFix();
    static bool hasRTKFix();
    static uint8_t getFixQuality();
    static uint8_t getSatelliteCount();
    static float getHorizontalAccuracy();

    // Write raw RTCM3 bytes directly to GPS UART1 (used in RTCM_OUTPUT_RAW mode)
    static bool sendRawRTCM(const uint8_t* data, size_t len);

    // Generate a valid NMEA $GPGGA sentence from the current live fix (for NTRIP casters)
    static std::string generateGGAMessage();

    static GPSStatistics getStatistics() { return stats; }
    static std::string getFixQualityString(uint8_t quality);
    static void printStatus();

private:
    static bool initialized;
    static uart_port_t uart_port;
    static GPSPosition currentPosition;
    static GPSStatistics stats;
    static char nmeaBuffer[256];
    static size_t bufferIndex;

    static bool parseNMEA(const char* sentence);
    static bool parseGGA(const char* sentence);
    static bool parseRMC(const char* sentence);
    static bool validateChecksum(const char* sentence);
    static double parseCoordinate(const char* coord, const char* hemisphere);
    static bool isPositionFresh(uint32_t maxAgeMs = 5000);
};

#endif // GPS_MANAGER_H
