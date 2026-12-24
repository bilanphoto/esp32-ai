#!/usr/bin/env python3
"""
Xiaozhi Gemini AI — Python Bridge & OTA Server
==============================================
ทำหน้าที่เป็นตัวกลาง (Bridge) ความหน่วงต่ำระหว่างบอร์ด ESP32-C3 กับ Google Gemini Live API:
  - รับเสียง 16kHz 16-bit PCM (Binary WebSocket) จาก ESP32-C3 -> ส่งขึ้น Gemini Live API
  - รับเสียงตอบกลับ 24kHz 16-bit PCM จาก Gemini Live API -> แปลงเป็น 16kHz -> ส่งลง ESP32-C3
  - รองรับการพูดสวน (Barge-In / Interrupt) แบบ Real-time
  - ให้บริการไฟล์เฟิร์มแวร์ .bin สำหรับ HTTP URL OTA ที่ /ota/<filename>.bin
"""

import array
import asyncio
import base64
from datetime import datetime, timedelta, timezone
import json
import logging
import math
import os
import socket
import sys
from pathlib import Path
from typing import Optional

from aiohttp import ClientSession, ClientTimeout, WSMsgType, web
from dotenv import load_dotenv
from urllib.parse import quote
import websockets

load_dotenv()

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(message)s",
    datefmt="%H:%M:%S",
)
log = logging.getLogger("xiaozhi-bridge")

BRIDGE_HOST = os.getenv("BRIDGE_HOST", "0.0.0.0")
BRIDGE_PORT = int(os.getenv("PORT") or os.getenv("BRIDGE_PORT", "8765"))
DEFAULT_GEMINI_API_KEY = os.getenv("GEMINI_API_KEY", "").strip()
DEFAULT_GEMINI_MODEL = os.getenv(
    "GEMINI_MODEL", "gemini-2.5-flash-native-audio-preview-12-2025"
)
OTA_DIR = Path(os.getenv("OTA_DIR", Path(__file__).parent / "ota"))
OTA_DIR.mkdir(parents=True, exist_ok=True)
UI_HTML_PATH = Path(__file__).parent / "ui.html"

# Live Screen Companion State (เก็บการ์ดล่าสุด 50 รายการ + Broadcast ไปทุกจอที่เปิดอยู่)
UI_CLIENTS: set[web.WebSocketResponse] = set()
SCREEN_CARDS: list[dict] = []
ACTIVE_ESP_COUNT: int = 0


async def broadcast_ui(payload: dict):
    if not UI_CLIENTS:
        return
    text = json.dumps(payload, ensure_ascii=False)
    dead = []
    for client in list(UI_CLIENTS):
        try:
            if client.closed:
                dead.append(client)
            else:
                await client.send_str(text)
        except Exception:
            dead.append(client)
    for d in dead:
        UI_CLIENTS.discard(d)


async def push_screen_card(
    title: str,
    content: str = "",
    url: str = "",
    image_url: str = "",
    card_type: str = "",
) -> dict:
    now_th = datetime.now(THAI_TZ).strftime("%H:%M:%S")
    ctype = card_type or ("image" if image_url else ("link" if url else "note"))
    card = {
        "card_type": ctype,
        "title": title.strip() or "ข้อมูลจาก Xiaozhi",
        "content": content.strip(),
        "url": url.strip(),
        "image_url": image_url.strip(),
        "time_th": now_th,
    }
    SCREEN_CARDS.append(card)
    if len(SCREEN_CARDS) > 50:
        del SCREEN_CARDS[:-50]
    await broadcast_ui({"type": "card", "card": card})
    log.info("Pushed card to %d Live Screen(s): %s", len(UI_CLIENTS), card["title"])
    return card


async def search_web_for_screen(query: str, want_image: bool = False) -> dict:
    """ค้นหาข้อมูล/รูปภาพจริงจาก Wikipedia (TH/EN) + Wikimedia Commons Image Search"""
    q = query.strip()
    title = q
    summary = ""
    page_url = f"https://www.google.com/search?q={quote(q)}"
    image_url = ""

    timeout = ClientTimeout(total=7)
    headers = {"User-Agent": "BilanAI/1.6 (https://github.com/bilanphoto/esp32-ai)"}

    async with ClientSession(timeout=timeout, headers=headers) as http:
        # 1) ค้นหาจาก Wikipedia (ไทย -> อังกฤษ) พร้อมดึงรูปภาพหลัก
        for lang in ("th", "en"):
            try:
                search_url = (
                    f"https://{lang}.wikipedia.org/w/api.php"
                    f"?action=query&list=search&srsearch={quote(q)}&srlimit=3&format=json"
                )
                async with http.get(search_url) as r:
                    if r.status != 200:
                        continue
                    sdata = await r.json()
                    hits = sdata.get("query", {}).get("search", [])
                    if not hits:
                        continue

                for hit in hits:
                    cand_title = hit["title"]
                    sum_url = f"https://{lang}.wikipedia.org/api/rest_v1/page/summary/{quote(cand_title)}"
                    async with http.get(sum_url) as r2:
                        if r2.status != 200:
                            continue
                        info = await r2.json()
                        cand_img = (
                            info.get("originalimage", {}).get("source")
                            or info.get("thumbnail", {}).get("source")
                            or ""
                        )
                        if not summary:
                            title = info.get("title") or cand_title
                            summary = (info.get("extract") or "")[:360]
                            page_url = (
                                info.get("content_urls", {}).get("desktop", {}).get("page")
                                or page_url
                            )
                        if cand_img:
                            image_url = cand_img
                            title = info.get("title") or cand_title
                            if info.get("extract"):
                                summary = info["extract"][:360]
                            break
                if image_url or (not want_image and summary):
                    break
            except Exception as exc:
                log.warning("Wiki search (%s) failed: %s", lang, exc)

        # 2) ถ้ายังไม่ได้รูป (และผู้ใช้ขอรูป) ค้นหาไฟล์ภาพตรงจาก Wikimedia Commons
        if want_image and not image_url:
            try:
                commons_url = (
                    "https://commons.wikimedia.org/w/api.php"
                    f"?action=query&generator=search&gsrnamespace=6&gsrsearch={quote(q)}"
                    "&gsrlimit=5&prop=imageinfo&iiprop=url|mime&iiurlwidth=1280&format=json"
                )
                async with http.get(commons_url) as rc:
                    if rc.status == 200:
                        cdata = await rc.json()
                        pages = cdata.get("query", {}).get("pages", {})
                        for p in pages.values():
                            ii = (p.get("imageinfo") or [{}])[0]
                            mime = ii.get("mime", "")
                            if mime.startswith("image/") and "svg" not in mime:
                                image_url = ii.get("thumburl") or ii.get("url") or ""
                                if image_url:
                                    break
            except Exception as exc:
                log.warning("Commons image search failed: %s", exc)

    if want_image and not image_url:
        page_url = f"https://www.google.com/search?tbm=isch&q={quote(q)}"
        if not summary:
            summary = f"คลิกปุ่มด้านล่างเพื่อดูรูปภาพของ \"{q}\" บน Google Images"
    elif not summary:
        summary = f"คลิกปุ่มด้านล่างเพื่อเปิดผลการค้นหา \"{q}\" บน Google"

    card_type = "image" if image_url else "link"
    card = await push_screen_card(
        title=title,
        content=summary,
        url=page_url,
        image_url=image_url,
        card_type=card_type,
    )
    return {
        "sent_to_screen": True,
        "screens_online": len(UI_CLIENTS),
        "title": card["title"],
        "summary": card["content"][:220],
        "has_image": bool(card["image_url"]),
        "url": card["url"],
    }

