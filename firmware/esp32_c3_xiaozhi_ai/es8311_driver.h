#pragma once

#include <Arduino.h>
#include <Wire.h>
#include <esp_idf_version.h>
#include "board_config.h"

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 0, 0)
  #include <driver/i2s_std.h>
  #define USE_I2S_NEW_DRIVER 1
#else
  #include <driver/i2s.h>
  #define USE_I2S_NEW_DRIVER 0
#endif

// ============================================================================
// Lightweight Thread-Safe Speaker Ring Buffer (Supports Instant Flush for Barge-In)
// ============================================================================
class AudioRingBuffer {
public:
  AudioRingBuffer() {
    mux_ = portMUX_INITIALIZER_UNLOCKED;
  }

  size_t write(const uint8_t* data, size_t len) {
    portENTER_CRITICAL(&mux_);
    size_t written = 0;
    while (written < len) {
      size_t nextHead = (head_ + 1) % SPK_RING_BUFFER_SIZE;
      if (nextHead == tail_) {
        // Buffer full — drop oldest byte to keep latency low
        tail_ = (tail_ + 1) % SPK_RING_BUFFER_SIZE;
      }
      buf_[head_] = data[written++];
      head_ = nextHead;
    }
    portEXIT_CRITICAL(&mux_);
    return written;
  }

  size_t read(uint8_t* out, size_t len) {
    portENTER_CRITICAL(&mux_);
    size_t readCount = 0;
    while (readCount < len && tail_ != head_) {
      out[readCount++] = buf_[tail_];
      tail_ = (tail_ + 1) % SPK_RING_BUFFER_SIZE;
    }
    portEXIT_CRITICAL(&mux_);
    return readCount;
  }

  size_t available() {
    portENTER_CRITICAL(&mux_);
    size_t avail = (head_ >= tail_)
      ? (head_ - tail_)
      : (SPK_RING_BUFFER_SIZE - tail_ + head_);
    portEXIT_CRITICAL(&mux_);
    return avail;
  }

  void clear() {
    portENTER_CRITICAL(&mux_);
    head_ = 0;
    tail_ = 0;
    portEXIT_CRITICAL(&mux_);
  }

private:
  uint8_t buf_[SPK_RING_BUFFER_SIZE];
  volatile size_t head_ = 0;
  volatile size_t tail_ = 0;
  portMUX_TYPE mux_;
};

// ============================================================================
// ES8311 Codec + ESP32-C3 Full-Duplex I2S Audio Engine (16kHz, 16-bit, Mono)
// ============================================================================
class ES8311Audio {
public:
  AudioRingBuffer speakerBuffer;

  bool begin(uint8_t volumePercent = 75, uint8_t micGainPercent = 70) {
    if (PIN_AUDIO_PA >= 0) {
      pinMode(PIN_AUDIO_PA, OUTPUT);
      digitalWrite(PIN_AUDIO_PA, LOW);  // ปิดแอมป์ไว้ก่อนเพื่อลดเสียงป๊อป
    }

    if (!initI2S()) {
      Serial.println("[Audio] I2S init failed!");
      return false;
    }

    codecPresent_ = initES8311();
    if (codecPresent_) {
      Serial.println("[Audio] ES8311 codec initialized OK");
      setSpeakerVolume(volumePercent);
      setMicGain(micGainPercent);
    } else {
      Serial.println("[Audio] WARN: ES8311 not detected on I2C (0x18). Check PIN_I2C_SDA/SCL.");
    }

    setAmpEnabled(true);
    return true;
  }

  void setAmpEnabled(bool enabled) {
    if (PIN_AUDIO_PA >= 0) {
      digitalWrite(PIN_AUDIO_PA, enabled ? HIGH : LOW);
    }
  }

  void setSpeakerVolume(uint8_t percent) {
    if (percent > 100) percent = 100;
    speakerVolume_ = percent;
    if (!codecPresent_) return;
    // ES8311 DAC_REG32: 0x00 = mute (-95.5dB), 0xBF = 0dB, 0xE0 = +16.5dB
    uint8_t regVal = (percent == 0) ? 0x00 : (uint8_t)map(percent, 1, 100, 0x60, 0xD0);
    writeReg(0x32, regVal);
  }

