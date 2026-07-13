/*
 * =============================================================================
 * FILE:        dashboard.h
 * DESCRIPTION: Full web dashboard — 7 tabs + live toast notifications.
 * =============================================================================
 *
 * Tabs: Devices | Lights | Sensors | Garage | Rooms | Scenes | Log
 *
 * API endpoints (see web_api.cpp):
 *   GET  /api/devices    GET  /api/light      POST /api/light
 *   GET  /api/sensor     POST /api/garage     GET  /api/rooms
 *   POST /api/rooms/cmd  GET  /api/scenes     GET  /api/events
 *   GET  /api/notifications
 * =============================================================================
 */

#ifndef DASHBOARD_H
#define DASHBOARD_H

static const char DASHBOARD_HTML[] = R"rawhtml(
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0">
<title>Smart Home</title>
<style>
  *{box-sizing:border-box;margin:0;padding:0}
  body{font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',sans-serif;
    background:#0f0f1a;color:#e0e0e0;min-height:100vh;padding-bottom:60px}
  .hdr{background:linear-gradient(135deg,#1a1a3e,#2a1a4e);padding:14px 20px;
    text-align:center;border-bottom:1px solid #333}
  .hdr h1{font-size:18px;color:#fff}
  .hdr .sub{font-size:11px;color:#888;margin-top:2px}
  .toast{position:fixed;top:-60px;left:50%;transform:translateX(-50%);
    min-width:280px;max-width:340px;padding:12px 16px;border-radius:10px;
    color:#fff;font-size:13px;z-index:100;transition:top 0.3s ease;
    box-shadow:0 4px 20px rgba(0,0,0,0.5)}
  .toast.show{top:12px}
  .toast.info{background:#3498db} .toast.success{background:#00cc66}
  .toast.warning{background:#f39c12} .toast.error{background:#e74c3c}
  .tabs{display:flex;overflow-x:auto;background:#1a1a2e;border-bottom:1px solid #333;
    -webkit-overflow-scrolling:touch}
  .tab{flex:0 0 auto;padding:10px 14px;font-size:12px;color:#888;cursor:pointer;
    border-bottom:2px solid transparent;white-space:nowrap}
  .tab.active{color:#7c5cff;border-bottom-color:#7c5cff}
  .panel{display:none;padding:16px} .panel.active{display:block}
  .card{background:#1a1a2e;border-radius:12px;padding:14px;margin-bottom:10px;
    border:1px solid #2a2a3e}
  .card-title{font-size:13px;color:#888;margin-bottom:6px}
  .dev-row{display:flex;justify-content:space-between;align-items:center;
    padding:8px 0;border-bottom:1px solid #222}
  .dev-row:last-child{border-bottom:none}
  .dot{display:inline-block;width:8px;height:8px;border-radius:50%;margin-right:6px}
  .dot.on{background:#00ff88} .dot.off{background:#ff4444}
  .sw{width:48px;height:26px;background:#333;border-radius:13px;position:relative;
    cursor:pointer;transition:background 0.3s;flex-shrink:0}
  .sw.on{background:#7c5cff}
  .sw::after{content:'';position:absolute;width:20px;height:20px;background:#fff;
    border-radius:50%;top:3px;left:3px;transition:transform 0.3s}
  .sw.on::after{transform:translateX(22px)}
  input[type=range]{width:100%;-webkit-appearance:none;height:6px;background:#333;
    border-radius:3px;outline:none;margin:8px 0}
  input[type=range]::-webkit-slider-thumb{-webkit-appearance:none;width:20px;
    height:20px;background:#7c5cff;border-radius:50%;cursor:pointer}
  .big{font-size:36px;font-weight:300;color:#fff;text-align:center;padding:6px 0}
  .big .u{font-size:18px;color:#888}
  .btn-row{display:flex;gap:8px}
  .btn{flex:1;padding:12px;border:none;border-radius:10px;font-size:13px;
    font-weight:600;cursor:pointer;color:#fff}
  .btn:active{transform:scale(0.96)}
  .btn-g{background:#2d7d46} .btn-y{background:#b8860b}
  .btn-r{background:#c0392b} .btn-p{background:#7c5cff}
  .room-hdr{display:flex;justify-content:space-between;align-items:center;margin-bottom:8px}
  .room-name{font-size:15px;color:#fff}
  .log-row{padding:6px 0;border-bottom:1px solid #1a1a2e;font-size:12px}
  .log-time{color:#555;margin-right:8px;font-family:monospace}
  .log-sev{display:inline-block;width:44px;font-weight:600;font-size:10px}
  .log-sev.INFO{color:#3498db} .log-sev.WARN{color:#f39c12}
  .log-sev.ERROR{color:#e74c3c} .log-sev.ALERT{color:#ff0066}
  .scene-row{padding:8px 0;border-bottom:1px solid #222}
  .scene-name{font-size:14px;color:#fff}
  .scene-rule{font-size:11px;color:#888;margin-top:2px}
  .badge{display:inline-block;padding:2px 8px;border-radius:4px;font-size:10px;font-weight:600}
  .badge.active{background:#2d7d46;color:#fff}
  .badge.fired{background:#f39c12;color:#000}
</style>
</head>
<body>
<div class="hdr"><h1>Smart Home</h1><div class="sub" id="st">Connecting...</div></div>
<div class="toast" id="toast"></div>
<div class="tabs">
  <div class="tab active" onclick="T(0)">Devices</div>
  <div class="tab" onclick="T(1)">Lights</div>
  <div class="tab" onclick="T(2)">Sensors</div>
  <div class="tab" onclick="T(3)">Garage</div>
  <div class="tab" onclick="T(4)">Rooms</div>
  <div class="tab" onclick="T(5)">Scenes</div>
  <div class="tab" onclick="T(6)">Log</div>
</div>
<div class="panel active" id="p0"><div class="card"><div class="card-title">Network Devices</div><div id="dl">Loading...</div></div></div>
<div class="panel" id="p1"><div class="card"><div class="card-title" id="ln">Light</div><div style="display:flex;justify-content:space-between;align-items:center;margin-bottom:12px"><span>Power</span><div class="sw" id="lsw" onclick="tL()"></div></div><div style="display:flex;justify-content:space-between"><span>Brightness</span><span id="bv">100%</span></div><input type="range" id="bs" min="0" max="255" value="255" oninput="oB(this.value)"></div></div>
<div class="panel" id="p2"><div class="card"><div class="card-title" id="sn">Sensor</div><div class="big" id="tv">--<span class="u"> °C</span></div></div><div class="card"><div class="card-title">Humidity</div><div class="big" id="hv">--<span class="u"> %</span></div></div></div>
<div class="panel" id="p3"><div class="card"><div class="card-title">Garage Door</div><p id="gs" style="margin-bottom:12px;color:#888">Unknown</p><div class="btn-row"><button class="btn btn-g" onclick="G('open')">&#9650; Open</button><button class="btn btn-y" onclick="G('stop')">&#9646;&#9646; Stop</button><button class="btn btn-r" onclick="G('close')">&#9660; Close</button></div></div></div>
<div class="panel" id="p4"><div id="rl">Loading rooms...</div></div>
<div class="panel" id="p5"><div class="card"><div class="card-title">Automation Rules</div><div id="sl">Loading...</div></div></div>
<div class="panel" id="p6"><div class="card"><div class="card-title">Event History</div><div id="el">Loading...</div></div></div>
<script>
let lOn=0,lNt=0;
function T(n){document.querySelectorAll('.tab').forEach((t,i)=>t.classList.toggle('active',i===n));document.querySelectorAll('.panel').forEach((p,i)=>p.classList.toggle('active',i===n))}
async function J(u,o){try{return await(await fetch(u,o)).json()}catch(e){return null}}
function toast(m,t){const e=document.getElementById('toast');e.textContent=m;e.className='toast '+t+' show';setTimeout(()=>e.classList.remove('show'),3500)}

async function pD(){const d=await J('/api/devices');if(!d)return;const e=document.getElementById('dl');if(!d.devices||!d.devices.length){e.innerHTML='<p style="color:#666">No devices</p>';return}e.innerHTML=d.devices.map(v=>`<div class="dev-row"><div><div style="font-size:13px"><span class="dot ${v.online?'on':'off'}"></span>${v.name}</div><div style="font-size:11px;color:#666">${v.role}</div></div><div style="font-size:10px;color:#444;font-family:monospace">${v.mac}</div></div>`).join('');document.getElementById('st').textContent=d.devices.filter(v=>v.online).length+' online'}
async function pL(){const d=await J('/api/light');if(!d)return;lOn=d.on;document.getElementById('lsw').classList.toggle('on',lOn);document.getElementById('bs').value=d.level;document.getElementById('bv').textContent=Math.round(d.level/255*100)+'%';if(d.name)document.getElementById('ln').textContent=d.name}
async function tL(){await J('/api/light',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({cmd:'toggle'})});setTimeout(pL,200)}
let bT;function oB(v){document.getElementById('bv').textContent=Math.round(v/255*100)+'%';clearTimeout(bT);bT=setTimeout(async()=>{await J('/api/light',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({cmd:'level',value:parseInt(v)})})},150)}
async function pS(){const d=await J('/api/sensor');if(!d)return;document.getElementById('tv').innerHTML=d.temp.toFixed(1)+'<span class="u"> °C</span>';document.getElementById('hv').innerHTML=d.humidity.toFixed(1)+'<span class="u"> %</span>';if(d.name)document.getElementById('sn').textContent=d.name}
async function G(c){await J('/api/garage',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({cmd:c})})}
async function pR(){const d=await J('/api/rooms');if(!d||!d.rooms)return;const e=document.getElementById('rl');if(!d.rooms.length){e.innerHTML='<div class="card"><p style="color:#666">No rooms</p></div>';return}e.innerHTML=d.rooms.map(r=>`<div class="card"><div class="room-hdr"><div class="room-name">${r.name}</div><div class="btn-row" style="gap:4px"><button class="btn btn-p" style="padding:6px 12px;font-size:11px" onclick="RC(${r.id},'on')">All ON</button><button class="btn btn-r" style="padding:6px 12px;font-size:11px" onclick="RC(${r.id},'off')">All OFF</button></div></div><div style="font-size:12px;color:#888">${r.devices.map(d=>'<span class="dot '+(d.online?'on':'off')+'"></span>'+d.name).join(' &nbsp; ')}</div></div>`).join('')}
async function RC(id,c){await J('/api/rooms/cmd',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify({room:id,cmd:c})})}
async function pSc(){const d=await J('/api/scenes');if(!d||!d.rules)return;const e=document.getElementById('sl');if(!d.rules.length){e.innerHTML='<p style="color:#666">No rules</p>';return}e.innerHTML=d.rules.map(r=>`<div class="scene-row"><div style="display:flex;justify-content:space-between;align-items:center"><span class="scene-name">${r.name}</span><span class="badge ${r.fired?'fired':'active'}">${r.fired?'FIRED':'ACTIVE'}</span></div><div class="scene-rule">${r.condition} → ${r.action}</div></div>`).join('')}
async function pE(){const d=await J('/api/events');if(!d||!d.events)return;const e=document.getElementById('el');if(!d.events.length){e.innerHTML='<p style="color:#666">No events</p>';return}e.innerHTML=d.events.slice(0,30).map(v=>{const s=Math.floor(v.t/1000),m=Math.floor(s/60),h=Math.floor(m/60);const ts=h>0?h+'h':m>0?m+'m':s+'s';return`<div class="log-row"><span class="log-time">${ts}</span><span class="log-sev ${v.sev}">${v.sev}</span> <span>${v.msg}</span></div>`}).join('')}
async function pN(){const d=await J('/api/notifications');if(!d||!d.items)return;for(const n of d.items){if(n.t>lNt){toast(n.msg,n.type);lNt=n.t}}}
function poll(){pD();pL();pS();pR();pSc();pE();pN()}
poll();setInterval(poll,2000);
</script>
</body>
</html>
)rawhtml";

#endif // DASHBOARD_H