GEMINI_LIVE_WS_BASE = (
    "wss://generativelanguage.googleapis.com/ws/"
    "google.ai.generativelanguage.v1beta.GenerativeService.BidiGenerateContent"
)

ESP_FRAME_BYTES = 1920  # 60ms @ 16kHz, 16-bit mono (ลดจำนวนแพ็กเก็ต TLS บน Cloud 3 เท่า เสียงลื่นไม่ขาด)


def resample_pcm16_24k_to_16k(pcm_24k: bytes, step: float = 1.5) -> array.array:
    """
    แปลงเสียง 16-bit signed little-endian mono จาก 24kHz -> 16kHz (step=1.5 ปกติ, step>1.5 เสียงสูง/เด็ก)
    ใช้ linear interpolation แบบ pure Python ไม่ต้องพึ่ง numpy/scipy
    """
    if len(pcm_24k) < 4:
        return array.array("h")
    usable = len(pcm_24k) & ~1
    src = array.array("h")
    src.frombytes(pcm_24k[:usable])
    if sys.byteorder != "little":
        src.byteswap()

    n_in = len(src)
    n_out = int(n_in / step)
    if n_out <= 0:
        return array.array("h")

    dst = array.array("h", [0] * n_out)
    for i in range(n_out):
        pos = i * step
        idx = int(pos)
        if idx >= n_in:
            break
        frac = pos - idx
        s0 = src[idx]
        s1 = src[idx + 1] if (idx + 1) < n_in else s0
        val = int(s0 + (s1 - s0) * frac)
        if val > 32767:
            val = 32767
        elif val < -32768:
            val = -32768
        dst[i] = val
    return dst


class VoiceFXProcessor:
    """Real-time Audio DSP (normal / child / robot / cute_robot) พร้อมรักษาเฟสต่อเนื่องระหว่างเฟรม"""

    VALID_MODES = ("normal", "child", "robot", "cute_robot")

    def __init__(self, mode: str = "normal"):
        self.mode = mode if mode in self.VALID_MODES else "normal"
        self._phase = 0.0
        self._echo_len = 224  # 14ms @ 16kHz สำหรับเสียงก้องโลหะแบบหุ่นยนต์
        self._echo_buf = array.array("h", [0] * self._echo_len)
        self._echo_idx = 0

    def set_mode(self, mode: str):
        self.mode = mode if mode in self.VALID_MODES else "normal"

    def process_24k_to_16k_bytes(self, pcm_24k: bytes) -> bytes:
        if self.mode == "child":
            # ดันโทนเสียงขึ้น ~+21% (น่ารักสดใสเหมือนเด็ก/การ์ตูน)
            samples = resample_pcm16_24k_to_16k(pcm_24k, step=1.82)
        elif self.mode == "cute_robot":
            # โทนเสียงเด็ก + Ring Modulation เบาๆ แบบหุ่นยนต์จิ๋ว
            samples = resample_pcm16_24k_to_16k(pcm_24k, step=1.78)
            phase_inc = 2.0 * math.pi * 92.0 / 16000.0
            ph = self._phase
            for i in range(len(samples)):
                mod = 0.72 + 0.28 * math.sin(ph)
                val = int(samples[i] * mod)
                if val > 32767:
                    val = 32767
                elif val < -32768:
                    val = -32768
                samples[i] = val
                ph += phase_inc
            self._phase = ph % (2.0 * math.pi)
        elif self.mode == "robot":
            # หุ่นยนต์ไซไฟ: Ring Modulation 65Hz + Metallic Comb Echo 14ms
            samples = resample_pcm16_24k_to_16k(pcm_24k, step=1.5)
            phase_inc = 2.0 * math.pi * 65.0 / 16000.0
            ph = self._phase
            ebuf = self._echo_buf
            eidx = self._echo_idx
            elen = self._echo_len
            for i in range(len(samples)):
                mod = 0.52 + 0.48 * math.sin(ph)
                wet = samples[i] * mod + 0.30 * ebuf[eidx]
                val = int(wet)
                if val > 32767:
                    val = 32767
                elif val < -32768:
                    val = -32768
                ebuf[eidx] = val
                samples[i] = val
                eidx = (eidx + 1) % elen
                ph += phase_inc
            self._phase = ph % (2.0 * math.pi)
            self._echo_idx = eidx
        else:
            samples = resample_pcm16_24k_to_16k(pcm_24k, step=1.5)

        if sys.byteorder != "little":
            samples.byteswap()
        return samples.tobytes()


