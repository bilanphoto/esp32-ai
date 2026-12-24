/*
 * ============================================================================
 * Xiaozhi Gemini AI — ESP32-C3 0.96" OLED Firmware (Arduino IDE)
 * ============================================================================
 * Features:
 *   - Hardware: ESP32-C3 + 0.96" SSD1306 OLED + ES8311 Codec + NS4150B Amp
 *   - Hands-Free Full-Duplex Voice & Instant Barge-In (พูดสวนได้ทันที ไม่ต้องกดปุ่ม)
 *   - WiFi Manager (Captive Portal AP Mode: Xiaozhi-AI-XXXX -> 192.168.4.1)
 *   - Xiaozhi-Style Board Settings Web UI (http://xiaozhi-ai.local or Board IP)
 *   - Web OTA (.bin upload) + HTTP URL OTA Update
 *   - Connects to Python Gemini Multimodal Live API Bridge Server
 *
 * Arduino IDE Board Settings:
 *   - Board: ESP32C3 Dev Module
 *   - USB CDC On Boot: Enabled
 *   - Partition Scheme: Default 4MB with spiffs (หรือ Minimal SPIFFS / 16MB with OTA)
 *   - Flash Mode: DIO
 * ============================================================================
 */

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>

#include "board_config.h"
#include "config_manager.h"
#include "es8311_driver.h"
#include "system_monitor.h"
#include "alarm_manager.h"
#include "oled_ui.h"
#include "web_portal.h"
#include "ws_client.h"

// ============================================================================
// Global Modules
// ============================================================================
ConfigManager  cfgMgr;
ES8311Audio    audio;
SystemMonitor  sysMon;
AlarmManager   alarmMgr;
OledUI         oled;
WebPortal      portal(cfgMgr, audio, oled, alarmMgr);
BridgeWSClient bridge;

// Runtime State
volatile AiState currentState = AiState::BOOTING;
volatile uint16_t latestMicRms = 0;
bool isMuted = false;
unsigned long lastSpeechMs = 0;
unsigned long lastAiAudioMs = 0;
unsigned long lastWifiCheckMs = 0;
bool speechTurnActive = false;
uint8_t bargeInHitCount = 0;

// Button handling (กดสั้น = Mute/Unmute, กดค้าง 5 วิ = เปิด WiFi Config AP)
unsigned long btnPressStartMs = 0;
bool btnWasPressed = false;
bool btnLongTriggered = false;

// ============================================================================
// FreeRTOS Speaker Output Task (เล่นเสียงจาก RingBuffer ออก I2S ตลอดเวลา)
// ============================================================================
void speakerOutputTask(void* param) {
  (void)param;
  for (;;) {
    audio.writeSpeakerFrame();
    vTaskDelay(1);  // คืน CPU ให้ระบบ WiFi / WebSocket บน single-core C3
  }
}

// ============================================================================
// Helper: Update State & OLED
// ============================================================================
void setAppState(AiState st, const String& subtitle = "") {
  currentState = st;
  oled.setState(st, subtitle);
}

// ============================================================================
// Handle Physical BOOT Button (Optional: Short = Mute, Hold 5s = WiFi Portal)
// ============================================================================
void handleBootButton() {
  if (PIN_BOOT_BUTTON < 0) return;
  bool pressed = (digitalRead(PIN_BOOT_BUTTON) == LOW);
  unsigned long now = millis();

  if (pressed && !btnWasPressed) {
    btnWasPressed = true;
    btnLongTriggered = false;
    btnPressStartMs = now;
  } else if (pressed && btnWasPressed && !btnLongTriggered) {
    if (now - btnPressStartMs >= 5000) {
      btnLongTriggered = true;
      Serial.println("[BTN] Held 5s -> Entering WiFi Config AP Mode!");
      audio.flushSpeaker();
      portal.startConfigAP();
      currentState = AiState::WIFI_CONFIG;
    }
  } else if (!pressed && btnWasPressed) {
    if (!btnLongTriggered && (now - btnPressStartMs > 60)) {
      // ถ้านาฬิกาปลุกกำลังดังอยู่ กดสั้น = ปิดเสียงปลุกทันที!
      if (alarmMgr.isRinging()) {
        alarmMgr.stopRinging();
        audio.flushSpeaker();
        setAppState(AiState::IDLE);
        Serial.println("[BTN] Alarm stopped by user");
      } else {
        // กดสั้นสลับ Mute / Unmute ไมโครโฟน
        isMuted = !isMuted;
        if (isMuted) {
          audio.flushSpeaker();
          setAppState(AiState::MUTED, "Mic Muted");
          Serial.println("[BTN] Muted");
        } else {
          setAppState(AiState::IDLE, WiFi.localIP().toString());
          Serial.println("[BTN] Unmuted");
        }
      }
    }
    btnWasPressed = false;
  }
}