  void setMicGain(uint8_t percent) {
    if (percent > 100) percent = 100;
    micGain_ = percent;
    if (!codecPresent_) return;
    // ES8311 ADC_REG17: 0x00 = mute, 0xBF = 0dB, 0xF0 = +24dB
    uint8_t regVal = (percent == 0) ? 0x00 : (uint8_t)map(percent, 1, 100, 0x80, 0xE8);
    writeReg(0x17, regVal);
  }

  // อ่านเสียงจากไมโครโฟน 1 เฟรม (AUDIO_FRAME_SAMPLES = 320 samples = 20ms)
  size_t readMicFrame(int16_t* dstSamples, size_t maxSamples) {
    size_t bytesToRead = maxSamples * sizeof(int16_t);
    size_t bytesRead = 0;

#if USE_I2S_NEW_DRIVER
    if (!rxHandle_) return 0;
    esp_err_t err = i2s_channel_read(rxHandle_, dstSamples, bytesToRead, &bytesRead, pdMS_TO_TICKS(50));
    if (err != ESP_OK) return 0;
#else
    esp_err_t err = i2s_read(I2S_NUM_0, dstSamples, bytesToRead, &bytesRead, pdMS_TO_TICKS(50));
    if (err != ESP_OK) return 0;
#endif
    return bytesRead / sizeof(int16_t);
  }

  // ส่งเสียงออกลำโพง 1 เฟรม (ถ้า RingBuffer ว่างจะส่ง silence 0 เพื่อกันเสียงซ่า)
  void writeSpeakerFrame() {
    int16_t frame[AUDIO_FRAME_SAMPLES];
    size_t got = speakerBuffer.read(reinterpret_cast<uint8_t*>(frame), sizeof(frame));
    if (got < sizeof(frame)) {
      memset(reinterpret_cast<uint8_t*>(frame) + got, 0, sizeof(frame) - got);
    }

    size_t bytesWritten = 0;
#if USE_I2S_NEW_DRIVER
    if (txHandle_) {
      i2s_channel_write(txHandle_, frame, sizeof(frame), &bytesWritten, pdMS_TO_TICKS(50));
    }
#else
    i2s_write(I2S_NUM_0, frame, sizeof(frame), &bytesWritten, pdMS_TO_TICKS(50));
#endif
  }

  // คำนวณความดังเสียง (AC RMS ตัด DC offset ออก เพื่อให้ตอนเงียบค่าเข้าใกล้ 0 จริง)
  static uint16_t computeRMS(const int16_t* samples, size_t count) {
    if (count == 0) return 0;
    int64_t sum = 0;
    for (size_t i = 0; i < count; ++i) {
      sum += samples[i];
    }
    int32_t mean = (int32_t)(sum / (int64_t)count);

    uint64_t sumSq = 0;
    for (size_t i = 0; i < count; ++i) {
      int32_t s = (int32_t)samples[i] - mean;
      sumSq += (uint64_t)(s * s);
    }
    return (uint16_t)sqrt((double)sumSq / (double)count);
  }

  void flushSpeaker() {
    speakerBuffer.clear();
  }

  // เล่นเสียงติ๊ง-ต่อง (C5 -> G5) สำหรับทดสอบลำโพงและ ES8311 จากหน้าเว็บ
  void playTestChime() {
    flushSpeaker();
    const float freqs[2] = { 523.25f, 783.99f };
    const int samplesPerTone = AUDIO_SAMPLE_RATE / 8;  // 125ms ต่อโน้ต
    int16_t chunk[AUDIO_FRAME_SAMPLES];

    for (int t = 0; t < 2; ++t) {
      int produced = 0;
      while (produced < samplesPerTone) {
        int n = min((int)AUDIO_FRAME_SAMPLES, samplesPerTone - produced);
        for (int i = 0; i < n; ++i) {
          int idx = produced + i;
          float env = 1.0f;
          if (idx < 160) env = (float)idx / 160.0f;
          else if (idx > samplesPerTone - 320) env = (float)(samplesPerTone - idx) / 320.0f;
          float phase = 2.0f * PI * freqs[t] * (float)idx / (float)AUDIO_SAMPLE_RATE;
          chunk[i] = (int16_t)(sinf(phase) * 9000.0f * env);
        }
        speakerBuffer.write(reinterpret_cast<const uint8_t*>(chunk), n * sizeof(int16_t));
        produced += n;
      }
    }
  }