THAI_TZ = timezone(timedelta(hours=7))
THAI_DAYS = ("วันจันทร์", "วันอังคาร", "วันพุธ", "วันพฤหัสบดี", "วันศุกร์", "วันเสาร์", "วันอาทิตย์")
THAI_MONTHS = (
    "", "มกราคม", "กุมภาพันธ์", "มีนาคม", "เมษายน", "พฤษภาคม", "มิถุนายน",
    "กรกฎาคม", "สิงหาคม", "กันยายน", "ตุลาคม", "พฤศจิกายน", "ธันวาคม",
)


def get_thai_datetime_info() -> dict:
    now = datetime.now(THAI_TZ)
    return {
        "timezone": "Asia/Bangkok (UTC+7)",
        "date_iso": now.strftime("%Y-%m-%d"),
        "thai_date": f"{THAI_DAYS[now.weekday()]}ที่ {now.day} {THAI_MONTHS[now.month]} พ.ศ. {now.year + 543}",
        "time_24h": now.strftime("%H:%M:%S"),
        "hour": now.hour,
        "minute": now.minute,
    }


def get_lan_ip() -> str:
    try:
        s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        s.connect(("8.8.8.8", 80))
        ip = s.getsockname()[0]
        s.close()
        return ip
    except Exception:
        return "127.0.0.1"


