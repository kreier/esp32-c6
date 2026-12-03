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

#define I154_QUEUE_SIZE 32
#define I154_MAX_BYTES  64
#define MAX_I154_NODES  24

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
