# Changelog

All notable changes to this repository and the **SpectraC6** firmware/web studio are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.2.0] - 2026-12-03

### Added
- **IEEE 802.15.4 Scanning (Zigbee & Thread/Matter):**
  - Time-multiplexed promiscuous capture across 802.15.4 channels 11–26 using native `esp_ieee802154` driver APIs.
  - Frame classification distinguishing **Zigbee** (beacons, NWK/data, MAC commands) vs. **Thread / Matter** (Enhanced Beacons, IEEE 802.15.4-2015 frames, PAN ID, source/destination short & extended addresses, RSSI, LQI, and per-channel activity counts).
- **Onboard RGB LED Status Indicator (GPIO8):**
  - Visualizes radio state in real time: Cyan (Wi-Fi scan), Blue (BLE scan), Magenta (Zigbee/Thread 802.15.4 scan), Green (Connected/Idle), Amber (Captive Portal), White/Yellow (OTA update), Red (Error).
- **BOOT Button Long-Press Config Mode (GPIO9):**
  - Holding BOOT for 3 seconds triggers Captive Portal Wi-Fi Setup Mode (`C6-Spectrum-Setup`) and persists clean reboot into AP mode.
- **Large OTA Partition & Self-Updating Firmware:**
  - Standardized on `min_spiffs` (1.9 MB × 2 OTA partitions) via `PartitionScheme=min_spiffs`.
  - Added `/api/ota/github` endpoint and **"Update Firmware"** dashboard button that fetches and flashes the latest release binary over HTTPS directly from GitHub Releases (`HTTPUpdate` + `WiFiClientSecure`).
  - Added `/api/ota/upload` endpoint for manual `.bin` upload fallback.
  - Added `/api/version` and `/api/export` JSON endpoints with CORS (`Access-Control-Allow-Origin: *`) and Private Network Access headers.
  - Added **Web Serial JSON streaming** (`SCAN` / `JSON` commands over USB CDC) so GitHub Pages can ingest live scans directly over USB without Mixed Content issues.
- **SpectraC6 Studio on GitHub Pages (`web/`):**
  - Rich multi-protocol dashboard (Wi-Fi 1–13 & 802.15.4 CH 11–26 visualizations, protocol breakdowns, Zigbee/Thread/Matter device table, Xiaomi/Qingping/ATC environmental cards).
  - **Browser-side SQLite (`sql.js` + IndexedDB)** database recording historical Wi-Fi AP sightings (`first_seen`, `last_seen`, `max_rssi`, `seen_count`) and historical Xiaomi/Qingping/ATC temperature, humidity, and battery readings with interactive charts and `.sqlite` / CSV export.
  - **USB Web Flasher** powered by `esp-web-tools` (`manifest.json`) integrated directly into the site.
- **Repository Framework & CI/CD:**
  - Added `CHANGELOG.md`, `CONTRIBUTING.md`, hardware guide (`docs/README.md`), and Architecture Decision Records (`docs/adr/0001`–`0004`).
  - Added GitHub Actions workflow to compile ESP32-C6 firmware (`min_spiffs`), attach binaries to GitHub Releases, generate `esp-web-tools` manifest, and deploy SpectraC6 Studio to GitHub Pages.

### Fixed
- Corrected `README.md` hardware target description from ESP32-C5 to **ESP32-C6 SuperMini** (2.4 GHz Wi-Fi 6, BLE 5.3, IEEE 802.15.4).

## [0.1.0] - 2026-12-03

### Added
- Initial **SpectraC6** (`firmware/C6-Ether/C6-Ether.ino`) sketch for ESP32-C6 SuperMini (~1.49 MB build).
- 2.4 GHz Wi-Fi (CH 1–13) and active BLE 4.x/5.x scanning with Xiaomi MiBeacon (`0xFE95`), Qingping (`0xFDCD`), and PVVX/ATC (`0x181A`) sensor decoding.
- Embedded dark-mode dashboard and NVS-backed Captive Portal Wi-Fi setup (`http://c6-scanner.local/`).
