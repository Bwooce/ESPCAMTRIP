#ifndef EXIF_GPS_STATIC_H
#define EXIF_GPS_STATIC_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#define TIFF_LITTLE_ENDIAN 0x4949
#define TIFF_MAGIC         0x002A
#define TIFF_BYTE          1
#define TIFF_ASCII         2
#define TIFF_SHORT         3
#define TIFF_LONG          4
#define TIFF_RATIONAL      5

#define GPS_COORD_SCALE    1000000
#define GPS_ALT_SCALE      1000

struct __attribute__((packed)) StaticEXIFHeader {
    // JPEG APP1 marker & length (both big-endian on wire)
    uint16_t app1_marker;        // 0xFF 0xE1 -> 0xE1FF on LE
    uint16_t app1_length_be;     // Big-endian length of (sizeof - 2)

    // EXIF identifier
    char exif_id[6];             // "Exif\0\0"

    // TIFF header (little-endian "II")
    uint16_t tiff_byte_order;    // 0x4949
    uint16_t tiff_magic;         // 0x002A
    uint32_t ifd0_offset;        // 8

    // IFD0 (4 entries)
    uint16_t ifd0_count;

    uint16_t make_tag;           // 0x010F
    uint16_t make_type;          // TIFF_ASCII
    uint32_t make_count;
    uint32_t make_offset;

    uint16_t model_tag;          // 0x0110
    uint16_t model_type;         // TIFF_ASCII
    uint32_t model_count;
    uint32_t model_offset;

    uint16_t datetime_tag;       // 0x0132
    uint16_t datetime_type;      // TIFF_ASCII
    uint32_t datetime_count;
    uint32_t datetime_offset;

    uint16_t gps_ifd_tag;        // 0x8825
    uint16_t gps_ifd_type;       // TIFF_LONG
    uint32_t gps_ifd_count;
    uint32_t gps_ifd_offset;

    uint32_t next_ifd;           // 0

    // GPS IFD (8 entries)
    uint16_t gps_entry_count;

    // 1: GPSVersionID (4 bytes inline: 2, 2, 0, 0)
    uint16_t gps_version_tag;    // 0x0000
    uint16_t gps_version_type;   // TIFF_BYTE
    uint32_t gps_version_count;  // 4
    uint8_t  gps_version_data[4];

    // 2: GPSLatitudeRef (2 bytes inline: 'N'/'S', '\0', 0, 0)
    uint16_t gps_lat_ref_tag;    // 0x0001
    uint16_t gps_lat_ref_type;   // TIFF_ASCII
    uint32_t gps_lat_ref_count;  // 2
    char     gps_lat_ref_inline[4];

    // 3: GPSLatitude (3 rationals -> offset)
    uint16_t gps_lat_tag;        // 0x0002
    uint16_t gps_lat_type;       // TIFF_RATIONAL
    uint32_t gps_lat_count;      // 3
    uint32_t gps_lat_offset;

    // 4: GPSLongitudeRef (2 bytes inline: 'E'/'W', '\0', 0, 0)
    uint16_t gps_lon_ref_tag;    // 0x0003
    uint16_t gps_lon_ref_type;   // TIFF_ASCII
    uint32_t gps_lon_ref_count;  // 2
    char     gps_lon_ref_inline[4];

    // 5: GPSLongitude (3 rationals -> offset)
    uint16_t gps_lon_tag;        // 0x0004
    uint16_t gps_lon_type;       // TIFF_RATIONAL
    uint32_t gps_lon_count;      // 3
    uint32_t gps_lon_offset;

    // 6: GPSAltitudeRef (1 byte inline: 0=above sea level, 1=below)
    uint16_t gps_alt_ref_tag;    // 0x0005
    uint16_t gps_alt_ref_type;   // TIFF_BYTE
    uint32_t gps_alt_ref_count;  // 1
    uint8_t  gps_alt_ref_inline[4];

    // 7: GPSAltitude (1 rational -> offset)
    uint16_t gps_alt_tag;        // 0x0006
    uint16_t gps_alt_type;       // TIFF_RATIONAL
    uint32_t gps_alt_count;      // 1
    uint32_t gps_alt_offset;

    // 8: GPSTimeStamp (3 rationals -> offset)
    uint16_t gps_time_tag;       // 0x0007
    uint16_t gps_time_type;      // TIFF_RATIONAL
    uint32_t gps_time_count;     // 3
    uint32_t gps_time_offset;

    uint32_t gps_next_ifd;       // 0

    // Out-of-line data area (for fields > 4 bytes)
    char camera_make[16];        // "XIAO ESP32S3\0"
    char camera_model[16];       // "OV2640\0"
    char datetime[20];           // "YYYY:MM:DD HH:MM:SS\0"

    uint32_t lat_degrees[2];
    uint32_t lat_minutes[2];
    uint32_t lat_seconds[2];

    uint32_t lon_degrees[2];
    uint32_t lon_minutes[2];
    uint32_t lon_seconds[2];

    uint32_t altitude[2];

    uint32_t time_hour[2];
    uint32_t time_minute[2];
    uint32_t time_second[2];
};

class StaticEXIFGPS {
public:
    static bool init();
    static void updateGPS(double latitude, double longitude, float altitude,
                          uint32_t timestamp = 0, uint8_t fix_quality = 1);
    static size_t embedIntoJPEG(uint8_t* jpeg_buffer, size_t jpeg_size, size_t max_buffer_size);
    static size_t getHeaderSize() { return sizeof(StaticEXIFHeader); }
    static bool hasValidGPS();
    static void getCurrentGPS(double* lat, double* lon, float* alt);

private:
    static StaticEXIFHeader exif_header;
    static bool initialized;
    static bool gps_valid;

    static void initializeHeader();
    static uint32_t calculateOffset(const void* field);
};

#endif // EXIF_GPS_STATIC_H