  // เล่นเสียงเมโลดี้นาฬิกาปลุก 4 โน้ตสดใส (C5 -> E5 -> G5 -> C6)
  void playAlarmMelody() {
    const float freqs[4] = { 523.25f, 659.25f, 783.99f, 1046.50f };
    const int samplesPerTone = AUDIO_SAMPLE_RATE / 9;  // ~111ms ต่อโน้ต (รวม ~444ms)
    int16_t chunk[AUDIO_FRAME_SAMPLES];

    for (int t = 0; t < 4; ++t) {
      int produced = 0;
      while (produced < samplesPerTone) {
        int n = min((int)AUDIO_FRAME_SAMPLES, samplesPerTone - produced);
        for (int i = 0; i < n; ++i) {
          int idx = produced + i;
          float env = 1.0f;
          if (idx < 120) env = (float)idx / 120.0f;
          else if (idx > samplesPerTone - 260) env = (float)(samplesPerTone - idx) / 260.0f;
          float phase = 2.0f * PI * freqs[t] * (float)idx / (float)AUDIO_SAMPLE_RATE;
          chunk[i] = (int16_t)(sinf(phase) * 12500.0f * env);
        }
        speakerBuffer.write(reinterpret_cast<const uint8_t*>(chunk), n * sizeof(int16_t));
        produced += n;
      }
    }
  }

  // สแกนอุปกรณ์ I2C บนบัส (ช่วยตรวจสอบว่าบอร์ดเจอ OLED 0x3C และ ES8311 0x18 หรือไม่)
  static String scanI2CDevices() {
    String found;
    for (uint8_t addr = 1; addr < 127; ++addr) {
      Wire.beginTransmission(addr);
      if (Wire.endTransmission() == 0) {
        if (found.length() > 0) found += ", ";
        char hexBuf[16];
        snprintf(hexBuf, sizeof(hexBuf), "0x%02X", addr);
        found += hexBuf;
        if (addr == OLED_I2C_ADDR) found += "(OLED)";
        else if (addr == ES8311_I2C_ADDR) found += "(ES8311)";
      }
    }
    return found.length() > 0 ? found : "None";
  }

  bool isCodecPresent() const { return codecPresent_; }

private:
#if USE_I2S_NEW_DRIVER
  i2s_chan_handle_t txHandle_ = nullptr;
  i2s_chan_handle_t rxHandle_ = nullptr;
#endif
  bool codecPresent_ = false;
  uint8_t speakerVolume_ = 75;
  uint8_t micGain_ = 70;

  bool initI2S() {
#if USE_I2S_NEW_DRIVER
    i2s_chan_config_t chanCfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chanCfg.auto_clear = true;
    chanCfg.dma_desc_num = 6;
    chanCfg.dma_frame_num = AUDIO_FRAME_SAMPLES;

    if (i2s_new_channel(&chanCfg, &txHandle_, &rxHandle_) != ESP_OK) {
      return false;
    }

    i2s_std_config_t stdCfg = {};
    stdCfg.clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(AUDIO_SAMPLE_RATE);
    stdCfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

    stdCfg.slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_MONO);
    stdCfg.slot_cfg.slot_mask = I2S_STD_SLOT_LEFT;

    stdCfg.gpio_cfg.mclk = (gpio_num_t)PIN_I2S_MCLK;
    stdCfg.gpio_cfg.bclk = (gpio_num_t)PIN_I2S_BCLK;
    stdCfg.gpio_cfg.ws   = (gpio_num_t)PIN_I2S_WS;
    stdCfg.gpio_cfg.dout = (gpio_num_t)PIN_I2S_DOUT;
    stdCfg.gpio_cfg.din  = (gpio_num_t)PIN_I2S_DIN;
    stdCfg.gpio_cfg.invert_flags.mclk_inv = false;
    stdCfg.gpio_cfg.invert_flags.bclk_inv = false;
    stdCfg.gpio_cfg.invert_flags.ws_inv   = false;

