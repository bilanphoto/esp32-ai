#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <time.h>
#include "board_config.h"

#define MAX_ALARMS 6

struct AlarmItem {
  bool used = false;
  bool enabled = false;
  uint8_t hour = 7;
  uint8_t minute = 0;
  bool repeatDaily = false;
  String label;
  int lastFiredYday = -1;
  int lastFiredMin = -1;
};

// ============================================================================
// Offline-Capable NTP (UTC+7) + NVS Alarm Clock & Countdown Timer Manager
// ============================================================================
class AlarmManager {
public:
  AlarmItem alarms[MAX_ALARMS];

  void begin() {
    prefs_.begin("bilan_alarm", false);
    loadAlarms();
  }

  // เรียกหลังเชื่อมต่อ WiFi สำเร็จ เพื่อซิงก์เวลาประเทศไทย (UTC+7)
  void syncNTP() {
    if (ntpConfigured_) return;
    configTime(7 * 3600, 0, "pool.ntp.org", "time.google.com", "time.nist.gov");
    ntpConfigured_ = true;
    Serial.println("[Alarm] NTP sync requested (UTC+7)");
  }

  bool isTimeSynced() const {
    time_t now = time(nullptr);
    return now > 1700000000;  // หลังปี 2023 แปลว่าซิงก์ NTP แล้ว
  }

  String getCurrentTimeString() const {
    if (!isTimeSynced()) return "--:--:--";
    struct tm tmNow;
    localtime_r(&nowEpoch_(), &tmNow);
    char buf[16];
    snprintf(buf, sizeof(buf), "%02d:%02d:%02d", tmNow.tm_hour, tmNow.tm_min, tmNow.tm_sec);
    return String(buf);
  }

  String getCurrentHMString() const {
    if (!isTimeSynced()) return "--:--";
    time_t t = time(nullptr);
    struct tm tmNow;
    localtime_r(&t, &tmNow);
    char buf[8];
    snprintf(buf, sizeof(buf), "%02d:%02d", tmNow.tm_hour, tmNow.tm_min);
    return String(buf);
  }

  int addAlarm(uint8_t hour, uint8_t minute, const String& label, bool repeatDaily = false) {
    hour %= 24;
    minute %= 60;
    // ถ้ามีเวลาเดียวกันอยู่แล้ว อัปเดตแทน
    for (int i = 0; i < MAX_ALARMS; ++i) {
      if (alarms[i].used && alarms[i].hour == hour && alarms[i].minute == minute) {
        alarms[i].enabled = true;
        alarms[i].repeatDaily = repeatDaily;
        alarms[i].label = label.length() > 0 ? label : "นาฬิกาปลุก";
        alarms[i].lastFiredYday = -1;
        saveAlarms();
        return i;
      }
    }
    for (int i = 0; i < MAX_ALARMS; ++i) {
      if (!alarms[i].used) {
        alarms[i].used = true;
        alarms[i].enabled = true;
        alarms[i].hour = hour;
        alarms[i].minute = minute;
        alarms[i].repeatDaily = repeatDaily;
        alarms[i].label = label.length() > 0 ? label : "นาฬิกาปลุก";
        alarms[i].lastFiredYday = -1;
        saveAlarms();
        return i;
      }
    }
    return -1;  // เต็ม 6 รายการ
  }

  bool deleteAlarm(int idx) {
    if (idx < 0 || idx >= MAX_ALARMS) return false;
    alarms[idx].used = false;
    alarms[idx].enabled = false;
    alarms[idx].label = "";
    saveAlarms();
    return true;
  }

  void clearAllAlarms() {
    for (int i = 0; i < MAX_ALARMS; ++i) {
      alarms[i].used = false;
      alarms[i].enabled = false;
      alarms[i].label = "";
    }
    timerActive_ = false;
    saveAlarms();
  }

  bool toggleAlarm(int idx) {
    if (idx < 0 || idx >= MAX_ALARMS || !alarms[idx].used) return false;
    alarms[idx].enabled = !alarms[idx].enabled;
    saveAlarms();
    return true;
  }

  // ตั้งจับเวลาถอยหลัง (ทำงานได้แม้ยังไม่ซิงก์ NTP!)
  void setTimer(uint32_t seconds, const String& label) {
    if (seconds == 0) return;
    timerActive_ = true;
    timerEndMs_ = millis() + (seconds * 1000UL);
    timerLabel_ = label.length() > 0 ? label : "ครบเวลาแล้ว";
    Serial.printf("[Alarm] Timer set: %lu sec (%s)\n", (unsigned long)seconds, timerLabel_.c_str());
  }

  void cancelTimer() {
    timerActive_ = false;
  }

  uint32_t getTimerRemainingSec() const {
    if (!timerActive_) return 0;
    long diff = (long)(timerEndMs_ - millis());
    return diff > 0 ? (uint32_t)(diff / 1000) : 0;
  }

  bool isRinging() const { return ringing_; }
  String getRingingLabel() const { return ringingLabel_; }

  void stopRinging() {
    ringing_ = false;
    ringingLabel_ = "";
  }

