# 🤖 Xiaozhi Gemini AI — ESP32-C3 0.96" OLED Firmware & Bridge Server

เฟิร์มแวร์สำหรับบอร์ด **ESP32-C3 0.96" OLED (XMini-C3 / Xiaozhi)** ที่ออกแบบให้ทำงานคู่กับ **Google Gemini Multimodal Live API** ผ่าน Python Bridge Server เพื่อให้คุยโต้ตอบด้วยเสียงภาษาไทยแบบ **Hands-Free (ไม่ต้องกดปุ่ม พูดสวนได้ทันที)** พร้อมระบบ **WiFi Manager**, **หน้าเว็บตั้งค่าบอร์ดสไตล์ Xiaozhi**, และ **OTA Update**

---

## 📁 โครงสร้างโปรเจกต์

```text
ESP32_AI/
├── firmware/
│   └── esp32_c3_xiaozhi_ai/          # เปิดไฟล์ .ino ใน Arduino IDE ได้เลย
│       ├── esp32_c3_xiaozhi_ai.ino   # โค้ดหลัก: Hands-Free VAD + Barge-In + FreeRTOS Audio
│       ├── board_config.h            # ตั้งค่าขาพิน GPIO ของบอร์ด XMini-C3 (I2C/I2S/PA/BOOT)
│       ├── config_manager.h          # บันทึกค่าลง NVS (WiFi, Gemini API Key, Model, Voice, Audio)
│       ├── es8311_driver.h           # ไดรเวอร์ ES8311 Codec + Full-Duplex I2S 16kHz Mono
│       ├── oled_ui.h                 # จอ OLED 0.96" ตาแอนิเมชันสไตล์เสี่ยวจื้อ + แถบสถานะ + OTA Bar
│       ├── web_portal.h              # WiFi Manager (Captive Portal) + หน้าเว็บตั้งค่า + Web/URL OTA
│       └── ws_client.h               # WebSocket Client ส่ง-รับเสียง PCM กับ Bridge Server
└── bridge_server/
    ├── server.py                     # Python Bridge (ESP32 WS <-> Gemini Live API) + HTTP OTA Server
    ├── requirements.txt
    └── .env.example
```

---

## 🛠️ ขั้นตอนที่ 1: ติดตั้งไลบรารีและแฟลชเฟิร์มแวร์ด้วย Arduino IDE

### 1.1 ติดตั้ง Board Package
1. เปิด **Arduino IDE** → `Settings` → เพิ่ม URL ใน *Additional Boards Manager URLs*:
   ```text
   https://espressif.github.io/arduino-esp32/package_esp32_index.json
   ```
2. ไปที่ **Boards Manager** → ค้นหา `esp32` (by Espressif Systems) → กด **Install** (แนะนำเวอร์ชัน **3.x**)

### 1.2 ติดตั้งไลบรารี (Library Manager)
ติดตั้ง 4 ไลบรารีนี้จากเมนู **Library Manager**:
1. **Adafruit SSD1306** (by Adafruit)
2. **Adafruit GFX Library** (by Adafruit)
3. **WebSockets** (by Markus Sattler)
4. **ArduinoJson** (by Benoit Blanchon — เวอร์ชัน 7.x)

### 1.3 ตั้งค่าบอร์ดก่อนกด Upload
เปิดไฟล์ `firmware/esp32_c3_xiaozhi_ai/esp32_c3_xiaozhi_ai.ino` แล้วตั้งค่าในเมนู **Tools**:
- **Board:** `ESP32C3 Dev Module`
- **USB CDC On Boot:** `Enabled` *(สำคัญมาก เพื่อให้เห็น Serial Monitor ผ่าน USB-C)*
- **Flash Mode:** `DIO`
- **Flash Size:** `4MB` (หรือ `16MB` ตามรุ่นบอร์ด)
- **Partition Scheme:** `Minimal SPIFFS (1.9MB APP with OTA/190KB SPIFFS)` *(สำคัญ: ไฟล์เฟิร์มแวร์ขนาด ~1.3MB จึงต้องใช้ 1.9MB APP และยังคงรองรับ OTA ได้ครบ)*

> 💡 **หมายเหตุเรื่องขาพิน (Pinout):** หากแฟลชแล้วจอ OLED ไม่ติดหรือไม่มีเสียง ให้เปิดไฟล์ `board_config.h` แล้วลองสลับ `#define ACTIVE_BOARD BOARD_XMINI_C3_V3` หรือปรับเลขขา `PIN_I2C_SDA/SCL`, `PIN_I2S_*`, `PIN_AUDIO_PA` ให้ตรงกับล็อตบอร์ดของคุณ

