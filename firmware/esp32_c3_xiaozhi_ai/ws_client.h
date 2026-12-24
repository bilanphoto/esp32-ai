#pragma once

#include <Arduino.h>
#include <WebSocketsClient.h>
#include <ArduinoJson.h>
#include <functional>

#include "board_config.h"
#include "config_manager.h"

// ============================================================================
// Lightweight WebSocket Client (ESP32-C3 <-> Python Gemini Bridge Server)
// ============================================================================
class BridgeWSClient {
public:
  std::function<void(const uint8_t* data, size_t len)> onAudioReceived;
  std::function<void(AiState newState, const String& text)> onStateReceived;
  std::function<void()> onInterruptedReceived;
  std::function<void(bool connected)> onConnectionChanged;
  std::function<void(JsonObject out)> onStatusRequested;
  std::function<uint8_t(int volume)> onSetVolumeRequested;
  std::function<String(const String& fx)> onSetVoiceFxRequested;
  std::function<void(const String& action, JsonObject req, JsonObject resp)> onAlarmRpcRequested;

  void begin(const AppConfig& cfg) {
    cfg_ = &cfg;
    ws_.disconnect();
    connected_ = false;
    sessionReady_ = false;

    if (cfg.bridgeHost.length() == 0) {
      Serial.println("[WS] Bridge host is empty.");
      return;
    }

    // ตัด prefix http:// https:// ws:// wss:// และ / ท้ายโดเมนออกอัตโนมัติเผื่อผู้ใช้ก๊อป URL มาวาง
    String host = cfg.bridgeHost;
    bool useSsl = (cfg.bridgePort == 443);
    if (host.startsWith("wss://"))       { host = host.substring(6); useSsl = true; }
    else if (host.startsWith("https://")){ host = host.substring(8); useSsl = true; }
    else if (host.startsWith("ws://"))   { host = host.substring(5); }
    else if (host.startsWith("http://")) { host = host.substring(7); }
    int slashIdx = host.indexOf('/');
    if (slashIdx > 0) host = host.substring(0, slashIdx);

    uint16_t port = useSsl ? 443 : cfg.bridgePort;

    if (useSsl) {
      Serial.printf("[WS] Connecting (SSL/WSS) to wss://%s:%u%s\n",
                    host.c_str(), port, cfg.bridgePath.c_str());
      ws_.beginSSL(host, port, cfg.bridgePath);
    } else {
      Serial.printf("[WS] Connecting (WS) to ws://%s:%u%s\n",
                    host.c_str(), port, cfg.bridgePath.c_str());
      ws_.begin(host, port, cfg.bridgePath);
    }
    ws_.onEvent([this](WStype_t type, uint8_t* payload, size_t length) {
      handleEvent(type, payload, length);
    });
    ws_.setReconnectInterval(5000);
    ws_.enableHeartbeat(20000, 6000, 3);
  }

  void reconnect(const AppConfig& cfg) {
    begin(cfg);
  }

  void loop() {
    ws_.loop();
  }

  bool isConnected() const { return connected_; }
  bool isSessionReady() const { return connected_ && sessionReady_; }

  // ส่งเฟรมเสียง 16kHz 16-bit PCM แบบ Binary (Latency ต่ำมาก)
  void sendAudioFrame(const int16_t* samples, size_t sampleCount) {
    if (!connected_ || !sessionReady_) return;
    ws_.sendBIN(reinterpret_cast<const uint8_t*>(samples), sampleCount * sizeof(int16_t));
  }

  // แจ้งเซิร์ฟเวอร์ว่าผู้ใช้พูดสวน (Barge-In) ให้ตัดเสียง AI ทันที
  void sendInterrupt() {
    if (!connected_) return;
    ws_.sendTXT("{\"type\":\"interrupt\"}");
  }

  // แจ้งเซิร์ฟเวอร์ว่าผู้ใช้พูดจบประโยคแล้ว ให้ Gemini ตอบทันที
  void sendSpeechEnd() {
    if (!connected_ || !sessionReady_) return;
    ws_.sendTXT("{\"type\":\"speech_end\"}");
  }

  // แจ้งเซิร์ฟเวอร์เมื่อถึงเวลาปลุก เพื่อเด้งเตือนบนหน้าจอ Bilan AI ด้วย
  void sendAlarmTriggered(const String& label, const String& timeStr) {
    if (!connected_) return;
    JsonDocument doc;
    doc["type"]  = "alarm_triggered";
    doc["label"] = label;
    doc["time"]  = timeStr;
    String out;
    serializeJson(doc, out);
    ws_.sendTXT(out);
  }

  // ส่งข้อความทดสอบให้ Gemini ตอบเป็นเสียงกลับมาทันที (ทดสอบได้จากหน้าเว็บ)
  bool sendTextPrompt(const String& text) {
    if (!connected_ || !sessionReady_ || text.length() == 0) return false;
    JsonDocument doc;
    doc["type"] = "text_prompt";
    doc["text"] = text;
    String json;
    serializeJson(doc, json);
    ws_.sendTXT(json);
    return true;
  }