class GeminiBridgeSession:
    def __init__(self, esp_ws: web.WebSocketResponse):
        self.esp_ws = esp_ws
        self.gemini_ws = None
        self.gemini_task: Optional[asyncio.Task] = None
        self.sender_task: Optional[asyncio.Task] = None
        self.outbound_audio: asyncio.Queue[Optional[bytes]] = asyncio.Queue()
        self.pending_requests: dict[str, asyncio.Future] = {}
        self.req_seq: int = 0
        self.voice_fx = VoiceFXProcessor("normal")
        self.ai_speaking: bool = False
        self.drop_until: float = 0.0
        self.last_cfg: Optional[dict] = None
        self.reconnect_attempts: int = 0
        self.closed = False

    async def request_esp_rpc(self, payload: dict, timeout: float = 1.8) -> dict:
        """ส่งคำสั่งถามข้อมูล/ปรับค่าไปยัง ESP32-C3 แล้วรอคำตอบแบบ async"""
        if self.esp_ws.closed:
            return {"error": "ESP32 disconnected"}
        self.req_seq += 1
        req_id = f"r{self.req_seq}"
        fut = asyncio.get_running_loop().create_future()
        self.pending_requests[req_id] = fut
        req = dict(payload)
        req["req_id"] = req_id
        try:
            await self.send_esp_json(req)
            return await asyncio.wait_for(fut, timeout=timeout)
        except asyncio.TimeoutError:
            return {"error": "ESP32 status timeout"}
        finally:
            self.pending_requests.pop(req_id, None)

    def resolve_esp_rpc(self, req_id: str, data: dict):
        fut = self.pending_requests.get(req_id)
        if fut and not fut.done():
            fut.set_result(data)

    def clear_outbound_audio(self):
        while not self.outbound_audio.empty():
            try:
                self.outbound_audio.get_nowait()
            except asyncio.QueueEmpty:
                break

    async def _esp_audio_sender_loop(self):
        """ส่งเสียง PCM 16kHz ลง ESP32-C3 ตามจังหวะเวลาจริง (60ms/เฟรม) ป้องกันบัฟเฟอร์ล้นและลด TLS overhead"""
        loop = asyncio.get_running_loop()
        next_send = 0.0
        burst_left = 0
        try:
            while not self.esp_ws.closed:
                try:
                    item = await asyncio.wait_for(self.outbound_audio.get(), timeout=1.5)
                except asyncio.TimeoutError:
                    # Failsafe: ถ้าไม่มีเสียงใหม่จาก Gemini เกิน 1.5 วิ ให้ปลดล็อกไมค์เสมอ
                    if self.ai_speaking:
                        self.ai_speaking = False
                        next_send = 0.0
                        burst_left = 0
                    continue

                if item is None:
                    # สัญญาณจบเทิร์น (turnComplete) — ส่งหลังจากเล่นเสียงค้างหมดแล้ว
                    next_send = 0.0
                    burst_left = 0
                    self.ai_speaking = False
                    await self.send_esp_json({"type": "state", "state": "idle"})
                    continue

                self.ai_speaking = True
                now = loop.time()
                if next_send == 0.0 or now - next_send > 0.35:
                    # เริ่มเทิร์นใหม่: ส่ง 2 เฟรมแรก (120ms) ทันทีเพื่อ pre-fill ring buffer
                    next_send = now
                    burst_left = 2

                if burst_left > 0:
                    burst_left -= 1
                else:
                    delay = next_send - now
                    if delay > 0:
                        await asyncio.sleep(delay)

                if self.esp_ws.closed:
                    break
                await self.esp_ws.send_bytes(item)
                # คำนวณเวลาจริงตามขนาดเฟรม (16kHz * 2 bytes = 32000 bytes/sec)
                frame_sec = len(item) / 32000.0
                next_send += max(0.015, frame_sec - 0.002)
        except asyncio.CancelledError:
            raise
        except Exception as exc:
            log.warning("ESP audio sender loop stopped: %s", exc)

    async def send_esp_json(self, payload: dict):
        if not self.esp_ws.closed:
            await self.esp_ws.send_str(json.dumps(payload, ensure_ascii=False))

    async def start_gemini(self, cfg: dict):
        self.last_cfg = dict(cfg)
        self.reconnect_attempts = 0
        await self.stop_gemini()
        await self._connect_gemini_once()

    async def _connect_gemini_once(self) -> bool:
        cfg = self.last_cfg or {}
        api_key = (cfg.get("api_key") or "").strip() or DEFAULT_GEMINI_API_KEY
        if not api_key:
            log.error("Missing Gemini API Key (not set on ESP32 nor in .env)")
            await self.send_esp_json(
                {"type": "error", "message": "Missing Gemini API Key"}
            )
            return False

        model = (cfg.get("model") or DEFAULT_GEMINI_MODEL).strip()
        if not model.startswith("models/"):
            model_path = f"models/{model}"
        else:
            model_path = model

        voice = (cfg.get("voice") or "Aoede").strip()
        fx_mode = (cfg.get("voice_fx") or "normal").strip()
        self.voice_fx.set_mode(fx_mode)
        system_prompt = (
            cfg.get("system_prompt")
            or "คุณคือเสี่ยวจื้อ (Xiaozhi) หุ่นยนต์ AI ผู้ช่วยภาษาไทย ตอบทันที สั้น กระชับ ตรงประเด็น ไม่เกริ่นนำยาว และพูดโต้ตอบได้ทันทีเมื่อถูกพูดแทรก"
        )

        url = f"{GEMINI_LIVE_WS_BASE}?key={api_key}"
        log.info("Connecting to Gemini Live API (%s, voice=%s, fx=%s)...", model_path, voice, self.voice_fx.mode)

        try:
            self.gemini_ws = await websockets.connect(
                url,
                max_size=8 * 1024 * 1024,
                ping_interval=20,
                ping_timeout=20,
            )
        except Exception as exc:
            log.error("Failed to connect to Gemini Live API: %s", exc)
            return False

        gen_cfg = {
            "responseModalities": ["AUDIO"],
            "speechConfig": {
                "voiceConfig": {
                    "prebuiltVoiceConfig": {
                        "voiceName": voice,
                    }
                }
            },
        }
        # ปิด Thinking Budget บน Gemini 2.5 เพื่อให้ตอบกลับทันทีแบบโรบอท ไม่หยุดคิดก่อนตอบ
        if "2.5" in model_path:
            gen_cfg["thinkingConfig"] = {"thinkingBudget": 0}

        setup_msg = {
            "setup": {
                "model": model_path,
                "generationConfig": gen_cfg,
                "realtimeInputConfig": {
                    "automaticActivityDetection": {
                        "disabled": False,
                        "endOfSpeechSensitivity": "END_SENSITIVITY_HIGH",
                        "prefixPaddingMs": 40,
                        "silenceDurationMs": 350,
                    }
                },
                "systemInstruction": {
                    "parts": [
                        {
                            "text": (
                                system_prompt
                                + "\n\nหากผู้ใช้ถามเรื่องเวลา วันที่ หรือวันอะไร ให้เรียกเครื่องมือ get_current_time เสมอแล้วตอบตามเวลาประเทศไทย (UTC+7) ห้ามเดาเวลาเอง"
                                + "\nหากผู้ใช้สั่งตั้งนาฬิกาปลุก ตั้งจับเวลาถอยหลัง ขอดูรายการนาฬิกาปลุก หรือยกเลิกนาฬิกาปลุก ให้เรียกเครื่องมือ set_alarm, set_timer, list_alarms, หรือ cancel_alarm เสมอ (บันทึกตรงลงในบอร์ด ESP32-C3)"
                                + "\nหากผู้ใช้ขอให้ค้นหาข้อมูล รูปภาพ ลิงก์ แผนที่ หรือส่งข้อความ/สรุปขึ้นหน้าจอคอม ให้เรียกใช้ search_web_and_show (เมื่อต้องหาข้อมูล/รูป/ลิงก์จากเน็ต) หรือ send_to_screen (เมื่อส่งสรุป ลิงก์ YouTube/Google Maps หรือโน้ตขึ้นหน้าจอ) แล้วบอกผู้ใช้สั้นๆ ว่าส่งขึ้นหน้าจอให้แล้ว"
                                + "\nหากผู้ใช้ถามเรื่องสถานะของตัวคุณเอง เช่น แบตเตอรี่กี่เปอร์เซ็นต์ อุณหภูมิบอร์ด WiFi IP RAM หรือเวลาทำงาน ให้เรียกใช้เครื่องมือ get_system_status เสมอแล้วตอบตามข้อมูลจริง หาก battery_supported เป็น false ให้แจ้งตรงๆ ว่าบอร์ดรุ่นนี้ไม่ได้ต่อวงจรวัดแบตไว้ที่ขา ADC หากผู้ใช้สั่งเพิ่มหรือลดเสียงให้เรียก set_speaker_volume และหากผู้ใช้สั่งเปลี่ยนโทนเสียง (เช่น เสียงเด็ก เสียงหุ่นยนต์ หุ่นยนต์จิ๋ว หรือเสียงปกติ) ให้เรียก set_voice_fx"
                            )
                        }
                    ]
                },
                "tools": [
                    {
                        "functionDeclarations": [
                            {
                                "name": "get_current_time",
                                "description": "ดึงวันและเวลาปัจจุบันของประเทศไทย (Asia/Bangkok, UTC+7) อย่างแม่นยำ",
                                "parameters": {
                                    "type": "OBJECT",
                                    "properties": {},
                                },
                            },
                            {
                                "name": "set_alarm",
                                "description": "ตั้งนาฬิกาปลุกบนบอร์ด ESP32-C3 (บันทึกในเครื่อง ปลุกได้แม้เน็ตหลุด)",
                                "parameters": {
                                    "type": "OBJECT",
                                    "properties": {
                                        "hour": {"type": "INTEGER", "description": "ชั่วโมง 0 ถึง 23 (เช่น 7 โมงเช้า = 7, 1 ทุ่ม = 19)"},
                                        "minute": {"type": "INTEGER", "description": "นาที 0 ถึง 59"},
                                        "label": {"type": "STRING", "description": "ป้ายเตือน เช่น ตื่นนอน, กินยา"},
                                        "repeat_daily": {"type": "BOOLEAN", "description": "true หากให้ปลุกซ้ำทุกวัน, false หากปลุกครั้งเดียว"},
                                    },
                                    "required": ["hour", "minute"],
                                },
                            },
                            {
                                "name": "set_timer",
                                "description": "ตั้งจับเวลาถอยหลังบนบอร์ด ESP32-C3 เช่น เตือนอีก 5 นาที หรือ 30 วินาที",
                                "parameters": {
                                    "type": "OBJECT",
                                    "properties": {
                                        "minutes": {"type": "INTEGER", "description": "จำนวนนาที (0 หากระบุเฉพาะวินาที)"},
                                        "seconds": {"type": "INTEGER", "description": "จำนวนวินาทีเพิ่มเติม (0-59)"},
                                        "label": {"type": "STRING", "description": "ข้อความเตือนเมื่อครบเวลา"},
                                    },
                                    "required": ["minutes"],
                                },
                            },
                            {
                                "name": "list_alarms",
                                "description": "ดูรายการนาฬิกาปลุกและจับเวลาถอยหลังทั้งหมดที่ตั้งไว้บนบอร์ด ESP32-C3",
                                "parameters": {"type": "OBJECT", "properties": {}},
                            },
                            {
                                "name": "cancel_alarm",
                                "description": "ลบหรือยกเลิกนาฬิกาปลุกบนบอร์ด ESP32-C3",
                                "parameters": {
                                    "type": "OBJECT",
                                    "properties": {
                                        "id": {"type": "INTEGER", "description": "หมายเลข id ของนาฬิกาปลุกจาก list_alarms"},
                                        "cancel_all": {"type": "BOOLEAN", "description": "true เพื่อยกเลิกนาฬิกาปลุกทั้งหมด"},
                                    },
                                },
                            },
                            {
                                "name": "search_web_and_show",
                                "description": "ค้นหาข้อมูล รูปภาพ และลิงก์จากอินเทอร์เน็ตแล้วส่งขึ้นแสดงบนหน้าจอคอมพิวเตอร์/มือถือของผู้ใช้ทันที",
                                "parameters": {
                                    "type": "OBJECT",
                                    "properties": {
                                        "query": {
                                            "type": "STRING",
                                            "description": "คำค้นหา เช่น หอไอเฟล, เกาะช้าง, ราคาน้ำมันวันนี้",
                                        },
                                        "want_image": {
                                            "type": "BOOLEAN",
                                            "description": "ตั้งเป็น true หากผู้ใช้ต้องการดูรูปภาพ",
                                        },
                                    },
                                    "required": ["query"],
                                },
                            },
                            {
                                "name": "send_to_screen",
                                "description": "ส่งการ์ดข้อความ สรุป ลิงก์ (เช่น Google Maps, YouTube, เว็บไซต์) หรือรูปภาพขึ้นหน้าจอคอมพิวเตอร์ของผู้ใช้ทันที",
                                "parameters": {
                                    "type": "OBJECT",
                                    "properties": {
                                        "title": {
                                            "type": "STRING",
                                            "description": "หัวข้อการ์ดที่แสดงบนหน้าจอ",
                                        },
                                        "content": {
                                            "type": "STRING",
                                            "description": "รายละเอียดหรือสรุปข้อความที่ต้องการแสดง",
                                        },
                                        "url": {
                                            "type": "STRING",
                                            "description": "ลิงก์ URL ที่กดเปิดได้ (ถ้ามี)",
                                        },
                                        "image_url": {
                                            "type": "STRING",
                                            "description": "ลิงก์รูปภาพโดยตรง (ถ้ามี)",
                                        },
                                        "card_type": {
                                            "type": "STRING",
                                            "description": "ประเภทการ์ด: note, link, หรือ image",
                                        },
                                    },
                                    "required": ["title"],
                                },
                            },
                            {
                                "name": "get_system_status",
                                "description": "ตรวจสอบสถานะระบบจริงของบอร์ด ESP32-C3 เช่น เปอร์เซ็นต์และแรงดันแบตเตอรี่ อุณหภูมิชิป สัญญาณ WiFi ไอพี RAM ที่เหลือ เวลาเปิดเครื่อง ระดับเสียง และอุปกรณ์ I2C",
                                "parameters": {
                                    "type": "OBJECT",
                                    "properties": {},
                                },
                            },
                            {
                                "name": "set_speaker_volume",
                                "description": "ปรับความดังลำโพงของหุ่นยนต์ ESP32-C3 (0 ถึง 100 เปอร์เซ็นต์)",
                                "parameters": {
                                    "type": "OBJECT",
                                    "properties": {
                                        "volume": {
                                            "type": "INTEGER",
                                            "description": "ระดับเสียง 0 ถึง 100",
                                        }
                                    },
                                    "required": ["volume"],
                                },
                            },
                            {
                                "name": "set_voice_fx",
                                "description": "เปลี่ยนโทนเสียง/เอฟเฟกต์เสียงพูดของหุ่นยนต์แบบเรียลไทม์",
                                "parameters": {
                                    "type": "OBJECT",
                                    "properties": {
                                        "mode": {
                                            "type": "STRING",
                                            "description": "โหมดเสียง: normal (ปกติ), child (เสียงเด็กน่ารัก), robot (เสียงหุ่นยนต์), cute_robot (หุ่นยนต์จิ๋วเสียงเด็ก)",
                                        }
                                    },
                                    "required": ["mode"],
                                },
                            },
                        ]
                    }
                ],
            }
        }
        await self.gemini_ws.send(json.dumps(setup_msg))
        self.clear_outbound_audio()
        if not self.sender_task or self.sender_task.done():
            self.sender_task = asyncio.create_task(self._esp_audio_sender_loop())
        self.gemini_task = asyncio.create_task(self._gemini_recv_loop())
        return True

    async def _auto_reconnect_gemini(self, reason_str: str):
        """ต่อ Gemini Live API ใหม่อัตโนมัติแบบไร้รอยต่อเมื่อเซสชันหมดอายุ (เช่น code 1008)"""
        if self.closed or self.esp_ws.closed or not self.last_cfg:
            return
        self.ai_speaking = False
        self.clear_outbound_audio()
        if self.gemini_ws:
            try:
                await self.gemini_ws.close()
            except Exception:
                pass
            self.gemini_ws = None

        while not self.closed and not self.esp_ws.closed:
            self.reconnect_attempts += 1
            wait_sec = min(10.0, 1.0 * self.reconnect_attempts)
            log.info(
                "Auto-reconnecting Gemini Live API (attempt %d, wait %.1fs) after: %s",
                self.reconnect_attempts,
                wait_sec,
                reason_str,
            )
            # แจ้ง error บนจอเฉพาะถ้าลองต่อซ้ำเกิน 4 ครั้งแล้วยังไม่ติด (เช่น API Key ผิด)
            if self.reconnect_attempts >= 4:
                await self.send_esp_json(
                    {"type": "error", "message": f"Reconnecting ({reason_str})"}
                )
            await asyncio.sleep(wait_sec)
            if self.closed or self.esp_ws.closed:
                return
            ok = await self._connect_gemini_once()
            if ok:
                return

    async def stop_gemini(self):
        self.clear_outbound_audio()
        if self.sender_task and not self.sender_task.done():
            self.sender_task.cancel()
            try:
                await self.sender_task
            except asyncio.CancelledError:
                pass
        self.sender_task = None
        if self.gemini_task and not self.gemini_task.done():
            self.gemini_task.cancel()
            try:
                await self.gemini_task
            except asyncio.CancelledError:
                pass
        self.gemini_task = None
        if self.gemini_ws:
            try:
                await self.gemini_ws.close()
            except Exception:
                pass
            self.gemini_ws = None

    async def forward_audio_to_gemini(self, pcm_16k: bytes):
        if not self.gemini_ws:
            return
        # กันเสียงสะท้อนหลงเข้ามาตัดคำตอบขณะ AI กำลังพูด (จะยอมรับเสียงใหม่เฉพาะเมื่อผู้ใช้พูดสวนจริงผ่าน interrupt)
        if self.ai_speaking:
            return
        msg = {
            "realtimeInput": {
                "audio": {
                    "mimeType": "audio/pcm;rate=16000",
                    "data": base64.b64encode(pcm_16k).decode("ascii"),
                }
            }
        }
        try:
            await self.gemini_ws.send(json.dumps(msg))
        except Exception as exc:
            log.warning("Failed sending audio chunk to Gemini: %s", exc)

    async def handle_barge_in(self):
        log.info("ESP32 triggered BARGE-IN -> dropping remaining audio of current turn")
        self.ai_speaking = False
        self.drop_until = asyncio.get_running_loop().time() + 1.5
        self.clear_outbound_audio()

    async def send_audio_stream_end(self):
        if not self.gemini_ws or self.ai_speaking:
            return
        try:
            await self.gemini_ws.send(json.dumps({"realtimeInput": {"audioStreamEnd": True}}))
            log.info("Sent audioStreamEnd to Gemini")
        except Exception as exc:
            log.warning("Failed sending audioStreamEnd: %s", exc)

    async def send_text_prompt(self, text: str):
        if not self.gemini_ws or not text.strip():
            return
        log.info("Sending text prompt to Gemini: %s", text)
        self.drop_until = 0.0
        msg = {
            "clientContent": {
                "turns": [
                    {
                        "role": "user",
                        "parts": [{"text": text}],
                    }
                ],
                "turnComplete": True,
            }
        }
        try:
            await self.gemini_ws.send(json.dumps(msg, ensure_ascii=False))
        except Exception as exc:
            log.warning("Failed sending text prompt to Gemini: %s", exc)

    async def _gemini_recv_loop(self):
        assert self.gemini_ws is not None
        try:
            async for raw in self.gemini_ws:
                if isinstance(raw, bytes):
                    raw = raw.decode("utf-8", errors="ignore")
                data = json.loads(raw)

                if "setupComplete" in data:
                    self.reconnect_attempts = 0
                    log.info("Gemini Live session READY!")
                    await self.send_esp_json({"type": "ready"})
                    continue

                tool_call = data.get("toolCall")
                if tool_call:
                    asyncio.create_task(self._handle_tool_calls(tool_call.get("functionCalls", [])))
                    continue

                server_content = data.get("serverContent")
                if not server_content:
                    continue

                if server_content.get("interrupted"):
                    log.info("Gemini confirmed interruption")
                    self.ai_speaking = False
                    self.drop_until = 0.0
                    self.clear_outbound_audio()
                    await self.send_esp_json({"type": "interrupted"})
                    continue

                model_turn = server_content.get("modelTurn")
                if model_turn:
                    now = asyncio.get_running_loop().time()
                    for part in model_turn.get("parts", []):
                        inline = part.get("inlineData")
                        if inline and inline.get("mimeType", "").startswith("audio/pcm"):
                            if now < self.drop_until:
                                continue
                            self.ai_speaking = True
                            pcm_24k = base64.b64decode(inline["data"])
                            pcm_16k = self.voice_fx.process_24k_to_16k_bytes(pcm_24k)
                            # ใส่เข้าคิวทีละ 1920 bytes (60ms) ให้ _esp_audio_sender_loop ป้อนตามเวลาจริง
                            for offset in range(0, len(pcm_16k), ESP_FRAME_BYTES):
                                chunk = pcm_16k[offset : offset + ESP_FRAME_BYTES]
                                if len(chunk) > 0:
                                    self.outbound_audio.put_nowait(chunk)

                if server_content.get("turnComplete"):
                    self.drop_until = 0.0
                    self.outbound_audio.put_nowait(None)

        except asyncio.CancelledError:
            raise
        except websockets.exceptions.ConnectionClosed as exc:
            log.warning("Gemini WebSocket closed: code=%s reason=%s", exc.code, exc.reason)
            if not self.closed and not self.esp_ws.closed:
                asyncio.create_task(self._auto_reconnect_gemini(f"code={exc.code}"))
        except Exception as exc:
            log.exception("Unexpected error in Gemini receive loop: %s", exc)
            if not self.closed and not self.esp_ws.closed:
                asyncio.create_task(self._auto_reconnect_gemini("stream_error"))

    async def _handle_tool_calls(self, function_calls: list):
        if not self.gemini_ws or not function_calls:
            return
        responses = []
        for fc in function_calls:
            fc_id = fc.get("id", "")
            name = fc.get("name", "")
            args = fc.get("args") or {}
            log.info("Gemini tool call: %s(%s)", name, args)

            if name == "get_current_time":
                result = get_thai_datetime_info()
            elif name == "set_alarm":
                h = int(args.get("hour", 7)) % 24
                m = int(args.get("minute", 0)) % 60
                lbl = str(args.get("label", "นาฬิกาปลุก"))
                rep = bool(args.get("repeat_daily", False))
                result = await self.request_esp_rpc(
                    {"type": "alarm_set", "hour": h, "minute": m, "label": lbl, "repeat_daily": rep}
                )
                if result.get("ok"):
                    await push_screen_card(
                        title=f"⏰ ตั้งปลุก {h:02d}:{m:02d} น.",
                        content=f"{lbl} ({'ปลุกซ้ำทุกวัน' if rep else 'ปลุกครั้งเดียว'})",
                        card_type="note",
                    )
            elif name == "set_timer":
                mins = int(args.get("minutes", 0))
                secs = int(args.get("seconds", 0))
                total_sec = max(1, mins * 60 + secs)
                lbl = str(args.get("label", "ครบเวลาแล้ว"))
                result = await self.request_esp_rpc(
                    {"type": "timer_set", "seconds": total_sec, "label": lbl}
                )
                if result.get("ok"):
                    await push_screen_card(
                        title=f"⏳ จับเวลา {mins} นาที {secs} วินาที",
                        content=lbl,
                        card_type="note",
                    )
            elif name == "list_alarms":
                result = await self.request_esp_rpc({"type": "alarm_list"})
            elif name == "cancel_alarm":
                result = await self.request_esp_rpc(
                    {
                        "type": "alarm_delete",
                        "id": int(args.get("id", -1)),
                        "cancel_all": bool(args.get("cancel_all", False)),
                    }
                )
            elif name == "search_web_and_show":
                q = str(args.get("query", "")).strip()
                want_img = bool(args.get("want_image", False))
                result = await search_web_for_screen(q, want_image=want_img)
            elif name == "send_to_screen":
                card = await push_screen_card(
                    title=str(args.get("title", "ข้อมูลจาก Xiaozhi")),
                    content=str(args.get("content", "")),
                    url=str(args.get("url", "")),
                    image_url=str(args.get("image_url", "")),
                    card_type=str(args.get("card_type", "")),
                )
                result = {
                    "sent_to_screen": True,
                    "screens_online": len(UI_CLIENTS),
                    "title": card["title"],
                }
            elif name == "get_system_status":
                result = await self.request_esp_rpc({"type": "get_status"})
            elif name == "set_speaker_volume":
                vol = int(args.get("volume", 75))
                result = await self.request_esp_rpc({"type": "set_volume", "volume": vol})
            elif name == "set_voice_fx":
                mode = str(args.get("mode", "normal")).strip()
                self.voice_fx.set_mode(mode)
                result = await self.request_esp_rpc({"type": "set_voice_fx", "voice_fx": self.voice_fx.mode})
                result["active_mode"] = self.voice_fx.mode
            else:
                result = {"error": f"Unknown tool: {name}"}

            responses.append(
                {
                    "id": fc_id,
                    "name": name,
                    "response": result,
                }
            )

        try:
            await self.gemini_ws.send(
                json.dumps({"toolResponse": {"functionResponses": responses}}, ensure_ascii=False)
            )
            log.info("Sent toolResponse to Gemini (%d calls)", len(responses))
        except Exception as exc:
            log.warning("Failed sending toolResponse to Gemini: %s", exc)


