#pragma once

#include <Arduino.h>
#include <WiFi.h>
#include <WebServer.h>
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <Update.h>
#include <HTTPClient.h>
#include <HTTPUpdate.h>
#include <ArduinoJson.h>
#include <functional>

#include "board_config.h"
#include "config_manager.h"
#include "es8311_driver.h"
#include "alarm_manager.h"
#include "oled_ui.h"

// ============================================================================
// Xiaozhi-Style Board Settings & WiFi Manager Web UI (Stored in Flash PROGMEM)
// ============================================================================
static const char INDEX_HTML[] PROGMEM = R"rawliteral(
<!DOCTYPE html>
<html lang="th">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width,initial-scale=1">
<title>Bilan AI — Board Settings</title>
<style>
  :root{--bg:#0d1117;--card:#161b22;--border:#30363d;--accent:#3b82f6;--accent2:#10b981;--danger:#ef4444;--text:#e6edf3;--muted:#8b949e}
  *{box-sizing:border-box;font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif}
  body{margin:0;background:var(--bg);color:var(--text);padding:16px}
  .wrap{max-width:680px;margin:0 auto}
  header{display:flex;align-items:center;justify-content:space-between;margin-bottom:16px;padding-bottom:12px;border-bottom:1px solid var(--border)}
  header h1{margin:0;font-size:1.2rem;display:flex;align-items:center;gap:8px}
  .badge{font-size:.75rem;padding:3px 9px;border-radius:999px;background:#1f2937;color:#93c5fd;border:1px solid #1d4ed8}
  .tabs{display:flex;gap:6px;margin-bottom:14px;overflow-x:auto}
  .tab{flex:1;min-width:95px;padding:10px 8px;border:1px solid var(--border);background:var(--card);color:var(--muted);border-radius:10px;cursor:pointer;font-weight:600;font-size:.85rem;text-align:center}
  .tab.active{background:var(--accent);color:#fff;border-color:var(--accent)}
  .panel{display:none;background:var(--card);border:1px solid var(--border);border-radius:14px;padding:16px;margin-bottom:14px}
  .panel.active{display:block}
  .grid{display:grid;grid-template-columns:repeat(2,1fr);gap:10px;margin-bottom:14px}
  .stat{background:var(--bg);border:1px solid var(--border);border-radius:10px;padding:10px}
  .stat .k{font-size:.75rem;color:var(--muted)}
  .stat .v{font-size:.95rem;font-weight:600;margin-top:3px;word-break:break-all}
  label{display:block;font-size:.83rem;color:var(--muted);margin:10px 0 4px}
  input,select,textarea{width:100%;padding:10px 12px;border-radius:8px;border:1px solid var(--border);background:var(--bg);color:var(--text);font-size:.92rem}
  textarea{min-height:84px;resize:vertical}
  .row{display:flex;gap:8px;align-items:center}
  .row>*{flex:1}
  button{padding:10px 14px;border:none;border-radius:8px;font-weight:600;cursor:pointer;font-size:.9rem}
  .btn-primary{background:var(--accent);color:#fff;width:100%;margin-top:14px}
  .btn-green{background:var(--accent2);color:#fff}
  .btn-outline{background:transparent;color:var(--text);border:1px solid var(--border)}
  .btn-danger{background:var(--danger);color:#fff}
  .wifi-list{margin-top:8px;max-height:170px;overflow-y:auto;border:1px solid var(--border);border-radius:8px;display:none}
  .wifi-item{padding:9px 12px;border-bottom:1px solid var(--border);cursor:pointer;display:flex;justify-content:space-between;font-size:.88rem}
  .wifi-item:hover{background:#1f2937}
  .range-val{float:right;color:#93c5fd;font-weight:700}
  .progress{width:100%;height:14px;background:var(--bg);border:1px solid var(--border);border-radius:8px;overflow:hidden;margin-top:10px;display:none}
  .progress-bar{height:100%;width:0%;background:linear-gradient(90deg,var(--accent),var(--accent2));transition:width .2s}
  .toast{position:fixed;bottom:18px;left:50%;transform:translateX(-50%);background:#1f2937;color:#fff;padding:10px 18px;border-radius:10px;border:1px solid var(--accent);display:none;z-index:99;font-size:.88rem}
  .hint{font-size:.76rem;color:var(--muted);margin-top:4px;line-height:1.4}
  .toggle{display:flex;align-items:center;justify-content:space-between;background:var(--bg);border:1px solid var(--border);padding:10px 12px;border-radius:8px;margin-top:10px}
  .toggle input{width:auto;transform:scale(1.25)}
</style>
</head>
<body>
<div class="wrap">
  <header>
    <h1>🤖 Bilan AI</h1>
    <span class="badge" id="fwBadge">v1.6.1</span>
  </header>

  <div class="tabs">
    <div class="tab active" onclick="openTab('wifi',this)">📶 WiFi</div>
    <div class="tab" onclick="openTab('ai',this)">✨ Gemini</div>
    <div class="tab" onclick="openTab('audio',this)">🎙️ เสียง</div>
    <div class="tab" onclick="openTab('alarm',this)">⏰ ปลุก</div>
    <div class="tab" onclick="openTab('ota',this)">🚀 OTA</div>
  </div>

  <!-- TAB 1: STATUS & WIFI -->
  <div id="tab-wifi" class="panel active">
    <div class="grid">
      <div class="stat"><div class="k">สถานะ WiFi</div><div class="v" id="stWifi">-</div></div>
      <div class="stat"><div class="k">IP Address</div><div class="v" id="stIp">-</div></div>
      <div class="stat"><div class="k">Bridge Server</div><div class="v" id="stBridge">-</div></div>
      <div class="stat"><div class="k">Free RAM</div><div class="v" id="stHeap">-</div></div>
      <div class="stat"><div class="k">แบตเตอรี่</div><div class="v" id="stBat">-</div></div>
      <div class="stat"><div class="k">อุณหภูมิชิป / Uptime</div><div class="v" id="stTemp">-</div></div>
      <div class="stat" style="grid-column:span 2"><div class="k">ฮาร์ดแวร์ I2C ที่ตรวจพบ</div><div class="v" id="stI2c">-</div></div>
    </div>

    <div class="row">
      <button class="btn-outline" onclick="scanWiFi()">🔍 สแกนหา WiFi รอบๆ</button>
    </div>
    <div id="wifiList" class="wifi-list"></div>

    <label>ชื่อ WiFi (SSID)</label>
    <input id="wifiSsid" placeholder="เช่น MyHomeWiFi (2.4GHz เท่านั้น)">
    <label>รหัสผ่าน WiFi</label>
    <input id="wifiPass" type="password" placeholder="รหัสผ่าน WiFi">

    <button class="btn-primary" onclick="saveConfig(true)">💾 บันทึก WiFi และรีสตาร์ทบอร์ด</button>
  </div>

  <!-- TAB 2: GEMINI & BRIDGE -->
  <div id="tab-ai" class="panel">
    <div class="row">
      <div>
        <label>Bridge Server IP / Host</label>
        <input id="bridgeHost" placeholder="192.168.1.100">
      </div>
      <div style="max-width:110px">
        <label>Port</label>
        <input id="bridgePort" type="number" value="8765">
      </div>
    </div>
    <div class="hint">เครื่องในบ้าน: ใส่ IP เช่น <code>172.20.10.3</code> Port <code>8765</code> | Cloud (Render/Railway): ใส่โดเมน เช่น <code>xiaozhi-bridge.onrender.com</code> Port <code>443</code> (ใช้ WSS อัตโนมัติ)</div>

    <label>Gemini API Key (AI Studio)</label>
    <input id="geminiApiKey" type="password" placeholder="AIzaSy... (เว้นว่างได้หากตั้งไว้ใน .env ของ Bridge)">

    <label>Gemini Live Model</label>
    <input id="geminiModel" value="gemini-2.5-flash-native-audio-preview-12-2025">

    <label>เสียงผู้ช่วย (Voice)</label>
    <select id="geminiVoice">
      <option value="Aoede">Aoede (หญิง นุ่มนวล)</option>
      <option value="Puck">Puck (ชาย สดใส)</option>
      <option value="Charon">Charon (ชาย สุขุม)</option>
      <option value="Kore">Kore (หญิง ชัดเจน)</option>
      <option value="Fenrir">Fenrir (ชาย ทุ้มลึก)</option>
      <option value="Leda">Leda (หญิง อบอุ่น)</option>
      <option value="Orus">Orus (ชาย จริงจัง)</option>
      <option value="Zephyr">Zephyr (สดใส เป็นกันเอง)</option>
    </select>

    <label>🎭 โทนเสียง / เอฟเฟกต์ (Voice FX)</label>
    <select id="voiceEffect">
      <option value="normal">ปกติ (เสียงธรรมชาติจาก Gemini)</option>
      <option value="child">เสียงเด็กน่ารัก (โทนแหลมสดใส)</option>
      <option value="robot">เสียงหุ่นยนต์ (Sci-Fi Robot)</option>
      <option value="cute_robot">หุ่นยนต์จิ๋วเสียงเด็ก (Cute Robot)</option>
    </select>

    <label>บุคลิก / คำสั่งระบบ (System Prompt)</label>
    <textarea id="systemPrompt"></textarea>

    <button class="btn-primary" onclick="saveConfig(false)">💾 บันทึกและเชื่อมต่อใหม่ทันที</button>

    <hr style="border:none;border-top:1px solid var(--border);margin:16px 0">
    <label>💬 ทดสอบสั่งให้ Gemini พูดออกลำโพง (ไม่ต้องใช้ไมค์)</label>
    <div class="row">
      <input id="testPrompt" placeholder="เช่น สวัสดีเสี่ยวจื้อ แนะนำตัวสั้นๆ หน่อย">
      <button class="btn-green" style="max-width:120px" onclick="sendTestPrompt()">ส่งทดสอบ</button>
    </div>
  </div>

  <!-- TAB 3: AUDIO & BARGE-IN -->
  <div id="tab-audio" class="panel">
    <div class="toggle">
      <div>
        <strong>โหมดพูดได้เลยไม่ต้องกดปุ่ม (Hands-Free)</strong>
        <div class="hint">เปิดไมค์ฟังตลอดเวลา และสามารถพูดสวนเพื่อขัดจังหวะ AI ได้ทันที</div>
      </div>
      <input type="checkbox" id="handsFreeEnabled" checked>
    </div>

    <label>ระดับเสียงลำโพง <span class="range-val" id="vSpk">75%</span></label>
    <input type="range" id="speakerVolume" min="0" max="100" value="75" oninput="vSpk.textContent=this.value+'%'">

    <label>ความไวไมโครโฟน (Mic Gain) <span class="range-val" id="vMic">70%</span></label>
    <input type="range" id="micGain" min="0" max="100" value="70" oninput="vMic.textContent=this.value+'%'">

    <label>เกณฑ์ตรวจจับเสียงพูดปกติ (VAD Threshold) <span class="range-val" id="vVad">450</span></label>
    <input type="range" id="vadThreshold" min="100" max="2500" step="50" value="450" oninput="vVad.textContent=this.value">
    <div class="hint">ค่าน้อย = ไวต่อเสียงเบามากขึ้น / ค่ามาก = กรองเสียงรบกวนในห้อง</div>

    <label>เกณฑ์พูดสวนขณะ AI พูด (Barge-In Threshold) <span class="range-val" id="vBarge">3500</span></label>
    <input type="range" id="bargeInThreshold" min="800" max="10000" step="100" value="3500" oninput="vBarge.textContent=this.value">
    <div class="hint">ตั้งให้สูงกว่าเสียงลำโพงที่สะท้อนเข้าไมค์ แต่ต่ำกว่าเสียงพูดของคุณตอนพูดสวน</div>

    <div class="stat" style="margin-top:12px">
      <div class="k">ระดับเสียงไมค์ปัจจุบัน (Live RMS) — <strong id="liveRmsVal">0</strong></div>
      <div class="progress" style="display:block;margin-top:6px"><div class="progress-bar" id="liveRmsBar"></div></div>
      <div class="hint">ลองพูดหรือเปิดเสียงเพื่อดูค่า RMS จริง แล้วปรับแถบ VAD / Barge-In ด้านล่างให้พอดี</div>
    </div>

    <div class="row" style="margin-top:10px">
      <button class="btn-green" onclick="testSpeaker()">🔊 ทดสอบเสียงลำโพง (Beep)</button>
      <button class="btn-primary" style="margin-top:0" onclick="saveConfig(false)">💾 บันทึกค่าเสียงทันที</button>
    </div>
  </div>

  <!-- TAB 4: ALARM & TIMER -->
  <div id="tab-alarm" class="panel">
    <div class="grid">
      <div class="stat"><div class="k">เวลาบนบอร์ด (UTC+7)</div><div class="v" id="alNow">--:--:--</div></div>
      <div class="stat"><div class="k">จับเวลาถอยหลัง</div><div class="v" id="alTimer">ไม่มี</div></div>
    </div>

    <button id="btnStopAlarm" class="btn-danger" style="width:100%;margin-bottom:12px;display:none" onclick="stopAlarm()">🔕 หยุดเสียงปลุกทันที!</button>

    <h3 style="margin:6px 0 8px;font-size:.98rem">⏰ เพิ่มนาฬิกาปลุก (เก็บในบอร์ด ปลุกได้แม้เน็ตหลุด)</h3>
    <div class="row">
      <div style="max-width:130px">
        <label>เวลา (ชั่วโมง:นาที)</label>
        <input id="alTime" type="time" value="07:00">
      </div>
      <div>
        <label>ป้ายเตือน</label>
        <input id="alLabel" placeholder="เช่น ตื่นนอน / กินยา">
      </div>
    </div>
    <div class="toggle">
      <span>ปลุกซ้ำทุกวัน</span>
      <input type="checkbox" id="alRepeat" checked>
    </div>
    <button class="btn-primary" onclick="addAlarm()">➕ เพิ่มนาฬิกาปลุก</button>

    <div id="alarmList" style="margin-top:12px"></div>

    <hr style="border:none;border-top:1px solid var(--border);margin:16px 0">
    <h3 style="margin:0 0 8px;font-size:.98rem">⏳ ตั้งจับเวลาถอยหลังด่วน</h3>
    <div class="row">
      <button class="btn-outline" onclick="setQuickTimer(1)">1 นาที</button>
      <button class="btn-outline" onclick="setQuickTimer(5)">5 นาที</button>
      <button class="btn-outline" onclick="setQuickTimer(10)">10 นาที</button>
      <button class="btn-outline" onclick="setQuickTimer(30)">30 นาที</button>
    </div>
  </div>

  <!-- TAB 5: OTA & SYSTEM -->
  <div id="tab-ota" class="panel">
    <h3 style="margin-top:0;font-size:1rem">📦 อัปเดตเฟิร์มแวร์ผ่านไฟล์ (.bin)</h3>
    <div class="hint">ใน Arduino IDE ไปที่ <b>Sketch → Export Compiled Binary</b> แล้วเลือกไฟล์ <code>.ino.bin</code> ที่นี่</div>
    <input type="file" id="otaFile" accept=".bin" style="margin-top:8px">
    <button class="btn-primary" onclick="uploadOta()">⬆️ อัปโหลดเฟิร์มแวร์ (Web OTA)</button>
    <div class="progress" id="otaProgWrap"><div class="progress-bar" id="otaProgBar"></div></div>
    <div class="hint" id="otaStatus"></div>

    <hr style="border:none;border-top:1px solid var(--border);margin:18px 0">

    <h3 style="margin-top:0;font-size:1rem">🌐 อัปเดตเฟิร์มแวร์ผ่าน URL (HTTP OTA)</h3>
    <label>Firmware .bin URL</label>
    <input id="otaUrl" placeholder="http://192.168.1.100:8765/ota/firmware.bin">
    <button class="btn-green" style="width:100%;margin-top:10px" onclick="urlOta()">🔄 ดึงเฟิร์มแวร์จาก URL</button>

    <hr style="border:none;border-top:1px solid var(--border);margin:18px 0">

    <div class="row">
      <button class="btn-outline" onclick="doAction('/api/reboot','กำลังรีสตาร์ทบอร์ด...')">🔁 รีสตาร์ทบอร์ด</button>
      <button class="btn-danger" onclick="if(confirm('ล้างการตั้งค่าทั้งหมด?'))doAction('/api/factory-reset','ล้างค่าโรงงานและรีสตาร์ท...')">⚠️ ล้างค่าโรงงาน</button>
    </div>
  </div>
</div>

<div class="toast" id="toast"></div>

<script>
const $=id=>document.getElementById(id);
let activeTab='wifi';
function toast(msg){const t=$('toast');t.textContent=msg;t.style.display='block';setTimeout(()=>t.style.display='none',3200);}
function openTab(name,el){
  activeTab=name;
  document.querySelectorAll('.tab').forEach(x=>x.classList.remove('active'));
  document.querySelectorAll('.panel').forEach(x=>x.classList.remove('active'));
  el.classList.add('active');
  $('tab-'+name).classList.add('active');
  if(name==='alarm') loadAlarms();
}
async function loadStatus(fillInputs=false){
  try{
    const r=await fetch('/api/config');
    const d=await r.json();
    $('fwBadge').textContent='v'+d.fwVersion;
    $('stWifi').textContent=d.wifiConnected?(d.wifiSsid+' ('+d.rssi+' dBm)'):'AP Config Mode';
    $('stIp').textContent=d.ip;
    $('stBridge').textContent=d.bridgeConnected?'🟢 Connected':'🔴 Disconnected';
    $('stHeap').textContent=Math.round(d.freeHeap/1024)+' KB';
    if(d.sys){
      $('stBat').textContent=d.sys.battery_supported?(d.sys.battery_percent+'% ('+d.sys.battery_volts+'V, GPIO'+d.sys.battery_pin+')'):('ไม่พบ ('+'A0:'+d.sys.adc0_mv+' / A1:'+d.sys.adc1_mv+'mV)');
      const m=Math.floor((d.sys.uptime_sec||0)/60), s=(d.sys.uptime_sec||0)%60;
      $('stTemp').textContent=d.sys.chip_temp_c+'°C / '+m+'น. '+s+'วิ';
    }
    $('stI2c').textContent=d.i2cDevices||'-';

    if(fillInputs){
      ['wifiSsid','bridgeHost','bridgePort','geminiModel','geminiVoice','voiceEffect','systemPrompt','otaUrl'].forEach(k=>{
        if(d[k]!==undefined) $(k).value=d[k];
      });
      if(d.hasApiKey) $('geminiApiKey').placeholder='(บันทึก API Key ไว้แล้ว — พิมพ์ใหม่หากต้องการเปลี่ยน)';
      $('speakerVolume').value=d.speakerVolume; $('vSpk').textContent=d.speakerVolume+'%';
      $('micGain').value=d.micGain; $('vMic').textContent=d.micGain+'%';
      $('vadThreshold').value=d.vadThreshold; $('vVad').textContent=d.vadThreshold;
      $('bargeInThreshold').value=d.bargeInThreshold; $('vBarge').textContent=d.bargeInThreshold;
      $('handsFreeEnabled').checked=!!d.handsFreeEnabled;
    }
  }catch(e){console.error(e);}
}
async function pollLiveAudio(){
  if(activeTab!=='audio') return;
  try{
    const r=await fetch('/api/live');
    const d=await r.json();
    $('liveRmsVal').textContent=d.rms;
    const pct=Math.min(100,Math.round((d.rms/4000)*100));
    $('liveRmsBar').style.width=pct+'%';
  }catch(e){}
}
async function testSpeaker(){
  try{
    await fetch('/api/test-beep',{method:'POST'});
    toast('🔊 ส่งเสียงทดสอบออกลำโพงแล้ว');
  }catch(e){toast('ส่งคำสั่งไม่สำเร็จ');}
}
async function sendTestPrompt(){
  const txt=$('testPrompt').value.trim();
  if(!txt){toast('กรุณาพิมพ์ข้อความทดสอบก่อน');return;}
  try{
    const r=await fetch('/api/test-prompt',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({text:txt})});
    const res=await r.json();
    toast(res.message||'ส่งข้อความให้ Gemini แล้ว');
  }catch(e){toast('ส่งไม่สำเร็จ');}
}
async function scanWiFi(){
  const list=$('wifiList');
  list.style.display='block';
  list.innerHTML='<div class="wifi-item">กำลังสแกน WiFi...</div>';
  try{
    const r=await fetch('/api/scan');
    const nets=await r.json();
    list.innerHTML=nets.map(n=>`<div class="wifi-item" onclick="$('wifiSsid').value='${n.ssid.replace(/'/g,"\\'")}';toast('เลือก '+'${n.ssid.replace(/'/g,"\\'")}')"><span>${n.ssid}</span><span>${n.rssi} dBm</span></div>`).join('')||'<div class="wifi-item">ไม่พบเครือข่าย</div>';
  }catch(e){list.innerHTML='<div class="wifi-item">สแกนไม่สำเร็จ</div>';}
}
async function saveConfig(rebootAfter){
  const payload={
    wifiSsid:$('wifiSsid').value.trim(),
    wifiPass:$('wifiPass').value,
    bridgeHost:$('bridgeHost').value.trim(),
    bridgePort:parseInt($('bridgePort').value||8765,10),
    geminiApiKey:$('geminiApiKey').value.trim(),
    geminiModel:$('geminiModel').value.trim(),
    geminiVoice:$('geminiVoice').value,
    voiceEffect:$('voiceEffect').value,
    systemPrompt:$('systemPrompt').value,
    speakerVolume:parseInt($('speakerVolume').value,10),
    micGain:parseInt($('micGain').value,10),
    vadThreshold:parseInt($('vadThreshold').value,10),
    bargeInThreshold:parseInt($('bargeInThreshold').value,10),
    handsFreeEnabled:$('handsFreeEnabled').checked,
    otaUrl:$('otaUrl').value.trim(),
    reboot:rebootAfter
  };
  const r=await fetch('/api/config',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(payload)});
  const res=await r.json();
  toast(res.message||'บันทึกสำเร็จ');
  if(!rebootAfter) setTimeout(()=>loadStatus(true),800);
}
function uploadOta(){
  const f=$('otaFile').files[0];
  if(!f){toast('กรุณาเลือกไฟล์ .bin ก่อน');return;}
  const xhr=new XMLHttpRequest();
  const wrap=$('otaProgWrap');
  const bar=$('otaProgBar');
  const st=$('otaStatus');
  wrap.style.display='block'; bar.style.width='0%'; st.textContent='กำลังอัปโหลด...';
  xhr.upload.onprogress=e=>{
    if(e.lengthComputable){
      const p=Math.round((e.loaded/e.total)*100);
      bar.style.width=p+'%';
      st.textContent='อัปโหลดแล้ว '+p+'%';
    }
  };
  xhr.onload=()=>{
    if(xhr.status===200){bar.style.width='100%';st.textContent='อัปเดตสำเร็จ! บอร์ดกำลังรีสตาร์ท...';toast('OTA สำเร็จ!');}
    else{st.textContent='อัปเดตล้มเหลว: '+xhr.responseText;toast('OTA ล้มเหลว');}
  };
  xhr.onerror=()=>{st.textContent='การเชื่อมต่อขาดหาย';};
  const fd=new FormData();
  fd.append('firmware',f);
  xhr.open('POST','/api/ota/upload');
  xhr.send(fd);
}
async function urlOta(){
  const url=$('otaUrl').value.trim();
  if(!url){toast('กรุณาใส่ URL ของไฟล์ .bin');return;}
  $('otaStatus').textContent='กำลังดาวน์โหลดและแฟลชเฟิร์มแวร์จาก URL...';
  const r=await fetch('/api/ota/url',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({url})});
  const res=await r.json();
  toast(res.message||'เริ่มอัปเดต OTA แล้ว');
}
async function doAction(ep,msg){
  toast(msg);
  try{await fetch(ep,{method:'POST'});}catch(e){}
}
async function loadAlarms(){
  try{
    const r=await fetch('/api/alarms');
    const d=await r.json();
    $('alNow').textContent=d.current_time||'--:--:--';
    $('btnStopAlarm').style.display=d.ringing?'block':'none';
    if(d.timer_active){
      const m=Math.floor(d.timer_remaining_sec/60), s=d.timer_remaining_sec%60;
      $('alTimer').textContent=m+'น. '+s+'วิ ('+(d.timer_label||'')+')';
    }else{$('alTimer').textContent='ไม่มี';}
    const list=$('alarmList');
    if(!d.alarms||!d.alarms.length){
      list.innerHTML='<div class="hint">ยังไม่มีนาฬิกาปลุก (สั่งด้วยเสียงได้เลย เช่น "ตั้งปลุก 7 โมงเช้า")</div>';
      return;
    }
    list.innerHTML=d.alarms.map(a=>`<div class="toggle" style="margin-top:6px"><div><strong>${a.time}</strong> — ${a.label||'นาฬิกาปลุก'} <span class="hint">${a.repeat_daily?'(ทุกวัน)':'(ครั้งเดียว)'}</span></div><div style="display:flex;gap:6px"><button class="btn-outline" style="padding:5px 9px" onclick="toggleAlarm(${a.id})">${a.enabled?'🔔 เปิด':'🔕 ปิด'}</button><button class="btn-danger" style="padding:5px 9px" onclick="delAlarm(${a.id})">ลบ</button></div></div>`).join('');
  }catch(e){}
}
async function addAlarm(){
  const t=($('alTime').value||'07:00').split(':');
  const h=parseInt(t[0],10), m=parseInt(t[1],10);
  await fetch('/api/alarms/add',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({hour:h,minute:m,label:$('alLabel').value.trim(),repeat_daily:$('alRepeat').checked})});
  toast('ตั้งนาฬิกาปลุกแล้ว!');
  loadAlarms();
}
async function toggleAlarm(id){await fetch('/api/alarms/toggle',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({id})});loadAlarms();}
async function delAlarm(id){await fetch('/api/alarms/delete',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({id})});toast('ลบนาฬิกาปลุกแล้ว');loadAlarms();}
async function stopAlarm(){await fetch('/api/alarms/stop',{method:'POST'});toast('ปิดเสียงปลุกแล้ว');loadAlarms();}
async function setQuickTimer(mins){await fetch('/api/timer/set',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({seconds:mins*60,label:'จับเวลา '+mins+' นาที'})});toast('ตั้งจับเวลา '+mins+' นาทีแล้ว!');loadAlarms();}
loadStatus(true);
setInterval(()=>loadStatus(false), 8000);
setInterval(pollLiveAudio, 500);
setInterval(()=>{if(activeTab==='alarm')loadAlarms();}, 2000);
</script>
</body>
</html>
)rawliteral";

// ============================================================================
// WebPortal & WiFi Manager Class
// ============================================================================
class WebPortal {
public:
  WebPortal(ConfigManager& cfgMgr, ES8311Audio& audio, OledUI& oled, AlarmManager& alarmMgr)
    : server_(80), cfgMgr_(cfgMgr), audio_(audio), oled_(oled), alarmMgr_(alarmMgr) {}

  std::function<void()> onConfigUpdated;
  std::function<bool()> isBridgeConnectedFn;
  std::function<uint16_t()> getLiveRmsFn;
  std::function<bool(const String&)> onTestPromptFn;
  std::function<void(JsonObject)> fillSystemStatusFn;
  String i2cSummary = "Not scanned";

  bool isApMode() const { return apMode_; }
  String getApSsid() const { return apSsid_; }

  // เริ่มต้นเชื่อมต่อ WiFi หากไม่มีค่าหรือเชื่อมไม่ติด จะเปิด AP Captive Portal อัตโนมัติ
  bool beginWiFiOrAP() {
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setSleep(false);             // ปิด WiFi power save เพื่อลด latency เสียง
    WiFi.setTxPower(WIFI_POWER_15dBm); // ลดไฟพีค TX บน ESP32-C3 กัน WiFi หลุด/รีเซ็ตตอนต่อ SSL
    WiFi.setAutoReconnect(true);

    if (cfgMgr_.hasWiFiConfig()) {
      oled_.setState(AiState::CONNECTING, cfgMgr_.cfg.wifiSsid);
      oled_.renderNow();

      Serial.printf("[WiFi] Connecting to %s ...\n", cfgMgr_.cfg.wifiSsid.c_str());
      WiFi.begin(cfgMgr_.cfg.wifiSsid.c_str(), cfgMgr_.cfg.wifiPass.c_str());

      unsigned long startMs = millis();
      while (WiFi.status() != WL_CONNECTED && millis() - startMs < 20000) {
        delay(250);
        Serial.print(".");
      }
      Serial.println();

      if (WiFi.status() == WL_CONNECTED) {
        apMode_ = false;
        Serial.printf("[WiFi] Connected! IP: %s\n", WiFi.localIP().toString().c_str());
        if (MDNS.begin(MDNS_HOSTNAME)) {
          Serial.printf("[mDNS] http://%s.local\n", MDNS_HOSTNAME);
        }
        setupRoutes();
        server_.begin();
        return true;
      }
      Serial.println("[WiFi] Connection timed out. Falling back to AP Config Mode.");
    }

    startConfigAP();
    return false;
  }

  void startConfigAP() {
    apMode_ = true;
    WiFi.disconnect(true);
    delay(100);
    WiFi.mode(WIFI_AP_STA);

    apSsid_ = "bilan_ai";

    WiFi.softAP(apSsid_.c_str());
    delay(100);
    IPAddress apIp = WiFi.softAPIP();

    dnsServer_.start(53, "*", apIp);
    setupRoutes();
    server_.begin();

    oled_.setApInfo(apSsid_, apIp.toString());
    oled_.renderNow();

    Serial.printf("[AP] Captive Portal started: SSID=%s, IP=%s\n",
                  apSsid_.c_str(), apIp.toString().c_str());
  }

  void loop() {
    if (apMode_) {
      dnsServer_.processNextRequest();
    }
    server_.handleClient();

    if (pendingUrlOta_.length() > 0) {
      String url = pendingUrlOta_;
      pendingUrlOta_ = "";
      performHttpUrlOta(url);
    }
  }

private:
  WebServer server_;
  DNSServer dnsServer_;
  ConfigManager& cfgMgr_;
  ES8311Audio& audio_;
  OledUI& oled_;
  AlarmManager& alarmMgr_;
  bool apMode_ = false;
  String apSsid_;
  String pendingUrlOta_;
  size_t otaTotalBytes_ = 0;
  size_t otaWrittenBytes_ = 0;

  void setupRoutes() {
    server_.on("/", HTTP_GET, [this]() {
      server_.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
    });

    // Captive Portal Auto-Popup endpoints (iOS / Android / macOS / Windows)
    auto captiveRedirect = [this]() {
      if (apMode_) {
        server_.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/", true);
        server_.send(302, "text/plain", "");
      } else {
        server_.send_P(200, "text/html; charset=utf-8", INDEX_HTML);
      }
    };
    server_.on("/generate_204", HTTP_GET, captiveRedirect);
    server_.on("/hotspot-detect.html", HTTP_GET, captiveRedirect);
    server_.on("/fwlink", HTTP_GET, captiveRedirect);
    server_.onNotFound(captiveRedirect);

    // GET /api/config
    server_.on("/api/config", HTTP_GET, [this]() {
      JsonDocument doc;
      doc["fwVersion"]        = FW_VERSION;
      doc["wifiConnected"]    = (WiFi.status() == WL_CONNECTED);
      doc["wifiSsid"]         = cfgMgr_.cfg.wifiSsid;
      doc["rssi"]             = (WiFi.status() == WL_CONNECTED) ? WiFi.RSSI() : 0;
      doc["ip"]               = apMode_ ? WiFi.softAPIP().toString() : WiFi.localIP().toString();
      doc["bridgeConnected"]  = isBridgeConnectedFn ? isBridgeConnectedFn() : false;
      doc["freeHeap"]         = ESP.getFreeHeap();
      doc["i2cDevices"]       = i2cSummary;
      if (fillSystemStatusFn) {
        JsonObject sysObj = doc["sys"].to<JsonObject>();
        fillSystemStatusFn(sysObj);
      }

      doc["bridgeHost"]       = cfgMgr_.cfg.bridgeHost;
      doc["bridgePort"]       = cfgMgr_.cfg.bridgePort;
      doc["hasApiKey"]        = cfgMgr_.cfg.geminiApiKey.length() > 0;
      doc["geminiModel"]      = cfgMgr_.cfg.geminiModel;
      doc["geminiVoice"]      = cfgMgr_.cfg.geminiVoice;
      doc["voiceEffect"]      = cfgMgr_.cfg.voiceEffect;
      doc["systemPrompt"]     = cfgMgr_.cfg.systemPrompt;

      doc["speakerVolume"]    = cfgMgr_.cfg.speakerVolume;
      doc["micGain"]          = cfgMgr_.cfg.micGain;
      doc["vadThreshold"]     = cfgMgr_.cfg.vadThreshold;
      doc["bargeInThreshold"] = cfgMgr_.cfg.bargeInThreshold;
      doc["handsFreeEnabled"] = cfgMgr_.cfg.handsFreeEnabled;
      doc["otaUrl"]           = cfgMgr_.cfg.otaUrl;

      String out;
      serializeJson(doc, out);
      server_.send(200, "application/json", out);
    });

    // POST /api/config
    server_.on("/api/config", HTTP_POST, [this]() {
      JsonDocument doc;
      if (deserializeJson(doc, server_.arg("plain"))) {
        server_.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
        return;
      }

      if (doc["wifiSsid"].is<const char*>()) {
        String s = doc["wifiSsid"].as<String>();
        if (s.length() > 0) cfgMgr_.cfg.wifiSsid = s;
      }
      if (doc["wifiPass"].is<const char*>()) {
        String p = doc["wifiPass"].as<String>();
        if (p.length() > 0) cfgMgr_.cfg.wifiPass = p;
      }
      if (doc["bridgeHost"].is<const char*>()) cfgMgr_.cfg.bridgeHost = doc["bridgeHost"].as<String>();
      if (doc["bridgePort"].is<int>())         cfgMgr_.cfg.bridgePort = (uint16_t)doc["bridgePort"].as<int>();
      if (doc["geminiApiKey"].is<const char*>()) {
        String k = doc["geminiApiKey"].as<String>();
        if (k.length() > 0) cfgMgr_.cfg.geminiApiKey = k;
      }
      if (doc["geminiModel"].is<const char*>())  cfgMgr_.cfg.geminiModel = doc["geminiModel"].as<String>();
      if (doc["geminiVoice"].is<const char*>())  cfgMgr_.cfg.geminiVoice = doc["geminiVoice"].as<String>();
      if (doc["voiceEffect"].is<const char*>())  cfgMgr_.cfg.voiceEffect = doc["voiceEffect"].as<String>();
      if (doc["systemPrompt"].is<const char*>()) cfgMgr_.cfg.systemPrompt = doc["systemPrompt"].as<String>();

      if (doc["speakerVolume"].is<int>())    cfgMgr_.cfg.speakerVolume = constrain(doc["speakerVolume"].as<int>(), 0, 100);
      if (doc["micGain"].is<int>())          cfgMgr_.cfg.micGain = constrain(doc["micGain"].as<int>(), 0, 100);
      if (doc["vadThreshold"].is<int>())     cfgMgr_.cfg.vadThreshold = (uint16_t)doc["vadThreshold"].as<int>();
      if (doc["bargeInThreshold"].is<int>()) cfgMgr_.cfg.bargeInThreshold = (uint16_t)doc["bargeInThreshold"].as<int>();
      if (doc["handsFreeEnabled"].is<bool>()) cfgMgr_.cfg.handsFreeEnabled = doc["handsFreeEnabled"].as<bool>();
      if (doc["otaUrl"].is<const char*>())   cfgMgr_.cfg.otaUrl = doc["otaUrl"].as<String>();

      cfgMgr_.save();
      audio_.setSpeakerVolume(cfgMgr_.cfg.speakerVolume);
      audio_.setMicGain(cfgMgr_.cfg.micGain);

      bool reboot = doc["reboot"] | false;
      server_.send(200, "application/json",
                   reboot ? "{\"message\":\"บันทึกแล้ว กำลังรีสตาร์ทบอร์ด...\"}"
                          : "{\"message\":\"บันทึกการตั้งค่าเรียบร้อย!\"}");

      if (reboot) {
        delay(600);
        ESP.restart();
      } else if (onConfigUpdated) {
        onConfigUpdated();
      }
    });

    // GET /api/scan (WiFi Scanner)
    server_.on("/api/scan", HTTP_GET, [this]() {
      int n = WiFi.scanNetworks();
      JsonDocument doc;
      JsonArray arr = doc.to<JsonArray>();
      for (int i = 0; i < n && i < 15; ++i) {
        JsonObject o = arr.add<JsonObject>();
        o["ssid"] = WiFi.SSID(i);
        o["rssi"] = WiFi.RSSI(i);
      }
      WiFi.scanDelete();
      String out;
      serializeJson(doc, out);
      server_.send(200, "application/json", out);
    });

    // POST /api/ota/upload (Web OTA Upload .bin)
    server_.on(
      "/api/ota/upload", HTTP_POST,
      [this]() {
        bool ok = !Update.hasError();
        server_.send(ok ? 200 : 500, "text/plain", ok ? "OK" : Update.errorString());
        if (ok) {
          oled_.setOtaProgress(100, "OTA Done! Rebooting");
          delay(800);
          ESP.restart();
        } else {
          oled_.setState(AiState::ERROR_STATE, "OTA Upload Failed");
        }
      },
      [this]() {
        HTTPUpload& upload = server_.upload();
        if (upload.status == UPLOAD_FILE_START) {
          audio_.flushSpeaker();
          audio_.setAmpEnabled(false);
          otaTotalBytes_ = server_.header("Content-Length").toInt();
          otaWrittenBytes_ = 0;
          oled_.setOtaProgress(0, "Web OTA Uploading...");
          Serial.printf("[OTA] Upload start: %s\n", upload.filename.c_str());
          if (!Update.begin(UPDATE_SIZE_UNKNOWN)) {
            Update.printError(Serial);
          }
        } else if (upload.status == UPLOAD_FILE_WRITE) {
          if (Update.write(upload.buf, upload.currentSize) != upload.currentSize) {
            Update.printError(Serial);
          } else {
            otaWrittenBytes_ += upload.currentSize;
            uint8_t pct = (otaTotalBytes_ > 0)
              ? (uint8_t)min<size_t>(99, (otaWrittenBytes_ * 100) / otaTotalBytes_)
              : (uint8_t)((otaWrittenBytes_ / 8192) % 95);
            oled_.setOtaProgress(pct, "Flashing Firmware...");
          }
        } else if (upload.status == UPLOAD_FILE_END) {
          if (Update.end(true)) {
            Serial.printf("[OTA] Upload success: %u bytes\n", upload.totalSize);
          } else {
            Update.printError(Serial);
          }
        }
      }
    );

    // POST /api/ota/url (HTTP URL OTA)
    server_.on("/api/ota/url", HTTP_POST, [this]() {
      JsonDocument doc;
      if (deserializeJson(doc, server_.arg("plain")) || !doc["url"].is<const char*>()) {
        server_.send(400, "application/json", "{\"error\":\"Missing url\"}");
        return;
      }
      pendingUrlOta_ = doc["url"].as<String>();
      cfgMgr_.cfg.otaUrl = pendingUrlOta_;
      cfgMgr_.save();
      server_.send(200, "application/json", "{\"message\":\"เริ่มดึงเฟิร์มแวร์จาก URL แล้ว ดูความคืบหน้าบนจอ OLED\"}");
    });

    // GET /api/live (Live Mic RMS สำหรับจูน VAD & Barge-In)
    server_.on("/api/live", HTTP_GET, [this]() {
      uint16_t rms = getLiveRmsFn ? getLiveRmsFn() : 0;
      String out = String("{\"rms\":") + rms + "}";
      server_.send(200, "application/json", out);
    });

    // POST /api/test-beep (ทดสอบลำโพง)
    server_.on("/api/test-beep", HTTP_POST, [this]() {
      audio_.playTestChime();
      server_.send(200, "application/json", "{\"ok\":true}");
    });

    // POST /api/test-prompt (ส่งข้อความทดสอบให้ Gemini พูดตอบ)
    server_.on("/api/test-prompt", HTTP_POST, [this]() {
      JsonDocument doc;
      if (deserializeJson(doc, server_.arg("plain")) || !doc["text"].is<const char*>()) {
        server_.send(400, "application/json", "{\"message\":\"ข้อความไม่ถูกต้อง\"}");
        return;
      }
      String txt = doc["text"].as<String>();
      bool ok = onTestPromptFn ? onTestPromptFn(txt) : false;
      server_.send(ok ? 200 : 503, "application/json",
                   ok ? "{\"message\":\"ส่งให้ Gemini แล้ว รอฟังเสียงจากลำโพง!\"}"
                      : "{\"message\":\"ยังไม่ได้เชื่อมต่อ Bridge Server\"}");
    });

    // Alarm & Timer REST API
    server_.on("/api/alarms", HTTP_GET, [this]() {
      JsonDocument doc;
      alarmMgr_.fillJson(doc.to<JsonObject>());
      String out;
      serializeJson(doc, out);
      server_.send(200, "application/json", out);
    });

    server_.on("/api/alarms/add", HTTP_POST, [this]() {
      JsonDocument doc;
      if (deserializeJson(doc, server_.arg("plain"))) {
        server_.send(400, "application/json", "{\"error\":\"Invalid JSON\"}");
        return;
      }
      int h = doc["hour"] | 7;
      int m = doc["minute"] | 0;
      String lbl = doc["label"] | "นาฬิกาปลุก";
      bool rep = doc["repeat_daily"] | false;
      int id = alarmMgr_.addAlarm((uint8_t)h, (uint8_t)m, lbl, rep);
      server_.send(id >= 0 ? 200 : 400, "application/json", id >= 0 ? "{\"ok\":true}" : "{\"error\":\"Full\"}");
    });

    server_.on("/api/alarms/toggle", HTTP_POST, [this]() {
      JsonDocument doc;
      if (!deserializeJson(doc, server_.arg("plain"))) {
        alarmMgr_.toggleAlarm(doc["id"] | -1);
      }
      server_.send(200, "application/json", "{\"ok\":true}");
    });

    server_.on("/api/alarms/delete", HTTP_POST, [this]() {
      JsonDocument doc;
      if (!deserializeJson(doc, server_.arg("plain"))) {
        alarmMgr_.deleteAlarm(doc["id"] | -1);
      }
      server_.send(200, "application/json", "{\"ok\":true}");
    });

    server_.on("/api/alarms/stop", HTTP_POST, [this]() {
      alarmMgr_.stopRinging();
      audio_.flushSpeaker();
      server_.send(200, "application/json", "{\"ok\":true}");
    });

    server_.on("/api/timer/set", HTTP_POST, [this]() {
      JsonDocument doc;
      if (!deserializeJson(doc, server_.arg("plain"))) {
        uint32_t sec = doc["seconds"] | 60;
        String lbl = doc["label"] | "ครบเวลาแล้ว";
        alarmMgr_.setTimer(sec, lbl);
      }
      server_.send(200, "application/json", "{\"ok\":true}");
    });

    // POST /api/reboot
    server_.on("/api/reboot", HTTP_POST, [this]() {
      server_.send(200, "application/json", "{\"ok\":true}");
      delay(400);
      ESP.restart();
    });

    // POST /api/factory-reset
    server_.on("/api/factory-reset", HTTP_POST, [this]() {
      server_.send(200, "application/json", "{\"ok\":true}");
      cfgMgr_.factoryReset();
      delay(400);
      ESP.restart();
    });
  }

  void performHttpUrlOta(const String& url) {
    Serial.printf("[OTA] HTTP URL OTA: %s\n", url.c_str());
    audio_.flushSpeaker();
    audio_.setAmpEnabled(false);
    oled_.setOtaProgress(5, "Downloading OTA...");

    WiFiClient client;
    httpUpdate.onProgress([this](int cur, int total) {
      if (total > 0) {
        uint8_t pct = (uint8_t)((cur * 100) / total);
        oled_.setOtaProgress(pct, "HTTP OTA Updating...");
      }
    });

    t_httpUpdate_return ret = httpUpdate.update(client, url);
    if (ret == HTTP_UPDATE_FAILED) {
      Serial.printf("[OTA] HTTP_UPDATE_FAILED (%d): %s\n",
                    httpUpdate.getLastError(), httpUpdate.getLastErrorString().c_str());
      oled_.setState(AiState::ERROR_STATE, "HTTP OTA Failed");
      audio_.setAmpEnabled(true);
    }
  }
};
