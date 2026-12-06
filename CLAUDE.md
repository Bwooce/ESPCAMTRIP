# CLAUDE.md

Development guidance for AI assistants working on `ESPCAMTRIP`.

## Project Overview

Native **ESP-IDF 6.1.1+** firmware for the **Seeed Studio XIAO ESP32S3 Sense** combining geotagged UXGA photo capture, AWS S3 Signature V4 upload, NTRIP RTK corrections (with NTRIP Atlas global auto-discovery), and AprilTag (`tag36h11`) precision landing over MAVLink v2.

## Build & Configuration

- Toolchain: ESP-IDF `v6.1.1` (`source ~/esp/esp-idf-v6.1/export.sh`, Homebrew `python3` first on `PATH` on macOS).
- Target: `esp32s3` (8 MB QIO flash, 8 MB OPI PSRAM, USB Serial/JTAG console).
- Build: `idf.py build`
- Options: `main/Kconfig.projbuild` (`idf.py menuconfig` -> **ESPCAMTRIP Configuration**).

## Project Structure

- `main/` — Application managers and FreeRTOS tasks (`app_main.cpp`, `config`, `storage_manager`, `wifi_manager`, `power_manager`, `psram_manager`, `camera_manager`, `camera_mode_manager`, `exif_gps_static`, `apriltag_manager`, `gps_manager`, `mavlink_manager`, `ntrip_client`, `upload_manager`, `system_state`).
- `components/ntrip_atlas/` — Native ESP-IDF port of `Bwooce/ntrip-atlas` (122 compiled global services from `ntrip-atlas-data`, streaming sourcetable parser, `esp_tls` + NVS backend).
- `components/apriltag/` — Native ESP-IDF component built from `raspiduino/apriltag-esp32` (`tag36h11` + 6DOF pose estimation).
- `managed_components/espressif__esp32-camera/` — Managed via `main/idf_component.yml`.

## Hardware / Peripheral Ownership

- **SDSPI (default)**: MOSI=9, MISO=8, CLK=7, CS=21 (XIAO ESP32S3 Sense onboard microSD). Do not reuse GPIO 7, 8, 9, or 21 when SDSPI is enabled.
- **UART1 (`GPSManager`)**: TX=5, RX=6 — NMEA RX from GNSS receiver and optional raw RTCM3 TX (`CONFIG_ESPCAMTRIP_RTCM_OUTPUT_RAW`).
- **UART2 (`MAVLinkManager`)**: TX=43, RX=44 — MAVLink v2 (`0xFD`) TX (`HEARTBEAT`, `LANDING_TARGET`, `GPS_RTCM_DATA`) and RX (`GPS_RAW_INT`, `GLOBAL_POSITION_INT`).
- **USB Serial/JTAG**: GPIO 19/20 — Console logging (`CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG=y`).
- **Never touch GPIO 26–37**: Reserved for ESP32-S3 Flash and Octal PSRAM.