  // เรียกใน loop() — คืนค่า true ในวินาทีที่นาฬิกาปลุก/จับเวลาเริ่มดัง!
  bool tick(bool& shouldPlayChimeNow) {
    shouldPlayChimeNow = false;
    unsigned long nowMs = millis();

    // หากกำลังดังอยู่ เล่นเมโลดี้ซ้ำทุก 1.5 วิ และหยุดอัตโนมัติหลัง 90 วิ
    if (ringing_) {
      if (nowMs - ringingStartMs_ > 90000UL) {
        stopRinging();
        return false;
      }
      if (nowMs - lastChimeMs_ >= 1500UL) {
        lastChimeMs_ = nowMs;
        shouldPlayChimeNow = true;
      }
      return false;
    }

    // 1. ตรวจ Countdown Timer
    if (timerActive_ && (long)(nowMs - timerEndMs_) >= 0) {
      timerActive_ = false;
      startRinging(timerLabel_);
      shouldPlayChimeNow = true;
      return true;
    }

    // 2. ตรวจนาฬิกาปลุกตามเวลา NTP (เช็กทุก 1 วิ)
    if (nowMs - lastCheckMs_ < 1000UL) return false;
    lastCheckMs_ = nowMs;

    if (!isTimeSynced()) return false;
    time_t t = time(nullptr);
    struct tm tmNow;
    localtime_r(&t, &tmNow);

    for (int i = 0; i < MAX_ALARMS; ++i) {
      if (!alarms[i].used || !alarms[i].enabled) continue;
      if (alarms[i].hour == tmNow.tm_hour && alarms[i].minute == tmNow.tm_min) {
        if (alarms[i].lastFiredYday == tmNow.tm_yday && alarms[i].lastFiredMin == tmNow.tm_min) {
          continue;  // ดังไปแล้วในนาทีนี้
        }
        alarms[i].lastFiredYday = tmNow.tm_yday;
        alarms[i].lastFiredMin = tmNow.tm_min;
        if (!alarms[i].repeatDaily) {
          alarms[i].enabled = false;
          saveAlarms();
        }
        startRinging(alarms[i].label);
        shouldPlayChimeNow = true;
        return true;
      }
    }
    return false;
  }

  void fillJson(JsonObject root) const {
    root["time_synced"] = isTimeSynced();
    root["current_time"] = getCurrentTimeString();
    root["ringing"] = ringing_;
    root["ringing_label"] = ringingLabel_;
    root["timer_active"] = timerActive_;
    root["timer_remaining_sec"] = getTimerRemainingSec();
    root["timer_label"] = timerLabel_;

    JsonArray arr = root["alarms"].to<JsonArray>();
    for (int i = 0; i < MAX_ALARMS; ++i) {
      if (!alarms[i].used) continue;
      JsonObject a = arr.add<JsonObject>();
      a["id"] = i;
      a["hour"] = alarms[i].hour;
      a["minute"] = alarms[i].minute;
      char hm[8];
      snprintf(hm, sizeof(hm), "%02u:%02u", alarms[i].hour, alarms[i].minute);
      a["time"] = hm;
      a["enabled"] = alarms[i].enabled;
      a["repeat_daily"] = alarms[i].repeatDaily;
      a["label"] = alarms[i].label;
    }
  }

private:
  Preferences prefs_;
  bool ntpConfigured_ = false;
  bool ringing_ = false;
  String ringingLabel_;
  unsigned long ringingStartMs_ = 0;
  unsigned long lastChimeMs_ = 0;
  unsigned long lastCheckMs_ = 0;

  bool timerActive_ = false;
  unsigned long timerEndMs_ = 0;
  String timerLabel_;

  static time_t& nowEpoch_() {
    static time_t t;
    t = time(nullptr);
    return t;
  }

  void startRinging(const String& label) {
    ringing_ = true;
    ringingLabel_ = label.length() > 0 ? label : "Alarm!";
    ringingStartMs_ = millis();
    lastChimeMs_ = millis();
    Serial.printf("[Alarm] RINGING: %s\n", ringingLabel_.c_str());
  }

  void loadAlarms() {
    for (int i = 0; i < MAX_ALARMS; ++i) {
      String k = "a" + String(i);
      alarms[i].used = prefs_.getBool((k + "u").c_str(), false);
      if (alarms[i].used) {
        alarms[i].enabled     = prefs_.getBool((k + "e").c_str(), true);
        alarms[i].hour        = prefs_.getUChar((k + "h").c_str(), 7);
        alarms[i].minute      = prefs_.getUChar((k + "m").c_str(), 0);
        alarms[i].repeatDaily = prefs_.getBool((k + "r").c_str(), false);
        alarms[i].label       = prefs_.getString((k + "l").c_str(), "นาฬิกาปลุก");
      }
    }
  }

  void saveAlarms() {
    for (int i = 0; i < MAX_ALARMS; ++i) {
      String k = "a" + String(i);
      prefs_.putBool((k + "u").c_str(), alarms[i].used);
      if (alarms[i].used) {
        prefs_.putBool((k + "e").c_str(), alarms[i].enabled);
        prefs_.putUChar((k + "h").c_str(), alarms[i].hour);
        prefs_.putUChar((k + "m").c_str(), alarms[i].minute);
        prefs_.putBool((k + "r").c_str(), alarms[i].repeatDaily);
        prefs_.putString((k + "l").c_str(), alarms[i].label);
      }
    }
  }
};
