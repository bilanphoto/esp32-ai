#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <ArduinoJson.h>
#include "board_config.h"
#include "config_manager.h"

// ============================================================================
// Self-Diagnostics & System Telemetry (Auto-Scan Battery ADC0/ADC1, Temp, WiFi)
// ============================================================================
struct SystemStatus {
  bool batterySupported = false;
  int batteryPin = -1;
  float batteryVolts = 0.0f;
  int batteryPercent = -1;
  uint32_t adc0Mv = 0;
  uint32_t adc1Mv = 0;

  float chipTempC = 0.0f;
  uint32_t freeHeapKB = 0;
  uint32_t minFreeHeapKB = 0;
  uint32_t uptimeSec = 0;

  bool wifiConnected = false;
  String wifiSsid;
  String ip;
  int rssi = 0;
  String wifiQuality;

  uint8_t speakerVolume = 0;
  uint8_t micGain = 0;
  bool codecPresent = false;
  String i2cDevices;
};

class SystemMonitor {
public:
  void begin() {
    analogReadResolution(12);
    // ตั้ง ADC ทั้ง GPIO 0 และ GPIO 1 (ขา ADC1 ที่ว่างบนบอร์ด XMini-C3)
    if (PIN_I2C_SDA != 0 && PIN_I2C_SCL != 0) {
      analogSetPinAttenuation(0, ADC_11db);
    }
    if (PIN_I2C_SDA != 1 && PIN_I2C_SCL != 1) {
      analogSetPinAttenuation(1, ADC_11db);
    }
  }

  SystemStatus readStatus(const AppConfig& cfg, bool codecOk, const String& i2cSummary) {
    SystemStatus st;

    // 1. อ่านแรงดัน ADC ทั้ง GPIO 0 และ GPIO 1 เพื่อตรวจจับขาแบตเตอรี่อัตโนมัติ
    if (PIN_I2C_SDA != 0 && PIN_I2C_SCL != 0) st.adc0Mv = readAvgMv(0);
    if (PIN_I2C_SDA != 1 && PIN_I2C_SCL != 1) st.adc1Mv = readAvgMv(1);

    // ตรวจสอบวงจรแบ่งแรงดัน 100k/100k (2:1 -> 1400..2200mV) ก่อน แล้วค่อยเช็ก 200k/100k (3:1 -> 950..1399mV)
    const int pins[2] = { 1, 0 };  // เช็ก GPIO 1 ก่อน (พบบ่อยในบอร์ด XMini-C3 ที่มีวัดแบต) แล้วเช็ก GPIO 0
    const uint32_t mvs[2] = { st.adc1Mv, st.adc0Mv };

    for (int i = 0; i < 2; ++i) {
      if (mvs[i] >= 1400 && mvs[i] <= 2200) {
        st.batterySupported = true;
        st.batteryPin = pins[i];
        st.batteryVolts = (mvs[i] / 1000.0f) * 2.0f;
        st.batteryPercent = estimateLiPoPercent(st.batteryVolts);
        break;
      }
    }
    if (!st.batterySupported) {
      for (int i = 0; i < 2; ++i) {
        if (mvs[i] >= 950 && mvs[i] < 1400) {
          st.batterySupported = true;
          st.batteryPin = pins[i];
          st.batteryVolts = (mvs[i] / 1000.0f) * 3.0f;
          st.batteryPercent = estimateLiPoPercent(st.batteryVolts);
          break;
        }
      }
    }

    // 2. อุณหภูมิภายในชิป ESP32-C3
    st.chipTempC = temperatureRead();

    // 3. RAM และเวลาทำงาน
    st.freeHeapKB    = ESP.getFreeHeap() / 1024;
    st.minFreeHeapKB = ESP.getMinFreeHeap() / 1024;
    st.uptimeSec     = millis() / 1000;

    // 4. สถานะ WiFi
    st.wifiConnected = (WiFi.status() == WL_CONNECTED);
    st.wifiSsid      = st.wifiConnected ? WiFi.SSID() : cfg.wifiSsid;
    st.ip            = st.wifiConnected ? WiFi.localIP().toString() : WiFi.softAPIP().toString();
    st.rssi          = st.wifiConnected ? WiFi.RSSI() : 0;
    if (!st.wifiConnected)      st.wifiQuality = "ไม่ได้เชื่อมต่อ";
    else if (st.rssi >= -55)    st.wifiQuality = "ดีมาก";
    else if (st.rssi >= -68)    st.wifiQuality = "ดี";
    else if (st.rssi >= -78)    st.wifiQuality = "ปานกลาง";
    else                        st.wifiQuality = "อ่อน";

    // 5. ฮาร์ดแวร์และเสียง
    st.speakerVolume = cfg.speakerVolume;
    st.micGain       = cfg.micGain;
    st.codecPresent  = codecOk;
    st.i2cDevices    = i2cSummary;

    return st;
  }

  static void fillJson(JsonObject obj, const SystemStatus& st) {
    obj["fw_version"]        = FW_VERSION;
    obj["battery_supported"] = st.batterySupported;
    obj["battery_pin"]       = st.batteryPin;
    obj["battery_volts"]     = roundf(st.batteryVolts * 100.0f) / 100.0f;
    obj["battery_percent"]   = st.batteryPercent;
    obj["adc0_mv"]           = st.adc0Mv;
    obj["adc1_mv"]           = st.adc1Mv;
    obj["chip_temp_c"]       = roundf(st.chipTempC * 10.0f) / 10.0f;
    obj["free_heap_kb"]      = st.freeHeapKB;
    obj["min_free_heap_kb"]  = st.minFreeHeapKB;
    obj["uptime_sec"]        = st.uptimeSec;
    obj["wifi_connected"]    = st.wifiConnected;
    obj["wifi_ssid"]         = st.wifiSsid;
    obj["ip"]                = st.ip;
    obj["wifi_rssi"]         = st.rssi;
    obj["wifi_quality"]      = st.wifiQuality;
    obj["speaker_volume"]    = st.speakerVolume;
    obj["mic_gain"]          = st.micGain;
    obj["codec_ok"]          = st.codecPresent;
    obj["i2c_devices"]       = st.i2cDevices;
  }

private:
  static uint32_t readAvgMv(int pin) {
    uint32_t sum = 0;
    for (int i = 0; i < 16; ++i) {
      sum += analogReadMilliVolts(pin);
    }
    return sum / 16;
  }

  // กราฟแรงดันแบต LiPo 1S (3.30V = 0% .. 4.20V = 100%)
  static int estimateLiPoPercent(float v) {
    if (v >= 4.20f) return 100;
    if (v <= 3.30f) return 0;
    struct Point { float v; int p; };
    static const Point table[] = {
      {4.20f, 100}, {4.10f, 90}, {4.00f, 80}, {3.92f, 70},
      {3.85f, 60},  {3.79f, 50}, {3.75f, 40}, {3.70f, 30},
      {3.65f, 20},  {3.55f, 10}, {3.30f, 0}
    };
    const int n = sizeof(table) / sizeof(table[0]);
    for (int i = 0; i < n - 1; ++i) {
      if (v >= table[i + 1].v) {
        float ratio = (v - table[i + 1].v) / (table[i].v - table[i + 1].v);
        return table[i + 1].p + (int)roundf(ratio * (table[i].p - table[i + 1].p));
      }
    }
    return 0;
  }
};
