# ADR-0003: Time-Multiplexed Raw IEEE 802.15.4 Promiscuous Scanning

- **Status:** Accepted
- **Date:** 2026-12-03

## Context

The user wants SpectraC6 to expand beyond Wi-Fi and BLE to detect **Zigbee** and **Thread / Matter** activity on 2.4 GHz (IEEE 802.15.4 channels 11–26).

Using the full Arduino `Zigbee.h` (ZBOSS) or OpenThread stacks creates three problems:
1. Full protocol stacks act as active network nodes (Coordinator/Router/End Device) and **do not expose promiscuous passive discovery** of foreign Zigbee PANs and Thread networks simultaneously.
2. Bundling both full ZBOSS + OpenThread + Wi-Fi + BLE + TLS HTTPUpdate would blow past flash and RAM limits.
3. The ESP32-C6 has a single 2.4 GHz RF front-end shared between Wi-Fi, BLE, and IEEE 802.15.4.

## Decision

Use Espressif's low-level **IEEE 802.15.4 MAC/PHY driver (`esp_ieee802154.h`)** in **time-multiplexed promiscuous mode** during each scan cycle:

1. **Radio Time-Slicing per Scan Cycle:**
   - **Phase 1 (Cyan LED):** Wi-Fi passive/active scan across channels 1–13.
   - **Phase 2 (Blue LED):** BLE active scan (4s) for beacons and Xiaomi/Qingping/ATC environmental sensors.
   - **Phase 3 (Magenta LED):** Enable IEEE 802.15.4 in promiscuous mode (`esp_ieee802154_enable()`, `esp_ieee802154_set_promiscuous(true)`), sweep channels **11–26** (dwelling briefly on each channel, e.g., 100 ms/ch = ~1.6s total) to collect raw 802.15.4 frames (`esp_ieee802154_receive_done` ISR callback into a lock-free ring buffer), then cleanly disable (`esp_ieee802154_disable()`) so Wi-Fi/HTTP server resumes full bandwidth.
2. **Frame Classification (Zigbee vs. Thread / Matter):**
   - Decode the IEEE 802.15.4 MAC Frame Control Field (FCF: frame type, frame version `2003/2006` vs `2015`, addressing mode), PAN ID, source/destination addresses, RSSI, and LQI.
   - **Zigbee heuristics:** IEEE 802.15.4-2003/2006 frames (`frame_version <= 1`), Zigbee Beacon payloads (Protocol ID `0x00`, Stack Profile, Extended PAN ID), or MAC Data/Command frames on typical Zigbee PANs.
   - **Thread / Matter heuristics:** IEEE 802.15.4-2015 Enhanced Beacons / Information Elements (`frame_version == 2`), Thread MLE / 6LoWPAN compressed headers (`0x78`/`0x7A` dispatch or Mesh Link Establishment), or Security Level 5 auxiliary headers characteristic of Thread 1.x / Matter-over-Thread.

## Consequences

- **Positive:** Passively detects both Zigbee and Thread/Matter networks and devices across all 16 channels (11–26) in ~1.6 seconds with minimal flash footprint and zero network joining required.
- **Negative:** Because encrypted Zigbee/Thread payloads cannot be decrypted without network keys, protocol classification between Zigbee and Thread/Matter is based on IEEE 802.15.4 MAC header fields, frame versions, beacon payloads, and 6LoWPAN/NWK header signatures; during the ~1.6s 802.15.4 dwell window, HTTP responses pause briefly until Wi-Fi resumes.
