#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <WiFi.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include "board_config.h"

// ============================================================================
// Full-Screen Robot Face 0.96" SSD1306 OLED UI (128x64)
// ไม่มีข้อความรกหน้าจอในโหมดปกติ — แสดงหน้าตาโรบอทขนาดใหญ่เต็มพื้นที่
// ============================================================================
class OledUI {
public:
  OledUI() : display_(OLED_WIDTH, OLED_HEIGHT, &Wire, -1) {}

  bool begin() {
    ready_ = display_.begin(SSD1306_SWITCHCAPVCC, OLED_I2C_ADDR);
    if (!ready_) {
      Serial.println("[OLED] SSD1306 not found at 0x3C!");
      return false;
    }
    display_.clearDisplay();
    display_.setTextColor(SSD1306_WHITE);
    display_.setTextWrap(false);
    drawBootSplash();
    return true;
  }

  void setState(AiState state, const String& subtitle = "") {
    state_ = state;
    if (subtitle.length() > 0) {
      subtitle_ = subtitle;
    }
  }

  void setSubtitle(const String& text) {
    subtitle_ = text;
  }

  void setAudioLevel(uint16_t rms) {
    audioRms_ = rms;
  }

  void setOtaProgress(uint8_t percent, const String& label = "OTA Updating...") {
    state_ = AiState::OTA_UPDATING;
    otaPercent_ = percent;
    subtitle_ = label;
    renderNow();
  }

  void setApInfo(const String& apSsid, const String& apIp) {
    apSsid_ = apSsid;
    apIp_ = apIp;
    state_ = AiState::WIFI_CONFIG;
  }

  // เรียกใน loop() ประมาณทุก 55ms เพื่อแอนิเมชันลื่นๆ
  void tick() {
    if (!ready_) return;
    unsigned long now = millis();
    if (now - lastFrameMs_ < 55) return;
    lastFrameMs_ = now;
    frameCount_++;
    renderNow();
  }

  void renderNow() {
    if (!ready_) return;
    display_.clearDisplay();

    switch (state_) {
      case AiState::WIFI_CONFIG:
        drawWifiConfigScreen();
        break;
      case AiState::OTA_UPDATING:
        drawOtaScreen();
        break;
      case AiState::ALARM_RINGING:
        drawAlarmScreen();
        break;
      case AiState::ERROR_STATE:
        drawErrorScreen();
        break;
      default:
        drawFullScreenRobotFace();
        break;
    }

    display_.display();
  }

private:
  Adafruit_SSD1306 display_;
  bool ready_ = false;
  AiState state_ = AiState::BOOTING;
  String subtitle_ = "";
  String apSsid_ = "bilan_ai";
  String apIp_ = "192.168.4.1";
  uint16_t audioRms_ = 0;
  uint8_t otaPercent_ = 0;
  unsigned long lastFrameMs_ = 0;
  uint32_t frameCount_ = 0;

  void drawBootSplash() {
    display_.clearDisplay();
    // ตาโรบอทเปิดตื่นตอนบูต
    display_.fillRoundRect(16, 12, 38, 40, 10, SSD1306_WHITE);
    display_.fillRoundRect(74, 12, 38, 40, 10, SSD1306_WHITE);
    display_.display();
  }

