#pragma once

#include <Arduino.h>
#include <Preferences.h>

struct AppConfig {
  // WiFi
  String wifiSsid;
  String wifiPass;

  // Bridge Server (Python WebSocket <-> Gemini Live API)
  String bridgeHost;
  uint16_t bridgePort;
  String bridgePath;

  // Gemini Settings (ส่งให้ Bridge Server ตอนเชื่อมต่อ)
  String geminiApiKey;
  String geminiModel;
  String geminiVoice;
  String voiceEffect;         // normal | child | robot | cute_robot
  String systemPrompt;

  // Audio & Hands-Free / Barge-in Settings
  uint8_t speakerVolume;      // 0 - 100
  uint8_t micGain;            // 0 - 100
  uint16_t vadThreshold;      // RMS threshold เมื่ออยู่ในโหมดปกติ (เช่น 450)
  uint16_t bargeInThreshold;  // RMS threshold เมื่อ AI กำลังพูด (สูงกว่าปกติเพื่อกันเสียงลำโพงย้อนเข้าไมค์ เช่น 1800)
  bool handsFreeEnabled;      // เปิดโหมดพูดได้เลยไม่ต้องกดปุ่ม

  // OTA Settings
  String otaUrl;              // URL ของไฟล์ .bin สำหรับอัปเดตผ่าน HTTP OTA
};

class ConfigManager {
public:
  AppConfig cfg;

  void begin() {
    prefs_.begin("xiaozhi_ai", false);
    load();
  }

  void load() {
    cfg.wifiSsid         = prefs_.getString("wifi_ssid", "");
    cfg.wifiPass         = prefs_.getString("wifi_pass", "");

    cfg.bridgeHost       = prefs_.getString("br_host", "192.168.1.100");
    cfg.bridgePort       = prefs_.getUShort("br_port", 8765);
    cfg.bridgePath       = prefs_.getString("br_path", "/ws");

    cfg.geminiApiKey     = prefs_.getString("gem_key", "");
    cfg.geminiModel      = prefs_.getString("gem_model", "gemini-2.5-flash-native-audio-preview-12-2025");
    cfg.geminiVoice      = prefs_.getString("gem_voice", "Aoede");
    cfg.voiceEffect      = prefs_.getString("voice_fx", "normal");
    cfg.systemPrompt     = prefs_.getString(
      "sys_prompt",
      "คุณคือเสี่ยวจื้อ (Xiaozhi) ผู้ช่วย AI อัจฉริยะที่น่ารักและเป็นกันเอง พูดคุยภาษาไทยเป็นธรรมชาติ กระชับ ชัดเจน และตอบโต้ได้ทันทีเมื่อถูกพูดแทรก"
    );

    cfg.speakerVolume    = prefs_.getUChar("spk_vol", 75);
    cfg.micGain          = prefs_.getUChar("mic_gain", 65);
    cfg.vadThreshold     = prefs_.getUShort("vad_th", 800);
    cfg.bargeInThreshold = prefs_.getUShort("barge_th", 3500);
    cfg.handsFreeEnabled = prefs_.getBool("handsfree", true);

    cfg.otaUrl           = prefs_.getString("ota_url", "");
  }

  void save() {
    prefs_.putString("wifi_ssid", cfg.wifiSsid);
    prefs_.putString("wifi_pass", cfg.wifiPass);

    prefs_.putString("br_host", cfg.bridgeHost);
    prefs_.putUShort("br_port", cfg.bridgePort);
    prefs_.putString("br_path", cfg.bridgePath);

    prefs_.putString("gem_key", cfg.geminiApiKey);
    prefs_.putString("gem_model", cfg.geminiModel);
    prefs_.putString("gem_voice", cfg.geminiVoice);
    prefs_.putString("voice_fx", cfg.voiceEffect);
    prefs_.putString("sys_prompt", cfg.systemPrompt);

    prefs_.putUChar("spk_vol", cfg.speakerVolume);
    prefs_.putUChar("mic_gain", cfg.micGain);
    prefs_.putUShort("vad_th", cfg.vadThreshold);
    prefs_.putUShort("barge_th", cfg.bargeInThreshold);
    prefs_.putBool("handsfree", cfg.handsFreeEnabled);

    prefs_.putString("ota_url", cfg.otaUrl);
  }

  void resetWiFi() {
    cfg.wifiSsid = "";
    cfg.wifiPass = "";
    prefs_.putString("wifi_ssid", "");
    prefs_.putString("wifi_pass", "");
  }

  void factoryReset() {
    prefs_.clear();
    load();
  }

  bool hasWiFiConfig() const {
    return cfg.wifiSsid.length() > 0;
  }

private:
  Preferences prefs_;
};