async def ws_handler(request: web.Request) -> web.WebSocketResponse:
    global ACTIVE_ESP_COUNT
    esp_ws = web.WebSocketResponse(heartbeat=20.0)
    await esp_ws.prepare(request)
    peer = request.remote
    log.info("ESP32 connected from %s", peer)
    ACTIVE_ESP_COUNT += 1
    await broadcast_ui({"type": "esp_status", "esp_connected": ACTIVE_ESP_COUNT > 0})

    session = GeminiBridgeSession(esp_ws)
    try:
        async for msg in esp_ws:
            if msg.type == WSMsgType.BINARY:
                await session.forward_audio_to_gemini(msg.data)
            elif msg.type == WSMsgType.TEXT:
                try:
                    payload = json.loads(msg.data)
                except json.JSONDecodeError:
                    continue
                mtype = payload.get("type")
                if mtype == "config":
                    await session.start_gemini(payload)
                elif mtype == "interrupt":
                    await session.handle_barge_in()
                elif mtype == "speech_end":
                    await session.send_audio_stream_end()
                elif mtype == "text_prompt":
                    await session.send_text_prompt(payload.get("text", ""))
                elif mtype == "status_report":
                    session.resolve_esp_rpc(payload.get("req_id", ""), payload.get("data") or {})
                elif mtype == "alarm_triggered":
                    lbl = payload.get("label", "นาฬิกาปลุก")
                    tm = payload.get("time", "")
                    await push_screen_card(
                        title=f"🔔 ถึงเวลาปลุกแล้ว! ({tm})",
                        content=f"{lbl} — กดปุ่ม BOOT บนบอร์ดเพื่อปิดเสียงปลุก",
                        card_type="note",
                    )
                elif mtype == "ping":
                    await session.send_esp_json({"type": "pong"})
            elif msg.type == WSMsgType.ERROR:
                log.warning("ESP32 WS error: %s", esp_ws.exception())
    finally:
        session.closed = True
        await session.stop_gemini()
        ACTIVE_ESP_COUNT = max(0, ACTIVE_ESP_COUNT - 1)
        await broadcast_ui({"type": "esp_status", "esp_connected": ACTIVE_ESP_COUNT > 0})
        log.info("ESP32 disconnected (%s)", peer)

    return esp_ws