  void drawFullScreenRobotFace() {
    // กลางตาซ้าย-ขวา ขยายใหญ่เต็มพื้นที่ 128x64
    const int leftX  = 34;
    const int rightX = 94;
    const int eyeY   = 28;

    if (state_ == AiState::MUTED) {
      // โหมดปิดไมค์: ตาหลับโค้งหนา + สัญลักษณ์ z เล็กๆ
      display_.fillRoundRect(leftX - 18, eyeY - 2, 36, 6, 3, SSD1306_WHITE);
      display_.fillRoundRect(rightX - 18, eyeY - 2, 36, 6, 3, SSD1306_WHITE);
      // ปากเล็กๆ นิ่งๆ
      display_.fillRoundRect(56, 50, 16, 4, 2, SSD1306_WHITE);
      return;
    }

    if (state_ == AiState::CONNECTING || state_ == AiState::BOOTING) {
      // กำลังเชื่อมต่อ: ตาใหญ่เหลือบซ้าย-ขวารอเชื่อม
      int lookX = 0;
      uint32_t phase = (frameCount_ / 8) % 4;
      if (phase == 1) lookX = -7;
      else if (phase == 3) lookX = 7;

      display_.fillRoundRect(leftX - 18 + lookX, eyeY - 16, 36, 32, 9, SSD1306_WHITE);
      display_.fillRoundRect(rightX - 18 + lookX, eyeY - 16, 36, 32, 9, SSD1306_WHITE);
      // จุดโหลดเล็กๆ 3 จุดด้านล่าง (ไม่มีตัวหนังสือ)
      for (int i = 0; i < 3; ++i) {
        int r = ((frameCount_ / 4) % 3 == (uint32_t)i) ? 3 : 1;
        display_.fillCircle(52 + i * 12, 57, r, SSD1306_WHITE);
      }
      return;
    }

    if (state_ == AiState::LISTENING) {
      // โหมดกำลังฟัง: ตาโตตั้งใจฟัง + แถบคลื่นเสียงเต้นตามความดังไมค์เต็มด้านล่าง
      int pulse = constrain(map(audioRms_, 200, 3500, 0, 5), 0, 5);
      int w = 36 + pulse;
      int h = 38 + pulse;
      display_.fillRoundRect(leftX - w / 2, 24 - h / 2, w, h, 10, SSD1306_WHITE);
      display_.fillRoundRect(rightX - w / 2, 24 - h / 2, w, h, 10, SSD1306_WHITE);

      // แววตาด้านใน
      display_.fillCircle(leftX + 5, 19, 4, SSD1306_BLACK);
      display_.fillCircle(rightX + 5, 19, 4, SSD1306_BLACK);

      // คลื่นเสียงด้านล่าง 5 แท่ง
      int baseH = constrain(map(audioRms_, 150, 3000, 3, 14), 3, 14);
      const int offsets[5] = { -2, 1, 3, 1, -2 };
      for (int i = 0; i < 5; ++i) {
        int bh = constrain(baseH + offsets[i] + ((frameCount_ + i) % 3), 3, 15);
        int bx = 39 + i * 11;
        display_.fillRoundRect(bx, 63 - bh, 7, bh, 2, SSD1306_WHITE);
      }
      return;
    }

    if (state_ == AiState::THINKING) {
      // กำลังคิด (สั้นมากในโหมดตอบไว): ตาหรี่ขยับขึ้นลงเล็กน้อย
      int shiftX = ((frameCount_ / 3) % 2 == 0) ? -4 : 4;
      display_.fillRoundRect(leftX - 18 + shiftX, eyeY - 12, 36, 24, 8, SSD1306_WHITE);
      display_.fillRoundRect(rightX - 18 + shiftX, eyeY - 12, 36, 24, 8, SSD1306_WHITE);
      return;
    }

    if (state_ == AiState::SPEAKING) {
      // โหมดกำลังพูด: ตายิ้มโค้งใหญ่หนา (^ ^) + ปากโรบอทขยับจังหวะพูด
      // วาดโค้งตาหนาด้วยการซ้อนวงกลมแล้วตัดครึ่งล่าง
      for (int r = 16; r <= 20; ++r) {
        display_.drawCircle(leftX, 30, r, SSD1306_WHITE);
        display_.drawCircle(rightX, 30, r, SSD1306_WHITE);
      }
      display_.fillRect(leftX - 22, 30, 44, 24, SSD1306_BLACK);
      display_.fillRect(rightX - 22, 30, 44, 24, SSD1306_BLACK);

      // ปากโรบอทขยับใหญ่ชัดด้านล่าง
      const int mouthHeights[6] = { 4, 10, 16, 12, 6, 14 };
      int mh = mouthHeights[frameCount_ % 6];
      int mw = 28 + (mh / 2);
      display_.fillRoundRect((OLED_WIDTH - mw) / 2, 52 - mh / 2, mw, mh, 4, SSD1306_WHITE);
      return;
    }

    // โหมด IDLE (ปกติ): ตาโรบอทขนาดใหญ่เต็มจอ + กะพริบตา + เหลือบมองซ้าย-ขวาเป็นธรรมชาติ
    bool blinking = (frameCount_ % 65) < 3;
    int lookX = 0;
    int lookY = 0;
    uint32_t moodCycle = (frameCount_ / 45) % 5;
    if (moodCycle == 1)      lookX = -6;
    else if (moodCycle == 3) lookX = 6;
    else if (moodCycle == 4) lookY = -3;

    if (blinking) {
      display_.fillRoundRect(leftX - 19 + lookX, eyeY - 2, 38, 6, 3, SSD1306_WHITE);
      display_.fillRoundRect(rightX - 19 + lookX, eyeY - 2, 38, 6, 3, SSD1306_WHITE);
    } else {
      display_.fillRoundRect(leftX - 19 + lookX, eyeY - 19 + lookY, 38, 38, 10, SSD1306_WHITE);
      display_.fillRoundRect(rightX - 19 + lookX, eyeY - 19 + lookY, 38, 38, 10, SSD1306_WHITE);
      // ประกายตาเล็กๆ ให้ดูมีชีวิต
      display_.fillCircle(leftX + 7 + lookX, eyeY - 8 + lookY, 4, SSD1306_BLACK);
      display_.fillCircle(rightX + 7 + lookX, eyeY - 8 + lookY, 4, SSD1306_BLACK);
    }
  }

