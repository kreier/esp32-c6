#pragma once

#include <Arduino.h>

enum LedState {
  LED_BOOT,
  LED_IDLE_LAN,
  LED_PORTAL,
  LED_WIFI_SCAN,
  LED_BLE_SCAN,
  LED_154_SCAN,
  LED_OTA,
  LED_ERROR
};

#define I154_QUEUE_SIZE    32
#define I154_MAX_BYTES     64
#define MAX_I154_NODES     24

// Autonomous C6 RAM history capacities
#define CHAN_HIST_SLOTS    1008  // 7 days @ 10-min intervals (6 * 24 * 7)
#define SENSOR_HIST_SLOTS  1008  // ~7 days for 1 sensor / ~3.5 days for 2 sensors @ 6/hr
#define BATT_HIST_SLOTS    256   // Daily battery averages (~30+ days for multiple sensors)
#define MAX_ACTIVE_SENSORS 16    // Active sensor accumulators in current 10-min bucket
#define WIFI_REG_MAX       128   // Unique Wi-Fi BSSIDs remembered in RAM
#define I154_REG_MAX       64    // Unique 802.15.4 nodes remembered in RAM

struct I154RawFrame {
  uint8_t ch;
  int8_t  rssi;
  uint8_t lqi;
  uint8_t len;
  uint8_t data[I154_MAX_BYTES];
};

struct I154NodeSummary {
  uint8_t  ch;
  int8_t   rssi;
  uint8_t  lqi;
  uint16_t pkts;
  String   proto;
  String   typeLabel;
  String   pan;
  String   src;
  String   dst;
};

struct SensorReading {
  String text;
  bool   hasTemp  = false;
  float  tempC    = 0.0f;
  bool   hasHum   = false;
  float  humidity = 0.0f;
  bool   hasBatt  = false;
  int    battery  = 0;
};

// 36 bytes/slot -> 1008 slots = 36,288 bytes (~35.4 KB for 7 days)
struct ChannelBucket {
  uint32_t ts;
  uint16_t samples;
  uint8_t  wifiAvgX10[13];
  uint8_t  z154AvgX10[16];
};

// 20 bytes/slot -> 1008 slots = 20,160 bytes (~19.7 KB)
struct SensorHistEntry {
  uint8_t  mac[6];
  uint32_t ts;
  int16_t  tempX100;
  uint16_t humX100;
  uint8_t  batt;      // 0..100, 255 = N/A
  int8_t   rssi;
  uint16_t samples;
};

// 16 bytes/slot -> 256 slots = 4,096 bytes (4.0 KB)
struct DailyBattEntry {
  uint8_t  mac[6];
  uint32_t dayTs;     // UTC day start (epoch / 86400 * 86400) or relative day
  uint16_t battSum;
  uint16_t samples;
};

struct SensorAccum {
  bool     used;
  uint8_t  mac[6];
  char     name[24];
  int32_t  tempSumX100;
  uint16_t tempCount;
  uint32_t humSumX100;
  uint16_t humCount;
  uint16_t battSum;
  uint16_t battCount;
  int32_t  rssiSum;
  uint16_t rssiCount;
};

// 56 bytes/entry -> 128 entries = 7,168 bytes (7.0 KB)
struct WifiSeenEntry {
  bool     used;
  bool     live;
  uint8_t  bssid[6];
  char     ssid[33];
  uint8_t  ch;
  uint8_t  genCode;   // 6=Wi-Fi6, 4=Wi-Fi4, 3=Wi-Fi3, 1=Wi-Fi1, 0=Unknown
  int8_t   lastRssi;
  int8_t   maxRssi;
  uint32_t lastSeenTs;
  uint16_t seenCount;
};

// 64 bytes/entry -> 64 entries = 4,096 bytes (4.0 KB)
struct I154SeenEntry {
  bool     used;
  bool     live;
  uint8_t  ch;
  uint8_t  protoCode; // 1=Zigbee, 2=Thread/Matter
  uint16_t pan;
  char     src[20];
  char     typeLabel[24];
  int8_t   lastRssi;
  uint8_t  lqi;
  uint32_t lastSeenTs;
  uint32_t totalPkts;
};