---

## 🖥️ ขั้นตอนที่ 2: รัน Python Bridge Server

Bridge Server จะทำหน้าที่แปลงสัญญาณเสียง (16kHz ↔ 24kHz) และรักษาการเชื่อมต่อ TLS WebSocket กับ Gemini Live API ให้เสถียรแทน ESP32-C3

```bash
cd bridge_server
python3 -m venv .venv
source .venv/bin/activate
pip install -r requirements.txt

cp .env.example .env
# แก้ไขไฟล์ .env เพื่อใส่ GEMINI_API_KEY (หรือจะไปกรอกผ่านหน้าเว็บของบอร์ดก็ได้)

python3 server.py
```

เมื่อรันสำเร็จ Terminal จะแสดง IP เครื่องของคุณ เช่น:
```text
WebSocket URL : ws://192.168.1.100:8765/ws
HTTP OTA URL  : http://192.168.1.100:8765/ota/firmware.bin
```

---

## 📶 ขั้นตอนที่ 3: ตั้งค่าบอร์ดผ่าน WiFi Manager & หน้าเว็บสไตล์ Xiaozhi

1. เปิดบอร์ดครั้งแรก (หรือ **กดปุ่ม BOOT ค้าง 5 วินาที** เพื่อเข้าโหมดตั้งค่าใหม่)
2. จอ OLED จะขึ้น `WiFi Setup` พร้อมชื่อ AP เช่น `Xiaozhi-AI-XXXX`
3. ใช้มือถือหรือคอมเชื่อมต่อ WiFi ชื่อ `Xiaozhi-AI-XXXX` หน้าเว็บตั้งค่าจะเด้งขึ้นมาอัตโนมัติ (หรือเปิดเบราว์เซอร์ไปที่ `http://192.168.4.1`)
4. กรอกข้อมูลในแต่ละแท็บ:
   - **📶 WiFi:** กดสแกนแล้วเลือก WiFi บ้าน (ต้องเป็น **2.4GHz**) + ใส่รหัสผ่าน
   - **✨ Gemini AI:** ใส่ **Bridge Server IP** (เช่น `192.168.1.100`), Port `8765`, **Gemini API Key**, เลือกเสียงผู้ช่วย และปรับบุคลิก (System Prompt)
   - **🎙️ เสียง/พูดสวน:** ปรับความดังลำโพง, Mic Gain, และเกณฑ์ **Barge-In Threshold** (ถ้าเสียงลำโพงตัดตัวเองให้เลื่อนค่าสูงขึ้น / ถ้าพูดสวนแล้วยังไม่ตัดให้เลื่อนค่าต่ำลง)
5. กดบันทึกและรีสตาร์ท — หลังจากเชื่อมต่อ WiFi บ้านแล้ว สามารถเข้าหน้าตั้งค่าได้ตลอดเวลาที่:
   - `http://xiaozhi-ai.local` หรือ `http://<IP ที่โชว์บนจอ OLED>`

---

## 🚀 การอัปเดตเฟิร์มแวร์ผ่าน OTA (ไม่ต้องเสียบสาย USB)

รองรับ 2 วิธีผ่านแท็บ **🚀 OTA / ระบบ** บนหน้าเว็บของบอร์ด:
1. **Web OTA Upload:** ใน Arduino IDE กด `Sketch → Export Compiled Binary` แล้วอัปโหลดไฟล์ `.ino.bin` ผ่านหน้าเว็บได้เลย จอ OLED จะแสดงเปอร์เซ็นต์การแฟลชแบบ Real-time
2. **HTTP URL OTA:** นำไฟล์ `.bin` ไปวางในโฟลเดอร์ `bridge_server/ota/firmware.bin` แล้วใส่ URL `http://<IP-Bridge>:8765/ota/firmware.bin` ในหน้าเว็บของบอร์ดและกดอัปเดต

---

## 🎛️ การใช้งานปุ่ม BOOT (เสริม)
- **ใช้งานปกติ:** ไม่ต้องกดปุ่ม พูดคุยและพูดสวนได้ทันที (Hands-Free)
- **กดสั้น 1 ครั้ง:** ปิด/เปิดไมโครโฟนชั่วคราว (Mute / Unmute)
- **กดค้าง 5 วินาที:** เข้าโหมด WiFi Manager AP (`Xiaozhi-AI-XXXX`) เพื่อเปลี่ยน WiFi