  void drawWifiConfigScreen() {
    display_.setTextSize(1);
    display_.setCursor(0, 4);
    display_.print("WiFi Setup (AP)");
    display_.drawFastHLine(0, 15, OLED_WIDTH, SSD1306_WHITE);
    display_.setCursor(0, 22);
    display_.print("SSID: ");
    display_.print(apSsid_);
    display_.setCursor(0, 38);
    display_.print("Open: http://");
    display_.setCursor(0, 50);
    display_.print(apIp_);
  }

  void drawOtaScreen() {
    display_.setTextSize(1);
    display_.setCursor(28, 4);
    display_.print("OTA Update");
    display_.drawFastHLine(0, 15, OLED_WIDTH, SSD1306_WHITE);
    display_.drawRect(8, 28, 112, 14, SSD1306_WHITE);
    int fillW = map(constrain(otaPercent_, 0, 100), 0, 100, 0, 108);
    display_.fillRect(10, 30, fillW, 10, SSD1306_WHITE);
    display_.setCursor(52, 50);
    display_.printf("%u%%", otaPercent_);
  }

  void drawAlarmScreen() {
    // กระพริบและสั่นตามจังหวะปลุก
    int shake = ((frameCount_ % 4) < 2) ? -3 : 3;
    bool invert = ((frameCount_ / 6) % 2) == 1;
    if (invert) {
      display_.fillScreen(SSD1306_WHITE);
      display_.setTextColor(SSD1306_BLACK);
    } else {
      display_.setTextColor(SSD1306_WHITE);
    }

    display_.setTextSize(2);
    display_.setCursor(22 + shake, 8);
    display_.print("ALARM!");

    display_.setTextSize(2);
    String t = subtitle_.length() > 0 ? subtitle_.substring(0, 8) : "WAKE UP";
    int tx = (OLED_WIDTH - (int)t.length() * 12) / 2;
    if (tx < 0) tx = 0;
    display_.setCursor(tx, 32);
    display_.print(t);

    display_.setTextSize(1);
    display_.setCursor(16, 54);
    display_.print("Press BOOT to stop");

    display_.setTextColor(SSD1306_WHITE);
  }

  void drawErrorScreen() {
    // ตา X X สไตล์โรบอทงง เมื่อเกิด Error
    display_.drawLine(20, 14, 48, 42, SSD1306_WHITE);
    display_.drawLine(48, 14, 20, 42, SSD1306_WHITE);
    display_.drawLine(80, 14, 108, 42, SSD1306_WHITE);
    display_.drawLine(108, 14, 80, 42, SSD1306_WHITE);
    display_.setTextSize(1);
    display_.setCursor(4, 54);
    display_.print(subtitle_.substring(0, 20));
  }
};
