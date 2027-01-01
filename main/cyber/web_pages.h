#pragma once

// 统一手机控制页：赛博鱼缸（热带鱼/时间天气/投喂/预览）+ 小智 AI（状态/对话/音量/亮度/OTA/配网）
namespace cyber {
namespace pages {

inline constexpr const char kIndexHtml[] = R"HTML(<!doctype html>
<html lang="zh-CN">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width,initial-scale=1,viewport-fit=cover">
<meta name="theme-color" content="#03070c">
<title>Cyber Tank × 小智 AI</title>
<style>
:root{--bg:#03070c;--panel:rgba(8,19,29,.78);--line:rgba(105,213,255,.16);--cyan:#67e8ff;--pink:#ff6ad5;--green:#7dffb2;--muted:#7e96a5;--text:#effbff}
*{box-sizing:border-box}
html,body{margin:0;min-height:100%}
body{min-height:100vh;padding:22px 14px 34px;color:var(--text);font-family:ui-sans-serif,system-ui,-apple-system,"Segoe UI","PingFang SC","Microsoft YaHei",sans-serif;background:radial-gradient(900px 520px at 86% -10%,rgba(255,80,210,.12),transparent 62%),radial-gradient(820px 520px at 6% 4%,rgba(0,130,255,.16),transparent 58%),var(--bg)}
.wrap{max-width:430px;margin:0 auto}
.card{position:relative;overflow:hidden;background:var(--panel);border:1px solid var(--line);border-radius:24px;padding:20px;margin-bottom:13px;box-shadow:0 24px 60px rgba(0,0,0,.35);backdrop-filter:blur(14px)}
.card:after{content:"";position:absolute;inset:0;background:linear-gradient(125deg,rgba(255,255,255,.07),transparent 28%);pointer-events:none}
.top{display:flex;align-items:center;justify-content:space-between;gap:12px}
.kicker{font-size:10px;letter-spacing:2.4px;color:var(--muted);text-transform:uppercase}
.pill{display:inline-flex;align-items:center;gap:6px;border:1px solid rgba(103,232,255,.25);background:rgba(103,232,255,.06);border-radius:999px;padding:6px 10px;font-size:11px;color:#bff6ff;white-space:nowrap}
.pill.warn{border-color:rgba(255,180,90,.35);background:rgba(255,180,90,.08);color:#ffe0b0}
.dot{width:6px;height:6px;border-radius:50%;background:var(--cyan);box-shadow:0 0 12px var(--cyan)}
h1{margin:14px 0 0;font-size:31px;line-height:1.05;letter-spacing:2px;color:#eaffff;text-shadow:0 0 24px rgba(103,232,255,.35)}
h1 span{color:var(--pink);text-shadow:0 0 20px rgba(255,106,213,.4)}
.sub{margin:9px 0 0;color:var(--muted);font-size:12px;letter-spacing:.4px}
.tk{display:flex;align-items:center;justify-content:space-between;gap:10px;margin-bottom:12px;font-size:13px;color:var(--muted)}
.tk b{color:#dff8ff;font-weight:600}
.wakebox{display:flex;gap:10px;align-items:center;margin-bottom:12px}
.wakeicon{width:46px;height:46px;border-radius:50%;border:1px solid rgba(255,106,213,.4);background:radial-gradient(circle at 35% 30%,rgba(255,106,213,.35),rgba(103,232,255,.08));display:flex;align-items:center;justify-content:center;font-size:20px;flex:none}
.wakebox .wake{font-size:16px;font-weight:700;color:#fff;margin:0 0 4px}
.wakebox .tip{font-size:11px;color:var(--muted);line-height:1.5;margin:0}
.micbtn{width:100%;border:1px solid rgba(255,106,213,.36);border-radius:16px;padding:15px 16px;background:linear-gradient(180deg,rgba(255,106,213,.14),rgba(255,106,213,.045));color:#ffe1fb;font:inherit;font-size:15px;font-weight:700;cursor:pointer;transition:.2s}
.micbtn.on{border-color:rgba(103,232,255,.55);background:linear-gradient(180deg,rgba(103,232,255,.16),rgba(103,232,255,.05));color:#d9fbff}
.micbtn:active{transform:scale(.985)}
.chat{margin-top:13px;border:1px solid rgba(105,213,255,.12);border-radius:16px;padding:11px 12px;background:rgba(2,10,16,.45);min-height:54px}
.bubble{font-size:12.5px;line-height:1.65;margin:4px 0;word-break:break-word;color:#d7eef7}
.bubble b{font-weight:600;color:var(--cyan);margin-right:6px}
.bubble.me b{color:var(--pink)}
.bubble.sys{color:#ffe0b0}
.bubble.sys b{color:#ffb45a}
.muted{color:var(--muted)}
.seg{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:5px;padding:5px;border:1px solid rgba(255,255,255,.055);border-radius:18px;background:rgba(255,255,255,.025)}
.segbtn{width:100%;border:0;border-radius:13px;padding:13px 6px;background:transparent;color:var(--muted);font:inherit;font-size:14px;font-weight:600;cursor:pointer;box-shadow:none;transition:.2s;white-space:nowrap}
.segbtn.on{color:#fff;background:linear-gradient(180deg,rgba(103,232,255,.13),rgba(103,232,255,.035));box-shadow:inset 0 0 0 1px rgba(103,232,255,.3),0 0 20px rgba(103,232,255,.06)}
.segbtn:active{transform:scale(.985)}
.action{width:100%;border:1px solid rgba(125,255,178,.3);border-radius:16px;padding:14px 16px;background:rgba(125,255,178,.06);color:#dcffe9;font:inherit;font-size:15px;font-weight:600;cursor:pointer;transition:.2s;margin-top:10px}
.action:hover{border-color:rgba(125,255,178,.55)}
.action:active{transform:scale(.985)}
.previewCard canvas{display:block;width:100%;max-width:240px;height:auto;aspect-ratio:1/1;margin:0 auto;border-radius:18px;border:1px solid rgba(105,213,255,.18);background:#000;box-shadow:0 0 28px rgba(103,232,255,.08)}
.hint{margin:9px 0 0;font-size:11px;color:var(--muted);line-height:1.6}
.wgrid{display:grid;grid-template-columns:1fr 1fr;gap:8px}
.wcell{border:1px solid rgba(105,213,255,.14);border-radius:14px;padding:9px 12px;background:rgba(103,232,255,.04)}
.wcell span{display:block;font-size:11px;color:var(--muted)}
.wcell b{display:block;margin-top:3px;font-size:17px;color:#eaffff}
.provincebtn{width:100%;border:1px solid rgba(105,213,255,.22);border-radius:16px;padding:13px 16px;background:rgba(103,232,255,.05);color:#c9f7ff;font:inherit;font-size:14px;font-weight:600;cursor:pointer;transition:.2s;margin-top:10px}
.provincebtn:hover{border-color:rgba(105,213,255,.45)}
.provincebtn:active{transform:scale(.985)}
.cityrow{display:flex;gap:8px;margin-top:10px}
.cityrow input{flex:1;min-width:0;margin:0}
.cityrow button{flex:none;border:1px solid rgba(125,255,178,.3);border-radius:14px;padding:0 16px;background:rgba(125,255,178,.07);color:#dcffe9;font:inherit;font-size:13px;font-weight:600;cursor:pointer;white-space:nowrap}
.cityrow button:active{transform:scale(.985)}
.chiprow{display:flex;flex-wrap:wrap;gap:7px;margin-top:10px}
.chip{flex:none;border:1px solid rgba(103,232,255,.24);border-radius:999px;padding:8px 13px;background:rgba(103,232,255,.05);color:#c9f7ff;font:inherit;font-size:12.5px;font-weight:600;cursor:pointer;transition:.2s}
.chip:hover{border-color:rgba(103,232,255,.5)}
.chip:active{transform:scale(.96)}
.ctrlrow{display:grid;grid-template-columns:repeat(4,minmax(0,1fr));gap:7px;margin-top:10px}
.ctrl{border:1px solid rgba(255,106,213,.3);border-radius:15px;padding:13px 4px;background:rgba(255,106,213,.07);color:#ffe1fb;font:inherit;font-size:15px;font-weight:700;cursor:pointer;transition:.2s;white-space:nowrap}
.ctrl:hover{border-color:rgba(255,106,213,.6)}
.ctrl:active{transform:scale(.97)}
.ctrl.wide{grid-column:span 2}
.seg3{grid-template-columns:repeat(3,minmax(0,1fr))}
.mnow{border:1px solid rgba(103,232,255,.18);border-radius:16px;padding:12px 14px;background:rgba(103,232,255,.04);margin-bottom:10px}
.mnow b{display:block;font-size:16px;color:#eaffff;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.mnow small{color:var(--muted);font-size:12px}
.mlist{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:8px;margin-top:10px}
.mbtn{width:100%;border:1px solid rgba(105,213,255,.18);border-radius:14px;padding:11px 8px;background:rgba(103,232,255,.04);color:#d9f8ff;font:inherit;font-size:13px;font-weight:600;cursor:pointer;text-align:center;transition:.2s;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}
.mbtn.on{border-color:rgba(255,106,213,.6);background:rgba(255,106,213,.12);color:#ffe1fb;box-shadow:0 0 16px rgba(255,106,213,.12)}
.danger{width:100%;border:1px solid rgba(255,90,90,.35);border-radius:16px;padding:13px 16px;background:rgba(255,70,70,.06);color:#ffd6d6;font:inherit;font-size:14px;font-weight:600;cursor:pointer;transition:.2s}
.danger:hover{border-color:rgba(255,110,110,.6)}
.danger:active{transform:scale(.985)}
.row{display:flex;gap:8px}
.row>*{flex:1;min-width:0}
.slider{margin:10px 0 2px}
.slider label{display:flex;justify-content:space-between;font-size:12px;color:var(--muted);margin-bottom:6px}
.slider label b{color:#dff8ff;font-weight:600}
input[type=range]{width:100%;accent-color:#67e8ff;height:26px}
input[type=text],input[type=url]{width:100%;border:1px solid rgba(105,213,255,.22);border-radius:14px;background:rgba(255,255,255,.035);color:var(--text);padding:12px 13px;font:inherit;font-size:13px;outline:none}
.fieldlabel{display:block;margin:4px 0 8px;color:#b7d7e2;font-size:12px}
.kv{display:flex;justify-content:space-between;gap:10px;font-size:12px;padding:6px 0;border-bottom:1px dashed rgba(105,213,255,.1);color:var(--muted)}
.kv:last-child{border-bottom:0}
.kv b{color:#dff8ff;font-weight:600;text-align:right;word-break:break-all}
.footer{display:flex;justify-content:center;align-items:center;gap:8px;color:var(--muted);font-size:11px;letter-spacing:.3px;margin-top:16px}
.footer .dot{width:5px;height:5px}
#toast{position:fixed;left:50%;bottom:26px;transform:translateX(-50%);background:#06131d;border:1px solid var(--cyan);color:var(--text);border-radius:18px;padding:10px 18px;opacity:0;transition:.25s;pointer-events:none;white-space:normal;text-align:center;line-height:1.5;max-width:calc(100vw - 36px);z-index:10}
#toast.show{opacity:1}
</style>
</head>
<body>
<div class="wrap">
  <div class="card">
    <div class="top"><span class="kicker">DESKTOP AQUARIUM × AI COMPANION</span><span class="pill" id="onlinePill"><span class="dot"></span><span id="online">连接中</span></span></div>
    <h1>CYBER TANK <span>×</span> 小智</h1>
    <p class="sub">ESP32-S3 · 1.54" 240×240 · 赛博鱼缸 + 小智语音助手</p>
  </div>

  <div class="card">
    <div class="tk"><span>小智 AI</span><b id="xzState">--</b></div>
    <div class="wakebox">
      <div class="wakeicon">🎙</div>
      <div>
        <p class="wake">唤醒词：<span id="wakeWord">小智小智</span></p>
        <p class="tip">待机时显示鱼缸；说出唤醒词后自动切到小智对话界面，对话结束回到鱼缸。</p>
      </div>
    </div>
    <button class="micbtn" id="micBtn" onclick="toggleChat()">开始对话</button>
    <div class="chat" id="chatBox">
      <div class="bubble sys"><b>系统</b><span id="sysText" class="muted">等待连接…</span></div>
      <div class="bubble me"><b>我</b><span id="userText" class="muted">--</span></div>
      <div class="bubble"><b>小智</b><span id="assistantText" class="muted">--</span></div>
    </div>
  </div>

  <div class="card previewCard" id="previewCard">
    <div class="tk"><span>实时预览</span><b id="previewState">连接中…</b></div>
    <canvas id="preview" width="120" height="120"></canvas>
    <p class="hint">预览效果（120×120 采样）；小智对话中屏幕由小智界面接管。</p>
  </div>

  <div class="card">
    <div class="tk"><span>屏幕显示</span><b id="tankState">--</b></div>
    <div class="seg seg3">
      <button id="m0" class="segbtn" onclick="setMode(0)">热带鱼缸</button>
      <button id="m1" class="segbtn" onclick="setMode(1)">时间天气</button>
      <button id="m2" class="segbtn" onclick="setMode(2)">音乐电台</button>
    </div>
    <button class="action" id="feedBtn" onclick="feed()">投喂鱼食</button>
    <p class="hint">待机时显示鱼缸 / 时间天气 / 音乐电台；说“小智小智”唤醒后自动切到小智（霓虹黑主题）。</p>
  </div>

  <div class="card" id="weatherCard">
    <div class="tk"><span>天气与定位</span><b id="wState">--</b></div>
    <div class="wgrid">
      <div class="wcell"><span>温度</span><b id="wTemp">--</b></div>
      <div class="wcell"><span>湿度</span><b id="wHum">--</b></div>
      <div class="wcell"><span>天气</span><b id="wText">--</b></div>
      <div class="wcell"><span>高 / 低</span><b id="wHiLo">--</b></div>
    </div>
    <div class="kv" style="margin-top:10px"><span>当前位置</span><b id="locName">--</b></div>
    <div class="kv"><span>定位来源</span><b id="locSource">--</b></div>
    <div class="kv"><span>经纬度</span><b id="locCoord">--</b></div>
    <button class="provincebtn" onclick="relocate()">按 IP 重新定位</button>
    <div class="chiprow" id="cityChips"></div>
    <div class="cityrow">
      <input id="cityInp" type="text" maxlength="40" placeholder="输入城市/区县，如 丹阳 / 镇江 / Zhenjiang">
      <button id="cityBtn" onclick="setCity()">设置城市</button>
    </div>
    <div class="cityrow">
      <input id="latInp" type="text" maxlength="12" inputmode="decimal" placeholder="纬度 32.05">
      <input id="lonInp" type="text" maxlength="12" inputmode="decimal" placeholder="经度 119.60">
    </div>
    <div class="cityrow">
      <input id="coordName" type="text" maxlength="20" placeholder="名称（可选，如 丹阳）">
      <button onclick="setCoords()">按坐标定位</button>
    </div>
    <p class="hint">IP 定位只到运营商出口，常被判到省会；对不上就点上面的城市，或直接填经纬度（手机地图长按可复制）。</p>
  </div>

  <div class="card" id="mediaCard">
    <div class="tk"><span>音乐 · 电台</span><b id="mediaState">已停止</b></div>
    <div class="mnow"><b id="mediaTitle">--</b><small id="mediaSub">唤醒小智时会自动停止播放</small></div>
    <div class="ctrlrow">
      <button class="ctrl" onclick="mediaStep(-1)">⏮</button>
      <button class="ctrl wide" id="mPlay" onclick="mediaToggle()">▶ 播放</button>
      <button class="ctrl" onclick="mediaStep(1)">⏭</button>
    </div>
    <div class="seg">
      <button id="mk0" class="segbtn on" onclick="setMediaKind(0)">电台</button>
      <button id="mk1" class="segbtn" onclick="setMediaKind(1)">音乐</button>
    </div>
    <div class="mlist" id="mediaList"></div>
    <div class="cityrow">
      <input id="mediaUrl" type="text" maxlength="200" placeholder="自定义音频直链 MP3 / AAC / FLAC / m3u8">
      <button id="mediaUrlBtn" onclick="playMediaUrl()">播放</button>
    </div>
    <button class="provincebtn" onclick="stopMedia()">停止播放</button>
    <p class="hint">在线电台/音乐通过 Wi-Fi 播放（央广/凤凰 HLS、轻听 64k MP3）；播放时屏幕自动切到媒体屏，唤醒小智时自动停止。</p>
  </div>

  <div class="card">
    <div class="tk"><span>小智设置</span><b id="volLabel">--</b></div>
    <div class="slider">
      <label><span>音量</span><b id="volVal">--</b></label>
      <input id="volRange" type="range" min="0" max="100" step="1" oninput="$('volVal').textContent=this.value" onchange="setVolume(this.value)">
    </div>
    <div class="slider">
      <label><span>屏幕亮度</span><b id="briVal">--</b></label>
      <input id="briRange" type="range" min="0" max="100" step="1" oninput="$('briVal').textContent=this.value" onchange="setBrightness(this.value)">
    </div>
    <label class="fieldlabel" for="otaUrl">AI / OTA 服务器地址</label>
    <div class="row">
      <input id="otaUrl" type="url" maxlength="255" placeholder="https://api.tenclass.net/xiaozhi/ota/">
      <button class="provincebtn" style="width:auto;margin:0;padding:0 14px" onclick="saveOta()">保存</button>
    </div>
    <p class="hint">留空使用固件默认服务器；修改后需重启设备生效。官方服务器请在 xiaozhi.me 绑定设备激活码（激活码会显示在屏幕和小智对话区）。</p>
    <div class="row" style="margin-top:12px">
      <button class="provincebtn" style="margin-top:0" onclick="rebootDev()">重启设备</button>
      <button class="danger" style="margin-top:0" onclick="resetWifi()">重新配网</button>
    </div>
    <p class="hint">重新配网：设备会开启 <b>CyberTank-Setup-XXXX</b> 热点（配网页面 192.168.4.1），连接后选择 2.4GHz WiFi 保存。</p>
  </div>

  <div class="card">
    <div class="tk"><span>设备信息</span><b id="ipText">--</b></div>
    <div class="kv"><span>WiFi</span><b id="wifiName">--</b></div>
    <div class="kv"><span>信号强度</span><b id="wifiRssi">--</b></div>
    <div class="kv"><span>固件版本</span><b id="verText">--</b></div>
    <div class="kv"><span>设备地址</span><b>http://cybertank.local</b></div>
    <div class="kv"><span>空闲内存</span><b id="memText">--</b></div>
  </div>

  <p class="footer"><span class="dot"></span><span>Cyber Tank × 小智 · 自动刷新</span></p>
</div>
<div id="toast"></div>
<script>
const $=id=>document.getElementById(id);
let toastTimer,previewBusy=false,previewImageData=null,previewActive=true;
let pageModeId=0,pageState=-1,volumeDragging=false,briDragging=false,otaLoaded=false,otaDirty=false;
let mediaKind=0,mediaCatalog={radio:[],music:[]},mediaCatalogLoaded=false,mediaCur={kind:-1,index:-1};

function toast(t){const e=$('toast');e.textContent=t;e.classList.add('show');clearTimeout(toastTimer);toastTimer=setTimeout(()=>e.classList.remove('show'),2400)}
function wtext(code){
  if(code===0)return '晴';
  if(code<=2)return '多云';
  if(code===3)return '阴';
  if(code===45||code===48)return '雾';
  if(code>=51&&code<=57)return '毛毛雨';
  if((code>=61&&code<=67)||(code>=80&&code<=82))return '雨';
  if((code>=71&&code<=77)||(code>=85&&code<=86))return '雪';
  if(code>=95)return '雷暴';
  return '--';
}
function stateText(s){
  switch(s){
    case 0:return '未知';case 1:return '启动中';case 2:return '配网中';case 3:return '待机';
    case 4:return '连接中';case 5:return '聆听中';case 6:return '说话中';case 7:return '通知中';
    case 8:return '升级中';case 9:return '激活中';case 10:return '音频测试';case 11:return '故障';
    default:return '--';
  }
}
async function post(url,body){return fetch(url,{method:'POST',headers:body?{'Content-Type':'application/x-www-form-urlencoded'}:undefined,body:body?new URLSearchParams(body):undefined,cache:'no-store'})}
async function toggleChat(){
  try{const r=await post('/api/xiaozhi/toggle');const j=await r.json();if(!r.ok||!j.ok)throw 0;toast(j.state===5?'已开始对话，请说话…':'已切换对话状态');refresh()}catch(e){toast('操作失败')}
}
async function feed(){
  try{const r=await post('/api/feed');const j=await r.json();toast(j.fed?('已投喂 '+j.fed+' 颗鱼食'):'水里鱼食太多了，等一下');refresh()}catch(e){toast('连接失败')}
}
async function setMode(m){
  try{const r=await fetch('/api/mode?m='+m,{cache:'no-store'});const j=await r.json();if(!r.ok)throw 0;toast('已切换到 '+j.mode);refresh()}catch(e){toast('切换失败')}
}
async function relocate(){
  toast('正在按 IP 重新定位…');
  try{
    const r=await fetch('/api/location?mode=auto',{cache:'no-store'});const j=await r.json();
    if(!r.ok||!j.ok)throw 0;
    toast('定位：'+j.name);refresh();
  }catch(e){toast('IP 定位失败，保留当前地点');refresh()}
}
// 常用城市快捷按钮：IP 定位不准时可一键切过去
const QUICK_CITIES=['丹阳','镇江','常州','南京','苏州','无锡','扬州','上海','杭州','北京'];
async function setCityName(name){
  $('cityInp').value=name;
  await setCity();
}
async function setCoords(){
  const la=parseFloat($('latInp').value),lo=parseFloat($('lonInp').value);
  if(!isFinite(la)||!isFinite(lo)||Math.abs(la)>90||Math.abs(lo)>180){toast('请填合法经纬度，如 32.05 / 119.60');return}
  const nm=$('coordName').value.trim();
  toast('正在按坐标设定位置…');
  try{
    const r=await fetch('/api/location?mode=coords&lat='+la+'&lon='+lo+'&name='+encodeURIComponent(nm),{cache:'no-store'});
    const j=await r.json();if(!r.ok||!j.ok)throw 0;
    toast('位置已设为：'+j.name+'，正在更新天气');refresh();
  }catch(e){toast('坐标设置失败（检查网络或数值）');refresh()}
}
async function mediaToggle(){
  try{
    const r=await fetch('/api/media?action=toggle',{cache:'no-store'});const j=await r.json();
    if(!r.ok||!j.ok)throw 0;
    toast(j.playing?'开始播放':'已停止播放');refresh();
  }catch(e){toast('操作失败');refresh()}
}
async function mediaStep(d){
  try{
    const r=await fetch('/api/media?action='+(d>0?'next':'prev'),{cache:'no-store'});
    const j=await r.json();if(!r.ok||!j.ok)throw 0;
    refresh();
  }catch(e){toast(d>0?'没有下一台':'没有上一台');refresh()}
}
async function setCity(){
  const q=$('cityInp').value.trim();
  if(!q){toast('请输入城市名，如 镇江 / Zhenjiang');return}
  toast('正在查找城市…');
  try{const r=await fetch('/api/location?mode=manual&city='+encodeURIComponent(q),{cache:'no-store'});const j=await r.json();if(!r.ok||!j.ok)throw 0;toast('城市已设为：'+j.name+'，正在更新天气');$('cityInp').value='';refresh()}catch(e){toast('未找到该城市，或网络失败');refresh()}
}
async function loadMediaList(){
  try{
    const r=await fetch('/api/media?action=list',{cache:'no-store'});const j=await r.json();if(!r.ok||!j.ok)throw 0;
    mediaCatalog={radio:j.radio||[],music:j.music||[]};mediaCatalogLoaded=true;renderMediaList();
  }catch(e){}
}
function renderMediaList(){
  const list=mediaCatalog[mediaKind===0?'radio':'music']||[];
  const box=$('mediaList');box.innerHTML='';
  list.forEach((it,i)=>{
    const b=document.createElement('button');b.className='mbtn';b.textContent=it.name;b.title=it.desc||it.name;
    b.dataset.kind=String(mediaKind);b.dataset.idx=String(i);
    b.onclick=()=>playMedia(mediaKind,i);
    if(mediaCur.kind===mediaKind&&mediaCur.index===i)b.classList.add('on');
    box.appendChild(b);
  });
}
function setMediaKind(k){
  mediaKind=k;$('mk0').classList.toggle('on',k===0);$('mk1').classList.toggle('on',k===1);renderMediaList();
}
async function playMedia(kind,i){
  const name=kind===0?'radio':'music';
  try{const r=await fetch('/api/media?action=play&kind='+name+'&index='+i,{cache:'no-store'});const j=await r.json();if(!r.ok||!j.ok)throw 0;toast('正在播放：'+((mediaCatalog[name]||[])[i]||{}).name);refresh()}catch(e){toast('播放启动失败，请检查网络');refresh()}
}
async function playMediaUrl(){
  const u=$('mediaUrl').value.trim();
  if(!/^https?:\/\//i.test(u)){toast('请输入 http:// 或 https:// 开头的音频流地址');return}
  const kind=mediaKind===0?'radio':'music';
  try{const r=await fetch('/api/media?action=play_url&kind='+kind+'&url='+encodeURIComponent(u),{cache:'no-store'});const j=await r.json();if(!r.ok||!j.ok)throw 0;toast('正在播放自定义链接');refresh()}catch(e){toast('链接无效或启动失败');refresh()}
}
async function stopMedia(){
  try{await fetch('/api/media?action=stop',{cache:'no-store'});toast('已停止播放');refresh()}catch(e){toast('操作失败')}
}
async function setVolume(v){
  try{const r=await post('/api/xiaozhi/volume',{v:v});const j=await r.json();if(!r.ok||!j.ok)throw 0;toast('音量已设为 '+j.volume);$('volLabel').textContent='音量 '+j.volume}catch(e){toast('设置音量失败')}
}
async function setBrightness(v){
  try{const r=await post('/api/xiaozhi/brightness',{v:v});const j=await r.json();if(!r.ok||!j.ok)throw 0;toast('亮度已设为 '+j.brightness)}catch(e){toast('设置亮度失败')}
}
async function saveOta(){
  const url=$('otaUrl').value.trim();
  if(url && !/^https?:\/\//i.test(url)){toast('请输入 http:// 或 https:// 开头的地址');return}
  try{const r=await post('/api/xiaozhi/ota_url',{url:url});const j=await r.json();if(!r.ok||!j.ok)throw 0;otaDirty=false;toast('已保存，重启后生效')}catch(e){toast('保存失败')}
}
async function rebootDev(){
  if(!confirm('确认重启设备？'))return;
  try{await post('/api/xiaozhi/reboot');toast('设备正在重启…')}catch(e){toast('操作失败')}
}
async function resetWifi(){
  if(!confirm('重新配网？设备将开启 CyberTank-Setup-XXXX 热点。'))return;
  try{const r=await post('/api/wifi/reset');const j=await r.json();if(!r.ok||!j.ok)throw 0;toast('设备正在进入配网模式，请连接 CyberTank-Setup-XXXX')}catch(e){toast('操作失败')}
}
async function refreshPreview(){
  if(document.hidden||previewBusy||!previewActive)return;
  previewBusy=true;
  try{
    const r=await fetch('/api/frame',{cache:'no-store'});
    if(!r.ok)throw 0;
    const size=parseInt(r.headers.get('X-Preview-Size')||'120',10)||120;
    const b=new Uint8Array(await r.arrayBuffer());
    if(b.length!==size*size*2)throw 0;
    const c=$('preview'),ctx=c.getContext('2d');
    if(c.width!==size||c.height!==size){c.width=size;c.height=size;previewImageData=null}
    if(!previewImageData)previewImageData=ctx.createImageData(size,size);
    const d=previewImageData.data;
    for(let i=0,j=0;i<size*size;i++,j+=2){
      const v=b[j]|(b[j+1]<<8);
      const k=i*4;
      d[k]=((v>>11)&31)*255/31|0;
      d[k+1]=((v>>5)&63)*255/63|0;
      d[k+2]=(v&31)*255/31|0;
      d[k+3]=255;
    }
    ctx.putImageData(previewImageData,0,0);
    $('previewState').textContent='实时';
  }catch(e){$('previewState').textContent='预览离线'}
  previewBusy=false;
}
function setText(id,t,empty){const e=$(id);if(!e)return;const v=(t===undefined||t===null)?'':String(t);e.textContent=v||(empty||'--');e.classList.toggle('muted',!v)}
async function refresh(){
  try{
    const r=await fetch('/api/status',{cache:'no-store'});
    if(!r.ok)throw 0;
    const j=await r.json();
    $('online').textContent='在线';
    $('onlinePill').classList.remove('warn');
    const xz=j.xiaozhi||{},tk=j.tank||{},wx=j.weather||{},wifi=j.wifi||{};
    pageState=xz.state;
    pageModeId=tk.mode;
    $('xzState').textContent=stateText(xz.state)+(xz.emotion?(' · '+xz.emotion):'');
    $('micBtn').textContent=(xz.state===5||xz.state===6||xz.state===4)?'停止对话':'开始对话';
    $('micBtn').classList.toggle('on',xz.state===5||xz.state===6||xz.state===4);
    $('sysText').textContent=xz.systemText||xz.notice||xz.status||'--';
    $('userText').textContent=xz.userText||'--';
    $('assistantText').textContent=xz.assistantText||'--';
    $('sysText').classList.toggle('muted',!(xz.systemText||xz.notice||xz.status));
    $('userText').classList.toggle('muted',!xz.userText);
    $('assistantText').classList.toggle('muted',!xz.assistantText);
    const modeNames=['热带鱼缸','时间天气','音乐电台'];
    $('tankState').textContent=tk.shown?'屏幕显示中':('等待回到'+(modeNames[tk.mode]||'鱼缸'));
    $('m0').classList.toggle('on',tk.mode===0);
    $('m1').classList.toggle('on',tk.mode===1);
    $('m2').classList.toggle('on',tk.mode===2);
    $('feedBtn').style.display=tk.mode===0?'block':'none';
    $('weatherCard').style.display='block';
    const md=j.media||{};
    mediaCur={kind:md.kind===1?0:(md.kind===2?1:-1),index:md.index};
    const mstate=md.stateName||'stopped';
    const playing=mstate==='playing';
    $('mediaState').textContent=playing?'播放中':(mstate==='connecting'?'连接中…':(mstate==='buffering'?'缓冲中…':(mstate==='error'?'播放失败':'已停止')));
    $('mediaTitle').textContent=md.title||'--';
    $('mediaSub').textContent=(md.subtitle||'')+(md.subtitle?' · ':'')+mstate;
    $('mPlay').textContent=(md.active&&mstate!=='error')?'⏸ 停止':'▶ 播放';
    if(mediaCatalogLoaded)renderMediaList();
    if(!mediaCatalogLoaded){loadMediaList()}
    $('volLabel').textContent='音量 '+xz.volume;
    if(!volumeDragging){$('volRange').value=xz.volume;$('volVal').textContent=xz.volume}
    if(!briDragging){$('briRange').value=xz.brightness;$('briVal').textContent=xz.brightness}
    if(!otaDirty&&!otaLoaded&&xz.otaUrl!==undefined){$('otaUrl').value=xz.otaUrl;otaLoaded=true}
    $('ipText').textContent=wifi.ip||'--';
    $('wifiName').textContent=wifi.ssid||'--';
    $('wifiRssi').textContent=wifi.rssi!==undefined&&wifi.rssi!==null?(wifi.rssi+' dBm'):'--';
    $('verText').textContent=xz.version||'--';
    $('memText').textContent=Math.round((j.heap||0)/1024)+' KB 内部 · '+Math.round((j.psram||0)/1024)+' KB PSRAM';
    $('locName').textContent=wx.locName||'未设置';
    $('locSource').textContent=wx.source||'--';
    $('locCoord').textContent=(wx.lat!==undefined&&wx.lon!==undefined)
      ? (Number(wx.lat).toFixed(3)+', '+Number(wx.lon).toFixed(3)) : '--';
    if(wx.weatherValid){
      $('wTemp').textContent=Math.round(wx.temp)+'°C';
      $('wHum').textContent=Math.round(wx.hum)+'%';
      $('wText').textContent=wtext(wx.code);
      $('wHiLo').textContent='H '+Math.round(wx.tmax)+'° / L '+Math.round(wx.tmin)+'°';
      $('wState').textContent=wx.weatherAge>=0?('更新于 '+wx.weatherAge+' 秒前'):'已更新';
    }else{
      $('wTemp').textContent='--';$('wHum').textContent='--';$('wText').textContent='--';$('wHiLo').textContent='--';
      $('wState').textContent=wx.locating?'定位中…':(wx.locValid?'等待天气数据':'等待 IP 定位');
    }
  }catch(e){
    $('online').textContent='离线';
    $('onlinePill').classList.add('warn');
  }
}
$('volRange').addEventListener('pointerdown',()=>volumeDragging=true);
$('volRange').addEventListener('touchstart',()=>volumeDragging=true);
$('volRange').addEventListener('pointerup',()=>setTimeout(()=>volumeDragging=false,600));
$('volRange').addEventListener('touchend',()=>setTimeout(()=>volumeDragging=false,600));
$('briRange').addEventListener('pointerdown',()=>briDragging=true);
$('briRange').addEventListener('touchstart',()=>briDragging=true);
$('briRange').addEventListener('pointerup',()=>setTimeout(()=>briDragging=false,600));
$('briRange').addEventListener('touchend',()=>setTimeout(()=>briDragging=false,600));
$('otaUrl').addEventListener('input',()=>{otaDirty=true});
$('cityInp').addEventListener('keydown',e=>{if(e.key==='Enter')setCity()});
(function initCityChips(){
  const box=$('cityChips');
  if(!box)return;
  QUICK_CITIES.forEach(c=>{
    const b=document.createElement('button');
    b.className='chip';b.textContent=c;b.onclick=()=>setCityName(c);
    box.appendChild(b);
  });
})();
setInterval(refresh,2000);
refresh();
function previewTick(){refreshPreview().finally(()=>setTimeout(previewTick,500))}
setTimeout(previewTick,500);
document.addEventListener('visibilitychange',()=>{if(!document.hidden)refreshPreview()});
</script>
</body>
</html>
)HTML";

}  // namespace pages
}  // namespace cyber