async def ui_page_handler(_request: web.Request) -> web.StreamResponse:
    if UI_HTML_PATH.is_file():
        return web.FileResponse(path=UI_HTML_PATH)
    return web.Response(status=404, text="ui.html not found")


async def ws_ui_handler(request: web.Request) -> web.WebSocketResponse:
    ui_ws = web.WebSocketResponse(heartbeat=25.0)
    await ui_ws.prepare(request)
    UI_CLIENTS.add(ui_ws)
    log.info("Live Screen UI connected (%d active)", len(UI_CLIENTS))
    try:
        await ui_ws.send_str(
            json.dumps(
                {
                    "type": "init",
                    "cards": SCREEN_CARDS,
                    "esp_connected": ACTIVE_ESP_COUNT > 0,
                },
                ensure_ascii=False,
            )
        )
        async for _msg in ui_ws:
            pass
    finally:
        UI_CLIENTS.discard(ui_ws)
        log.info("Live Screen UI disconnected (%d active)", len(UI_CLIENTS))
    return ui_ws


async def clear_screen_handler(_request: web.Request) -> web.Response:
    SCREEN_CARDS.clear()
    await broadcast_ui({"type": "clear"})
    return web.json_response({"ok": True})


async def ota_handler(request: web.Request) -> web.StreamResponse:
    filename = request.match_info["filename"]
    # ป้องกัน path traversal
    safe_name = Path(filename).name
    target = OTA_DIR / safe_name
    if not target.is_file():
        return web.Response(status=404, text=f"OTA file not found: {safe_name}")
    log.info("Serving OTA firmware: %s (%d bytes)", safe_name, target.stat().st_size)
    return web.FileResponse(path=target)


