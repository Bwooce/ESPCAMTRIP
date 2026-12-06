# ESPCAMTRIP

Native ESP-IDF 6.1.1+ firmware for the **Seeed Studio XIAO ESP32S3 Sense** combining time-lapse geotagged photography, AWS S3 cloud upload (Signature V4), NTRIP RTK corrections with NTRIP Atlas global auto-discovery, and AprilTag (`tag36h11`) precision landing over MAVLink v2.

## Features

- **Native ESP-IDF 6.1.1+**: Zero Arduino dependencies; uses `esp_wifi`, `esp_tls` + `esp_crt_bundle`, `esp_http_client`, `esp_vfs_fat` (SDSPI / SD_MMC), `esp_pm` DFS, `esp_psram`, `cJSON`, and PSA Crypto (Mbed TLS 4.1.1).
- **Multi-Mode Camera State Machine**:
  - `IDLE`: Camera powered down.
  - `MISSION`: UXGA (1600x1200) JPEG capture with zero-allocation static EXIF GPS embedding and JSON metadata.
  - `LANDING`: VGA (640x480) grayscale capture with `tag36h11` AprilTag detection + 6DOF pose estimation (`components/apriltag`).
- **NTRIP RTK Client + NTRIP Atlas**:
  - Live streaming RTCM3 parser with CRC24Q validation and L1+L2+L5 band relay (configurable in `menuconfig`).
  - Integrated `components/ntrip_atlas` built from `Bwooce/ntrip-atlas` (122 compiled global NTRIP services + live streaming sourcetable discovery over `esp_tls` and NVS persistence).
  - Supports both **MAVLink v2 `GPS_RTCM_DATA`** (fragmented up to 720 bytes) and **Raw RTCM3 UART** output (for direct ZED-F9P / NEO-M8P connection).
- **Unified MAVLink v2 (`0xFD`)**:
  - Mutex-protected UART2 TX for `HEARTBEAT`, `LANDING_TARGET` (with v2 position + quaternion extension fields), and `GPS_RTCM_DATA`.
  - MAVLink v1/v2 RX parsing for `GPS_RAW_INT` and `GLOBAL_POSITION_INT`.
- **AWS S3 Streaming Upload**: Real AWS Signature V4 (`AWS4-HMAC-SHA256`) via PSA Crypto with streaming file reads (4 KB chunks) and retry backoff.

## Hardware (Seeed Studio XIAO ESP32S3 Sense)

Console output uses native **USB Serial/JTAG** (GPIO 19/20), leaving UART0 pins (GPIO 43/44) free for MAVLink. All pins are configurable via `idf.py menuconfig` -> **ESPCAMTRIP Configuration**.

| Function | Default GPIO | Notes |
|----------|--------------|-------|
| microSD SPI (MOSI / MISO / CLK / CS) | 9 / 8 / 7 / 21 | XIAO ESP32S3 Sense expansion board onboard microSD |
| Capture Mode Button | 1 (D0) | Active low, internal pull-up |
| Upload Button | 2 (D1) | Active low, internal pull-up |
| Status LED | -1 (disabled) | GPIO 21 is shared with Sense microSD CS |
| GPS / Raw RTCM UART1 (TX / RX) | 5 (D4) / 6 (D5) | Direct GNSS receiver (NMEA RX, optional raw RTCM TX) |
| MAVLink UART2 (TX / RX) | 43 (D6) / 44 (D7) | Flight controller (ArduPilot / PX4) |
| Battery ADC | -1 (disabled) | Optional ESP32-S3 ADC1 pin (GPIO 1-10) |

## Build & Flash (ESP-IDF 6.1.1+)

```bash
source ~/esp/esp-idf-v6.1/export.sh
idf.py set-target esp32s3
idf.py menuconfig   # Optional: adjust pins, RTCM output mode, GPS input mode, SD mode
idf.py build
idf.py -p /dev/cu.usbmodem* flash monitor
```

## SD Card Configuration (`/config.json`)

```json
{
  "wifi": {
    "ssid": "YOUR_WIFI_SSID",
    "password": "YOUR_WIFI_PASSWORD"
  },
  "s3": {
    "access_key": "YOUR_AWS_ACCESS_KEY",
    "secret_key": "YOUR_AWS_SECRET_KEY",
    "region": "ap-southeast-2",
    "bucket": "your-bucket-name"
  },
  "ntrip": {
    "enabled": true,
    "server": "",
    "port": 443,
    "mountpoint": "",
    "username": "",
    "password": "",
    "gga_message": "",
    "use_ssl": true
  },
  "timing": {
    "CAPTURE_INTERVAL": 500
  },
  "camera": {
    "JPEG_QUALITY": 10,
    "FRAME_SIZE": 13
  }
}
```

Leave `ntrip.server` and `ntrip.mountpoint` empty to use **NTRIP Atlas** automatic service discovery once a live GPS fix is available.

## License

MIT License - see [LICENSE](LICENSE).
