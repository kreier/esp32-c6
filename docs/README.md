# ESP32-C6 Hardware & Documentation Index

## ESP32-C6 SuperMini Pinout & Strapping Notes

| Pin | Function on SuperMini | Notes for Firmware |
| :--- | :--- | :--- |
| **GPIO8** | Onboard WS2812 RGB LED | Also a strapping pin during reset; safe to drive via `neopixelWrite(8, r, g, b)` after boot. |
| **GPIO9** | Physical **BOOT** button | Active LOW with pull-up. Hold at boot for ROM bootloader; hold **3s during runtime** in SpectraC6 to launch Wi-Fi Setup Captive Portal. |
| **USB D-/D+** | Native USB-Serial/JTAG | Enable `CDCOnBoot=cdc` so `Serial` works over the USB-C port for logs and Web Serial streaming. |
| **Flash** | 4 MB QIO/DIO | Partitioned via `min_spiffs` (App0: 1.9 MB, App1: 1.9 MB, NVS/OTAData/SPIFFS). |

## Architecture Decision Records

| ADR | Title | Status |
| :--- | :--- | :--- |
| [ADR-0001](adr/0001-dual-ui-embedded-and-github-pages.md) | Dual UI Architecture (Embedded + GitHub Pages) | Accepted |
| [ADR-0002](adr/0002-partition-scheme-min-spiffs-and-ota.md) | `min_spiffs` 1.9 MB OTA Partitioning & Dual Update Paths | Accepted |
| [ADR-0003](adr/0003-ieee802154-promiscuous-scanning.md) | Time-Multiplexed Raw IEEE 802.15.4 Promiscuous Scanning | Accepted |
| [ADR-0004](adr/0004-client-side-sqlite-persistence.md) | Client-Side SQLite Persistence on GitHub Pages | Accepted |
| [ADR-0005](adr/0005-autonomous-ram-buffering-and-passive-scanning.md) | Autonomous C6 RAM History Buffering & Passive Scanning | Accepted |
