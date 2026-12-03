# ADR-0004: Client-Side SQLite Persistence (`sql.js` + IndexedDB) on GitHub Pages

- **Status:** Accepted
- **Date:** 2026-12-03

## Context

The user wants to persist historical observations across scan cycles:
- A list of all **Wi-Fi networks** ever seen (`SSID`, `BSSID`, channel, generation, `first_seen`, `last_seen`, peak/latest RSSI, sighting count).
- Historical readings from **BLE environmental sensors** (especially Xiaomi MiBeacon, Qingping, and PVVX/ATC temperature, humidity, and battery sensors).

Storing unbounded multi-day time-series inside the ESP32-C6's 4 MB flash (`min_spiffs` leaves only 128 KB SPIFFS) would wear out flash and fill storage within hours.

## Decision

Implement **SQLite directly inside the GitHub Pages companion app (`web/`)** using **`sql.js` (SQLite compiled to WebAssembly)** backed by **IndexedDB** persistence:

- **Schema:**
  - `wifi_networks (bssid TEXT PRIMARY KEY, ssid TEXT, channel INTEGER, gen TEXT, first_seen TEXT, last_seen TEXT, last_rssi INTEGER, max_rssi INTEGER, seen_count INTEGER)`
  - `sensor_readings (id INTEGER PRIMARY KEY AUTOINCREMENT, mac TEXT, name TEXT, vendor TEXT, temp_c REAL, humidity REAL, battery INTEGER, rssi INTEGER, raw_text TEXT, recorded_at TEXT)`
  - `zigbee_thread_nodes (key TEXT PRIMARY KEY, protocol TEXT, channel INTEGER, pan_id TEXT, src_addr TEXT, frame_type TEXT, first_seen TEXT, last_seen TEXT, last_rssi INTEGER, lqi INTEGER, packet_count INTEGER)`
- **Persistence:** On every ingested scan (via HTTP poll, Web Serial, or JSON import), SpectraC6 Studio runs parameterized `INSERT ... ON CONFLICT DO UPDATE` / `INSERT` statements in SQLite and saves the serialized `.sqlite` database bytes to `IndexedDB`.
- **Portability:** Users can run built-in SQL queries/filters, view temperature/humidity history charts, and **export/import the raw `.sqlite` database file** at any time.

## Consequences

- **Positive:** Zero flash wear on the ESP32-C6, true relational SQLite storage right in the browser, instant `.sqlite` export for Python/Jupyter/DBeaver analysis, and works entirely serverless on GitHub Pages.
- **Negative:** History is recorded while SpectraC6 Studio is open (or when JSON snapshots exported from the C6 are imported).