// ============================================================================
// Hands-Free Mic Capture + Adaptive Barge-In (พูดสวนได้ทันที!)
// ============================================================================
void processHandsFreeAudio() {
  if (currentState == AiState::OTA_UPDATING || alarmMgr.isRinging()) return;

  static int16_t micFrame[AUDIO_FRAME_SAMPLES];
  size_t got = audio.readMicFrame(micFrame, AUDIO_FRAME_SAMPLES);
  if (got == 0) return;

  uint16_t rms = ES8311Audio::computeRMS(micFrame, got);
  latestMicRms = rms;
  oled.setAudioLevel(rms);

  if (portal.isApMode() || !bridge.isSessionReady() || isMuted || !cfgMgr.cfg.handsFreeEnabled) {
    return;
  }
  unsigned long now = millis();

  bool aiCurrentlySpeaking = (currentState == AiState::SPEAKING) ||
                             (audio.speakerBuffer.available() > AUDIO_FRAME_BYTES) ||
                             (now - lastAiAudioMs < 1200);

  if (aiCurrentlySpeaking) {
    // โหมดกำลังพูด: ใช้เกณฑ์ Barge-In ที่สูงกว่าเสียงสะท้อนลำโพง
    // หากเสียงดังเกิน bargeInThreshold ต่อเนื่อง 8 เฟรม (160ms) -> ถือว่าผู้ใช้ "พูดสวน"!
    if (rms >= cfgMgr.cfg.bargeInThreshold) {
      bargeInHitCount++;
      if (bargeInHitCount >= 8) {
        Serial.printf("[Audio] BARGE-IN detected! (RMS=%u) Interrupting AI...\n", rms);
        audio.flushSpeaker();       // ตัดเสียงลำโพงทันทีใน < 20ms
        bridge.sendInterrupt();     // แจ้ง Bridge/Gemini หยุดตอบรอบเดิม
        bargeInHitCount = 0;
        lastSpeechMs = now;
        setAppState(AiState::LISTENING, "Barge-In!");
        bridge.sendAudioFrame(micFrame, got);
      }
    } else {
      bargeInHitCount = 0;
    }
    return;
  }

  // โหมดปกติ (IDLE / LISTENING / THINKING):
  // - ขณะพูด + เว้นวรรคสั้น (< 400ms): ส่งเสียงจริงต่อเนื่อง
  // - หลังหยุดพูด 400..1050ms: ส่ง silence ดิจิทัลสะอาดๆ เพื่อให้ Gemini VAD ปิดเทิร์น
  // - เมื่อครบ 750ms: ส่ง speech_end (audioStreamEnd) ยืนยันให้ Gemini ตอบทันทีไม่ค้างรอ!
  if (rms >= cfgMgr.cfg.vadThreshold) {
    lastSpeechMs = now;
    speechTurnActive = true;
    if (currentState != AiState::LISTENING) {
      setAppState(AiState::LISTENING);
    }
  }

  unsigned long sinceSpeech = now - lastSpeechMs;
  if (speechTurnActive) {
    if (sinceSpeech < 400) {
      bridge.sendAudioFrame(micFrame, got);
    } else if (sinceSpeech < 1050) {
      static int16_t silenceFrame[AUDIO_FRAME_SAMPLES] = {0};
      bridge.sendAudioFrame(silenceFrame, AUDIO_FRAME_SAMPLES);
      if (sinceSpeech >= 750) {
        speechTurnActive = false;
        bridge.sendSpeechEnd();
        setAppState(AiState::THINKING);
      }
    } else {
      speechTurnActive = false;
      bridge.sendSpeechEnd();
      setAppState(AiState::THINKING);
    }
  }
}