async def health_handler(_request: web.Request) -> web.Response:
    ota_files = sorted(p.name for p in OTA_DIR.glob("*.bin"))
    return web.json_response(
        {
            "status": "ok",
            "lan_ip": get_lan_ip(),
            "ws_url": f"ws://{get_lan_ip()}:{BRIDGE_PORT}/ws",
            "ota_files": ota_files,
            "default_model": DEFAULT_GEMINI_MODEL,
            "has_env_api_key": bool(DEFAULT_GEMINI_API_KEY),
        }
    )


def create_app() -> web.Application:
    app = web.Application()
    app.router.add_get("/", ui_page_handler)
    app.router.add_get("/board", ui_page_handler)
    app.router.add_get("/ws", ws_handler)
    app.router.add_get("/ws-ui", ws_ui_handler)
    app.router.add_post("/api/screen/clear", clear_screen_handler)
    app.router.add_get("/ota/{filename}", ota_handler)
    app.router.add_get("/health", health_handler)
    return app


def main():
    lan_ip = get_lan_ip()
    log.info("=========================================================")
    log.info(" Xiaozhi Gemini AI Bridge & OTA Server")
    log.info(" WebSocket URL : ws://%s:%d/ws", lan_ip, BRIDGE_PORT)
    log.info(" HTTP OTA URL  : http://%s:%d/ota/firmware.bin", lan_ip, BRIDGE_PORT)
    log.info(" Health Check  : http://%s:%d/health", lan_ip, BRIDGE_PORT)
    log.info("=========================================================")
    web.run_app(create_app(), host=BRIDGE_HOST, port=BRIDGE_PORT, print=None)


if __name__ == "__main__":
    main()