  // ส่งค่าตั้งค่า Gemini (API Key, Model, Voice, System Prompt) ให้ Bridge Server
  void sendSessionConfig() {
    if (!connected_ || !cfg_) return;
    JsonDocument doc;
    doc["type"]          = "config";
    doc["api_key"]       = cfg_->geminiApiKey;
    doc["model"]         = cfg_->geminiModel;
    doc["voice"]         = cfg_->geminiVoice;
    doc["voice_fx"]      = cfg_->voiceEffect;
    doc["system_prompt"] = cfg_->systemPrompt;
    doc["sample_rate"]   = AUDIO_SAMPLE_RATE;

    String json;
    serializeJson(doc, json);
    ws_.sendTXT(json);
    Serial.println("[WS] Sent session config to Bridge Server.");
  }

private:
  WebSocketsClient ws_;
  const AppConfig* cfg_ = nullptr;
  bool connected_ = false;
  bool sessionReady_ = false;

  void handleEvent(WStype_t type, uint8_t* payload, size_t length) {
    switch (type) {
      case WStype_CONNECTED:
        connected_ = true;
        sessionReady_ = false;
        Serial.println("[WS] Connected to Bridge Server!");
        if (onConnectionChanged) onConnectionChanged(true);
        sendSessionConfig();
        break;

      case WStype_DISCONNECTED:
        connected_ = false;
        sessionReady_ = false;
        Serial.println("[WS] Disconnected from Bridge Server.");
        if (onConnectionChanged) onConnectionChanged(false);
        break;

      case WStype_BIN:
        if (onAudioReceived && length > 0) {
          onAudioReceived(payload, length);
        }
        break;

      case WStype_TEXT:
        handleJsonMessage(payload, length);
        break;

      case WStype_ERROR:
        Serial.println("[WS] WebSocket error.");
        break;

      default:
        break;
    }
  }

  void handleJsonMessage(uint8_t* payload, size_t length) {
    JsonDocument doc;
    if (deserializeJson(doc, payload, length)) return;

    const char* msgType = doc["type"] | "";
    if (strcmp(msgType, "ready") == 0) {
      sessionReady_ = true;
      Serial.println("[WS] Gemini Live session READY!");
      if (onStateReceived) onStateReceived(AiState::IDLE, "Gemini Ready");
    } else if (strcmp(msgType, "state") == 0) {
      const char* st = doc["state"] | "idle";
      String text = doc["text"] | "";
      AiState parsed = AiState::IDLE;
      if (strcmp(st, "listening") == 0)     parsed = AiState::LISTENING;
      else if (strcmp(st, "thinking") == 0) parsed = AiState::THINKING;
      else if (strcmp(st, "speaking") == 0) parsed = AiState::SPEAKING;
      else if (strcmp(st, "error") == 0)    parsed = AiState::ERROR_STATE;
      if (onStateReceived) onStateReceived(parsed, text);
    } else if (strcmp(msgType, "interrupted") == 0) {
      if (onInterruptedReceived) onInterruptedReceived();
    } else if (strcmp(msgType, "get_status") == 0) {
      String reqId = doc["req_id"] | "";
      JsonDocument resp;
      resp["type"] = "status_report";
      resp["req_id"] = reqId;
      JsonObject data = resp["data"].to<JsonObject>();
      if (onStatusRequested) onStatusRequested(data);
      String out;
      serializeJson(resp, out);
      ws_.sendTXT(out);
    } else if (strcmp(msgType, "set_volume") == 0) {
      String reqId = doc["req_id"] | "";
      int vol = doc["volume"] | 75;
      uint8_t applied = onSetVolumeRequested ? onSetVolumeRequested(vol) : (uint8_t)constrain(vol, 0, 100);
      JsonDocument resp;
      resp["type"] = "status_report";
      resp["req_id"] = reqId;
      JsonObject data = resp["data"].to<JsonObject>();
      data["ok"] = true;
      data["speaker_volume"] = applied;
      String out;
      serializeJson(resp, out);
      ws_.sendTXT(out);
    } else if (strcmp(msgType, "set_voice_fx") == 0) {
      String reqId = doc["req_id"] | "";
      String fx = doc["voice_fx"] | "normal";
      String applied = onSetVoiceFxRequested ? onSetVoiceFxRequested(fx) : fx;
      JsonDocument resp;
      resp["type"] = "status_report";
      resp["req_id"] = reqId;
      JsonObject data = resp["data"].to<JsonObject>();
      data["ok"] = true;
      data["voice_fx"] = applied;
      String out;
      serializeJson(resp, out);
      ws_.sendTXT(out);
    } else if (strcmp(msgType, "alarm_set") == 0 ||
               strcmp(msgType, "timer_set") == 0 ||
               strcmp(msgType, "alarm_list") == 0 ||
               strcmp(msgType, "alarm_delete") == 0 ||
               strcmp(msgType, "alarm_stop") == 0) {
      String reqId = doc["req_id"] | "";
      JsonDocument resp;
      resp["type"] = "status_report";
      resp["req_id"] = reqId;
      JsonObject data = resp["data"].to<JsonObject>();
      if (onAlarmRpcRequested) {
        onAlarmRpcRequested(String(msgType), doc.as<JsonObject>(), data);
      } else {
        data["error"] = "Alarm handler unavailable";
      }
      String out;
      serializeJson(resp, out);
      ws_.sendTXT(out);
    } else if (strcmp(msgType, "error") == 0) {
      String msg = doc["message"] | "Bridge Error";
      Serial.printf("[WS] Server error: %s\n", msg.c_str());
      if (onStateReceived) onStateReceived(AiState::ERROR_STATE, msg);
    }
  }
};