// ============================================================================
// Setup
// ============================================================================
void setup() {
  Serial.begin(115200);
  delay(300);
  Serial.println("\n=== Xiaozhi Gemini AI (ESP32-C3) v" FW_VERSION " ===");

  if (PIN_BOOT_BUTTON >= 0) pinMode(PIN_BOOT_BUTTON, INPUT_PULLUP);
  if (PIN_STATUS_LED >= 0) {
    pinMode(PIN_STATUS_LED, OUTPUT);
    digitalWrite(PIN_STATUS_LED, LOW);
  }

  // 1. Load NVS Config, System Monitor & Alarm Manager
  cfgMgr.begin();
  sysMon.begin();
  alarmMgr.begin();

  // 2. Init Shared I2C Bus (SSD1306 OLED + ES8311 Codec) & Scan Devices
  Wire.begin(PIN_I2C_SDA, PIN_I2C_SCL, 400000);
  portal.i2cSummary = ES8311Audio::scanI2CDevices();
  Serial.printf("[I2C] Detected devices (SDA=%d, SCL=%d): %s\n",
                PIN_I2C_SDA, PIN_I2C_SCL, portal.i2cSummary.c_str());

  // 3. Init OLED UI
  oled.begin();
  delay(600);

  // 4. Init ES8311 Audio Codec + Full-Duplex I2S
  audio.begin(cfgMgr.cfg.speakerVolume, cfgMgr.cfg.micGain);

  // 5. Start Speaker Output Task (Priority 1 เท่ากับ loopTask เพื่อไม่แย่ง CPU ตอน WiFi/TLS Handshake)
  xTaskCreate(speakerOutputTask, "spk_task", 2560, nullptr, 1, nullptr);

  // 6. Wire WebPortal Callbacks
  portal.isBridgeConnectedFn = []() { return bridge.isSessionReady(); };
  portal.getLiveRmsFn = []() { return (uint16_t)latestMicRms; };
  portal.fillSystemStatusFn = [](JsonObject obj) {
    SystemStatus st = sysMon.readStatus(cfgMgr.cfg, audio.isCodecPresent(), portal.i2cSummary);
    SystemMonitor::fillJson(obj, st);
  };
  portal.onTestPromptFn = [](const String& txt) {
    if (!bridge.isSessionReady()) return false;
    setAppState(AiState::THINKING, "Thinking...");
    return bridge.sendTextPrompt(txt);
  };
  portal.onConfigUpdated = []() {
    if (!portal.isApMode() && WiFi.status() == WL_CONNECTED) {
      bridge.reconnect(cfgMgr.cfg);
    }
  };

  // 7. Wire Bridge WebSocket Callbacks
  bridge.onAudioReceived = [](const uint8_t* data, size_t len) {
    if (isMuted) return;
    lastAiAudioMs = millis();
    audio.speakerBuffer.write(data, len);
    if (currentState != AiState::SPEAKING) {
      setAppState(AiState::SPEAKING, "AI Speaking");
    }
  };

  bridge.onInterruptedReceived = []() {
    audio.flushSpeaker();
    setAppState(AiState::LISTENING, "Listening...");
  };

  bridge.onStateReceived = [](AiState st, const String& text) {
    if (isMuted && st != AiState::ERROR_STATE) return;
    setAppState(st, text.length() > 0 ? text : WiFi.localIP().toString());
  };

  bridge.onConnectionChanged = [](bool connected) {
    if (PIN_STATUS_LED >= 0) digitalWrite(PIN_STATUS_LED, connected ? HIGH : LOW);
    if (!connected && !portal.isApMode()) {
      setAppState(AiState::CONNECTING, WiFi.localIP().toString());
    }
  };

  bridge.onStatusRequested = [](JsonObject out) {
    SystemStatus st = sysMon.readStatus(cfgMgr.cfg, audio.isCodecPresent(), portal.i2cSummary);
    SystemMonitor::fillJson(out, st);
  };

  bridge.onSetVolumeRequested = [](int volume) -> uint8_t {
    uint8_t v = (uint8_t)constrain(volume, 0, 100);
    cfgMgr.cfg.speakerVolume = v;
    cfgMgr.save();
    audio.setSpeakerVolume(v);
    Serial.printf("[AI Tool] Speaker volume set to %u%%\n", v);
    return v;
  };

  bridge.onSetVoiceFxRequested = [](const String& fx) -> String {
    String clean = fx;
    if (clean != "normal" && clean != "child" && clean != "robot" && clean != "cute_robot") {
      clean = "normal";
    }
    cfgMgr.cfg.voiceEffect = clean;
    cfgMgr.save();
    Serial.printf("[AI Tool] Voice FX set to %s\n", clean.c_str());
    return clean;
  };

  bridge.onAlarmRpcRequested = [](const String& action, JsonObject req, JsonObject resp) {
    if (action == "alarm_set") {
      int h = req["hour"] | 7;
      int m = req["minute"] | 0;
      String lbl = req["label"] | "นาฬิกาปลุก";
      bool rep = req["repeat_daily"] | false;
      int id = alarmMgr.addAlarm((uint8_t)h, (uint8_t)m, lbl, rep);
      resp["ok"] = (id >= 0);
      resp["id"] = id;
      char hm[8];
      snprintf(hm, sizeof(hm), "%02d:%02d", h % 24, m % 60);
      resp["time"] = hm;
      resp["label"] = lbl;
      resp["repeat_daily"] = rep;
    } else if (action == "timer_set") {
      uint32_t sec = req["seconds"] | 60;
      String lbl = req["label"] | "ครบเวลาแล้ว";
      alarmMgr.setTimer(sec, lbl);
      resp["ok"] = true;
      resp["seconds"] = sec;
      resp["label"] = lbl;
    } else if (action == "alarm_list") {
      alarmMgr.fillJson(resp);
    } else if (action == "alarm_delete") {
      bool all = req["cancel_all"] | false;
      if (all) {
        alarmMgr.clearAllAlarms();
        resp["ok"] = true;
        resp["cleared_all"] = true;
      } else {
        int id = req["id"] | -1;
        resp["ok"] = alarmMgr.deleteAlarm(id);
        resp["id"] = id;
      }
    } else if (action == "alarm_stop") {
      alarmMgr.stopRinging();
      audio.flushSpeaker();
      setAppState(AiState::IDLE);
      resp["ok"] = true;
    }
  };

  // 8. Connect WiFi or launch Captive Portal AP
  WiFi.setAutoReconnect(true);
  if (portal.beginWiFiOrAP()) {
    alarmMgr.syncNTP();
    setAppState(AiState::CONNECTING, WiFi.localIP().toString());
    bridge.begin(cfgMgr.cfg);
  }
}

