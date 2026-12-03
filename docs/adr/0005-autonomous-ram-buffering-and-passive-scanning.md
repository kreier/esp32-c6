# ADR-0005: Autonomous ESP32-C6 RAM History Buffering & Passive-by-Default Scanning

- **Status:** Accepted
- **Date:** 2026-12-03

## Context

In `v0.2.0`, historical storage relied on keeping a browser connected to poll `/api/status` or stream USB Serial. Meanwhile, continuous active scanning (`WiFi.scanNetworks(..., passive=false)` and `BLEScan.setActiveScan(true)`) transmits Wi-Fi Probe Requests and BLE `SCAN_REQ` frames every cycle, adding unnecessary 2.4 GHz airtime congestion when no interactive user is watching.

## Decision

1. **Passive-by-Default Autonomous Background Cycles (every 30s):**
   - **Wi-Fi:** `passive = true` listens for AP beacons with zero Probe Requests.
   - **BLE:** `setActiveScan(false)` receives Xiaomi MiBeacon (`0xFE95`), Qingping (`0xFDCD`), and PVVX/ATC (`0x181A`) temperature, humidity, and battery advertisements passively without `SCAN_REQ` frames.
   - **IEEE 802.15.4:** Promiscuous capture is inherently passive.
   - **On-Demand Active Scan:** Clicking **Scan Now (Active)** (`/api/scan?active=1`) or toggling `/api/mode?passive=0` runs an active scan to retrieve `SCAN_RSP` device names, extra Service UUIDs, and probe responses.
2. **Fixed Static RAM Ring Buffers (~70 KB total, zero heap fragmentation):**
   - `chanHist[1008]` (36 B × 1,008 = ~35.4 KB): **7 days** of 10-minute averaged congestion across Wi-Fi CH 1–13 and 802.15.4 CH 11–26.
   - `sensorHist[1008]` (20 B × 1,008 = ~19.7 KB): 10-minute averaged environmental sensor readings (~7 days for 1 sensor, ~3.5 days for 2 sensors).
   - `battHist[256]` (16 B × 256 = ~4.0 KB): Daily battery averages per sensor MAC.
   - `wifiReg[128]` (~7.0 KB): Single deduplicated row per unique BSSID (`live` vs `last_seen`, peak RSSI, seen count).
   - `i154Reg[64]` (~4.0 KB): Persistent registry of discovered Zigbee & Thread/Matter nodes.
   - Synced to wall-clock UTC via SNTP (`configTime`) when connected to LAN Wi-Fi, and streamed chunk-by-chunk via `/api/history`, `/api/export`, or USB Serial `HIST`.

## Consequences

- **Positive:** Multi-day data collection continues uninterrupted even when all client PCs are off, with minimal 2.4 GHz RF pollution and ~196 KB free DRAM remaining for Wi-Fi/BLE/TLS OTA.
- **Negative:** C6 RAM history resets on power loss or reboot; syncing periodically to SpectraC6 Studio persists everything permanently into browser SQLite/IndexedDB.
