#pragma once

#include <Arduino.h>

// ============================================================================
// Firmware Metadata
// ============================================================================
#define FW_VERSION        "1.7.0"
#define DEVICE_NAME       "Bilan-AI-C3"
#define MDNS_HOSTNAME     "bilan-ai"

// ============================================================================
// Board Preset Selection
// เลือก Preset ให้ตรงกับบอร์ด ESP32-C3 0.96" OLED ของคุณ
// หากขาพินต่างจากนี้ สามารถแก้ไขตัวเลข GPIO ด้านล่างได้โดยตรง
// ============================================================================
#define BOARD_XMINI_C3_V1   1   // XMini-C3 ทั่วไป (I2C: SDA=3, SCL=4 | I2S: MCLK=10, BCLK=8, WS=6, DIN=7, DOUT=5, PA=11)
#define BOARD_XMINI_C3_V3   2   // XMini-C3 V3 / ล็อตใหม่บางรุ่น (ตรวจสอบขาจาก schematic หากจอ/เสียงไม่ติด)

#ifndef ACTIVE_BOARD
#define ACTIVE_BOARD BOARD_XMINI_C3_V1
#endif

#if ACTIVE_BOARD == BOARD_XMINI_C3_V1
  // 0.96" SSD1306 OLED & ES8311 Shared I2C Bus
  #define PIN_I2C_SDA         3
  #define PIN_I2C_SCL         4

  // ES8311 I2S Audio Pins (Full-Duplex)
  #define PIN_I2S_MCLK        10
  #define PIN_I2S_BCLK        8
  #define PIN_I2S_WS          6
  #define PIN_I2S_DIN         7   // Mic Data In (ES8311 ASDOUT -> ESP32)
  #define PIN_I2S_DOUT        5   // Speaker Data Out (ESP32 -> ES8311 DSDIN)

  // Speaker Amplifier Enable (NS4150B / 8002B) — ตั้งเป็น -1 ถ้าไม่มีขาควบคุม
  #define PIN_AUDIO_PA        11

  // Buttons & Status LED
  #define PIN_BOOT_BUTTON     9   // ปุ่ม BOOT บนบอร์ด (กดค้าง 5 วิ = รีเซ็ต WiFi / เข้าหน้าตั้งค่า)
  #define PIN_STATUS_LED      2   // LED บนบอร์ด (-1 ถ้าไม่มี)

  // Battery ADC (ถ้าล็อตบอร์ดต่อวงจรแบ่งแรงดันแบตเข้า GPIO 0 หรือ GPIO 1; ตั้ง -1 ถ้าไม่มี)
  #define PIN_BATTERY_ADC     0
  #define BAT_DIVIDER_RATIO   2.0f

#elif ACTIVE_BOARD == BOARD_XMINI_C3_V3
  #define PIN_I2C_SDA         4
  #define PIN_I2C_SCL         5

  #define PIN_I2S_MCLK        0
  #define PIN_I2S_BCLK        8
  #define PIN_I2S_WS          10
  #define PIN_I2S_DIN         6
  #define PIN_I2S_DOUT        7

  #define PIN_AUDIO_PA        11
  #define PIN_BOOT_BUTTON     9
  #define PIN_STATUS_LED      2
  #define PIN_BATTERY_ADC     1
  #define BAT_DIVIDER_RATIO   2.0f
#endif

// ============================================================================
// Peripheral Addresses & Display Geometry
// ============================================================================
#define OLED_I2C_ADDR       0x3C
#define OLED_WIDTH          128
#define OLED_HEIGHT         64

#define ES8311_I2C_ADDR     0x18

// ============================================================================
// Audio Pipeline Constants (16kHz 16-bit Mono Full-Duplex)
// ============================================================================
#define AUDIO_SAMPLE_RATE       16000
#define AUDIO_BITS_PER_SAMPLE   16
#define AUDIO_CHANNELS          1
#define AUDIO_FRAME_MS          20
#define AUDIO_FRAME_SAMPLES     (AUDIO_SAMPLE_RATE * AUDIO_FRAME_MS / 1000)   // 320 samples
#define AUDIO_FRAME_BYTES       (AUDIO_FRAME_SAMPLES * sizeof(int16_t))       // 640 bytes

// Speaker Ring Buffer (24KB = ~0.75 วินาที รองรับ Cloud jitter โดยยังเหลือ RAM ให้ TLS/WSS + WiFi เสถียร)
#define SPK_RING_BUFFER_SIZE    24576

// ============================================================================
// Assistant Runtime States
// ============================================================================
enum class AiState : uint8_t {
  BOOTING = 0,
  WIFI_CONFIG,
  CONNECTING,
  IDLE,
  LISTENING,
  THINKING,
  SPEAKING,
  MUTED,
  ALARM_RINGING,
  OTA_UPDATING,
  ERROR_STATE
};