// ============================================================================
// Main Loop
// ============================================================================
void loop() {
  handleBootButton();
  portal.loop();

  // ตรวจสอบนาฬิกาปลุก & จับเวลาถอยหลัง (ทำงานได้แม้ WiFi หลุด!)
  bool shouldChime = false;
  if (alarmMgr.tick(shouldChime)) {
    audio.flushSpeaker();
    setAppState(AiState::ALARM_RINGING, alarmMgr.getCurrentHMString());
    bridge.sendAlarmTriggered(alarmMgr.getRingingLabel(), alarmMgr.getCurrentHMString());
  }
  if (shouldChime) {
    audio.playAlarmMelody();
  }
  if (currentState == AiState::ALARM_RINGING && !alarmMgr.isRinging()) {
    setAppState(AiState::IDLE);
  }

  if (!portal.isApMode()) {
    if (WiFi.status() == WL_CONNECTED) {
      alarmMgr.syncNTP();
      bridge.loop();
      processHandsFreeAudio();

      // หาก AI พูดจบแล้วและไม่มีเสียงค้างในบัฟเฟอร์ (เผื่อ Cloud jitter 1.5 วิ) กลับสู่สถานะ IDLE
      if (currentState == AiState::SPEAKING &&
          audio.speakerBuffer.available() == 0 &&
          millis() - lastAiAudioMs > 1500) {
        setAppState(AiState::IDLE, WiFi.localIP().toString());
      }
    } else {
      // ถ้า WiFi หลุดชั่วคราว อย่าให้ WebSocket/TLS พยายามต่อซ้ำจนค้าง — ค่อยๆ reconnect ทุก 10 วิ
      if (currentState != AiState::CONNECTING) {
        setAppState(AiState::CONNECTING);
      }
      if (millis() - lastWifiCheckMs > 10000) {
        lastWifiCheckMs = millis();
        Serial.printf("[WiFi] Lost connection (heap=%u), reconnecting...\n", ESP.getFreeHeap());
        WiFi.reconnect();
      }
    }
  }

  oled.tick();
  delay(1);
}