    if (i2s_channel_init_std_mode(txHandle_, &stdCfg) != ESP_OK) return false;
    if (i2s_channel_init_std_mode(rxHandle_, &stdCfg) != ESP_OK) return false;
    if (i2s_channel_enable(txHandle_) != ESP_OK) return false;
    if (i2s_channel_enable(rxHandle_) != ESP_OK) return false;
    return true;
#else
    i2s_config_t i2sCfg = {
      .mode = (i2s_mode_t)(I2S_MODE_MASTER | I2S_MODE_TX | I2S_MODE_RX),
      .sample_rate = AUDIO_SAMPLE_RATE,
      .bits_per_sample = I2S_BITS_PER_SAMPLE_16BIT,
      .channel_format = I2S_CHANNEL_FMT_ONLY_LEFT,
      .communication_format = I2S_COMM_FORMAT_STAND_I2S,
      .intr_alloc_flags = ESP_INTR_FLAG_LEVEL1,
      .dma_buf_count = 6,
      .dma_buf_len = AUDIO_FRAME_SAMPLES,
      .use_apll = false,
      .tx_desc_auto_clear = true,
      .fixed_mclk = AUDIO_SAMPLE_RATE * 256
    };
    i2s_pin_config_t pinCfg = {
      .mck_io_num = PIN_I2S_MCLK,
      .bck_io_num = PIN_I2S_BCLK,
      .ws_io_num = PIN_I2S_WS,
      .data_out_num = PIN_I2S_DOUT,
      .data_in_num = PIN_I2S_DIN
    };
    if (i2s_driver_install(I2S_NUM_0, &i2sCfg, 0, NULL) != ESP_OK) return false;
    if (i2s_set_pin(I2S_NUM_0, &pinCfg) != ESP_OK) return false;
    return true;
#endif
  }

  bool writeReg(uint8_t reg, uint8_t val) {
    Wire.beginTransmission(ES8311_I2C_ADDR);
    Wire.write(reg);
    Wire.write(val);
    return Wire.endTransmission() == 0;
  }

  bool initES8311() {
    // ทดสอบว่ามี ES8311 บนบัส I2C หรือไม่
    Wire.beginTransmission(ES8311_I2C_ADDR);
    if (Wire.endTransmission() != 0) {
      return false;
    }

    // Soft reset & CSM on (Slave mode, MCLK = 256 * 16kHz = 4.096MHz)
    writeReg(0x00, 0x1F);
    delay(20);
    writeReg(0x00, 0x80);

    // Clock Manager
    writeReg(0x01, 0x3F);  // Enable all clocks, MCLK from pin
    writeReg(0x02, 0x00);  // pre_div=1, pre_multi=1
    writeReg(0x03, 0x10);  // fs_mode=0, adc_osr
    writeReg(0x04, 0x10);  // dac_osr
    writeReg(0x05, 0x00);  // adc_div=1, dac_div=1
    writeReg(0x06, 0x03);  // bclk_div=4
    writeReg(0x07, 0x00);
    writeReg(0x08, 0xFF);  // lrck_div=256

    // Serial Data Port: 16-bit Standard I2S (ADC & DAC)
    writeReg(0x09, 0x0C);
    writeReg(0x0A, 0x0C);

    // System Power Up
    writeReg(0x0D, 0x01);  // Analog power up
    writeReg(0x0E, 0x02);  // Enable analog PGA & ADC modulator
    writeReg(0x12, 0x00);  // Power up DAC
    writeReg(0x13, 0x10);  // Enable output driver
    writeReg(0x14, 0x1A);  // Analog MIC1P/1N + PGA gain

    // ADC Config (Mic)
    writeReg(0x15, 0x40);
    writeReg(0x16, 0x24);  // Mic analog scale
    writeReg(0x17, 0xBF);  // ADC volume 0dB
    writeReg(0x1B, 0x0A);  // High-pass filter
    writeReg(0x1C, 0x6A);  // DC offset cancel

    // DAC Config (Speaker)
    writeReg(0x31, 0x00);  // Unmute DAC
    writeReg(0x32, 0xBF);  // DAC volume 0dB
    writeReg(0x37, 0x08);  // DAC ramp rate

    return true;
  }
};
