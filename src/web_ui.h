// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (c) 2026 tvjay
#pragma once

// Single-page UI served at "/". Plain HTML/CSS/JS, no external resources (works offline on the LAN).
static const char* kIndexHtml = R"HTML(<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>SDIscribe</title>
<style>
  :root { color-scheme: dark; --bg:#14161a; --card:#1d2026; --line:#2c313a; --fg:#e6e8eb; --dim:#8b93a0;
          --ok:#3fb950; --warn:#d29922; --bad:#f85149; --accent:#4c9eff; }
  * { box-sizing: border-box; }
  body { margin:0; background:var(--bg); color:var(--fg); font:15px/1.4 system-ui, sans-serif; }
  header { display:flex; flex-wrap:wrap; align-items:center; gap:14px; padding:14px 20px; border-bottom:1px solid var(--line); }
  .sys { margin-left:auto; display:flex; gap:18px; align-items:center; }
  .sys .m { display:flex; align-items:center; gap:8px; font-size:13px; color:var(--dim); }
  .sys .m .bar { width:72px; height:8px; }
  .sys .m b { font-weight:400; color:var(--fg); font-variant-numeric:tabular-nums; min-width:34px; text-align:right; }
  h1 { font-size:18px; margin:0; font-weight:600; }
  h2 { font-size:14px; margin:0 0 12px; font-weight:600; }
  h2 small { color:var(--dim); font-weight:400; margin-left:8px; }
  main { max-width:980px; margin:0 auto; padding:18px; display:grid; gap:16px; }
  .card { background:var(--card); border:1px solid var(--line); border-radius:8px; padding:16px; }
  .pill { padding:3px 10px; border-radius:99px; font-size:13px; background:#2c313a; color:var(--dim); }
  .pill.ok { background:#12331c; color:var(--ok); } .pill.bad { background:#3d1a18; color:var(--bad); }
  input[type=text] { background:#111317; color:var(--fg); border:1px solid var(--line); border-radius:6px; padding:6px 10px; font:inherit; }
  input[type=text]:focus { outline:none; border-color:var(--accent); }
  select, button { background:#262b33; color:var(--fg); border:1px solid var(--line); border-radius:6px; padding:6px 10px; font:inherit; }
  button { cursor:pointer; } button:hover { border-color:var(--accent); }
  .row { display:flex; flex-wrap:wrap; gap:12px; align-items:center; }
  .err { color:var(--bad); font-size:13px; }
  .ch { display:grid; grid-template-columns:24px 40px 1fr 62px; gap:8px; align-items:center; padding:3px 0; }
  .ch label { color:var(--dim); font-size:13px; }
  .bar { position:relative; height:12px; background:#111317; border-radius:3px; overflow:hidden; }
  .fill { position:absolute; inset:0; transform-origin:left; transform:scaleX(0); background:var(--ok); }
  .fill.hot { background:var(--warn); } .fill.clip { background:var(--bad); }
  .db { font-variant-numeric:tabular-nums; text-align:right; color:var(--dim); font-size:13px; }
  .ch.sel label { color:var(--fg); }
  .ch.mix { border-top:1px solid var(--line); margin-top:8px; padding-top:10px; }
  .quick { display:flex; flex-wrap:wrap; gap:6px; margin-top:12px; }
  #captions { min-height:150px; max-height:320px; overflow:auto; font-size:20px; line-height:1.5; }
  #captions .dim { color:var(--dim); font-size:14px; }
  .cap { padding:5px 0; border-bottom:1px solid var(--line); }
  .cap time { color:var(--dim); font-size:12px; margin-right:10px; font-variant-numeric:tabular-nums; }
  #wstat.bad { color:var(--bad); } #wstat.live { color:var(--ok); }
</style></head>
<body>
<header><h1>SDIscribe</h1><span id="status" class="pill">connecting&hellip;</span><span id="fmt" class="pill" hidden></span>
  <span class="sys">
    <span class="m" id="mcpu" hidden title="Processor load of this whole machine, all cores together"><span>CPU</span><span class="bar"><span class="fill"></span></span><b>0%</b></span>
    <span class="m" id="mgpu" hidden title="Peak load of the NVIDIA graphics card over the last 2 seconds (the card is shared with any other program using it)"><span>GPU</span><span class="bar"><span class="fill"></span></span><b>0%</b></span>
  </span></header>
<main>
  <section class="card">
    <div class="row">
      <label>Input&nbsp; <select id="dev"></select></label>
      <label>Audio&nbsp; <select id="chn"><option value="2">2 channels</option><option value="8">8 channels</option><option value="16" selected>16 channels</option></select></label>
      <span id="err" class="err"></span>
    </div>
    <div class="row" style="margin-top:12px">
      <label for="wurl" title="The machine running whisper-server. It can be this computer or another one on the network.">Whisper server&nbsp;</label>
      <input type="text" id="wurl" placeholder="host:port, e.g. 192.168.1.20:8080" spellcheck="false" autocomplete="off" style="flex:1; min-width:220px">
      <button id="wapply">Apply</button>
      <span id="wmsg" class="err"></span>
    </div>
  </section>

  <section class="card">
    <h2>Audio channels <small>tick the channels to transcribe; ticked channels are mixed together</small></h2>
    <div id="meters"></div>
    <div class="ch mix" id="mixrow"><span></span><label>Mix</label><div class="bar"><div class="fill" id="mixfill"></div></div><span class="db" id="mixdb">&ndash;&ndash;</span></div>
    <div class="quick" id="quick"></div>
    <div class="row" style="margin-top:14px">
      <label for="gain">Gain for captions</label>
      <input type="range" id="gain" min="0" max="60" step="1" value="0" style="flex:1; min-width:160px">
      <span id="gainv" class="db" style="width:64px">+0 dB</span>
    </div>
    <div class="ch" style="display:block; margin-top:4px"><small style="color:var(--dim)">Boosts the ticked channels before the Mix meter and Whisper. Raise it until the Mix meter peaks around -20 to -10 dB while someone speaks.</small></div>
  </section>

  <section class="card">
    <div class="row" style="justify-content:space-between; margin-bottom:12px">
      <h2 style="margin:0">Captions <small id="wstat">connecting&hellip;</small></h2>
      <span class="row"><button id="pause">Pause</button><button id="clear">Clear</button><button id="dl" title="Download the most recent 500 captions as a text file">Download .txt</button><button id="dlsrt" title="Download the most recent 500 captions as an SRT subtitle file. Times are the real time of day (this machine's clock), the same as the daily .srt files.">Download .srt</button><button id="dlsrt0" title="Same, but the first caption starts at 00:00:00 (for lining up with a recording that starts at the first caption)">.srt from 0</button></span>
    </div>
    <div id="captions"><div class="dim" id="caphint">Waiting for speech on the ticked channels&hellip;</div></div>
  </section>
</main>
<script>
const $ = id => document.getElementById(id);
let mask = 0, nch = 16, devBuilt = false;

function dbToScale(db) { return Math.max(0, Math.min(1, (db + 60) / 60)); }
function fillClass(db) { return db > -1 ? 'fill clip' : db > -9 ? 'fill hot' : 'fill'; }
function fmtDb(db) { return db <= -98 ? '––' : db.toFixed(1); }

// Build the 16 meter rows once.
const meters = $('meters');
for (let i = 0; i < 16; i++) {
  const row = document.createElement('div');
  row.className = 'ch'; row.id = 'row' + i;
  row.innerHTML = '<input type="checkbox" id="cb' + i + '"><label for="cb' + i + '">Ch ' + (i + 1) +
    '</label><div class="bar"><div class="fill" id="f' + i + '"></div></div><span class="db" id="d' + i + '">––</span>';
  meters.appendChild(row);
  row.querySelector('input').addEventListener('change', () => {
    let m = 0;
    for (let c = 0; c < 16; c++) if ($('cb' + c).checked) m |= (1 << c);
    setMask(m);
  });
}
const presets = [['Ch 1', 0x1], ['Ch 2', 0x2], ['1 + 2', 0x3], ['3 + 4', 0xC], ['5 + 6', 0x30], ['7 + 8', 0xC0],
  ['9 + 10', 0x300], ['11 + 12', 0xC00], ['13 + 14', 0x3000], ['15 + 16', 0xC000], ['All', 0xFFFF], ['None', 0]];
for (const [name, m] of presets) {
  const b = document.createElement('button'); b.textContent = name; b.dataset.m = m; b.onclick = () => setMask(m);
  $('quick').appendChild(b);
}
async function setMask(m) {
  mask = m; applyMask();
  await fetch('/api/select?mask=' + m, { method: 'POST' });
}
function applyMask() {
  for (let c = 0; c < 16; c++) {
    $('cb' + c).checked = !!(mask & (1 << c));
    $('row' + c).classList.toggle('sel', !!(mask & (1 << c)));
  }
}

$('gain').addEventListener('input', e => { $('gainv').textContent = '+' + e.target.value + ' dB'; });
$('gain').addEventListener('change', e => fetch('/api/gain?db=' + e.target.value, { method: 'POST' }));

$('dev').addEventListener('change', async e => {
  $('err').textContent = 'Switching input…';
  const r = await fetch('/api/device?index=' + e.target.value, { method: 'POST' });
  const j = await r.json();
  $('err').textContent = j.ok ? '' : j.error;
});

$('chn').addEventListener('change', async e => {
  $('err').textContent = 'Reopening input…';
  const r = await fetch('/api/channels?count=' + e.target.value, { method: 'POST' });
  const j = await r.json();
  $('err').textContent = j.ok ? '' : j.error;
});

// Where Whisper runs. The address is checked by the server first; if nothing answers there, offer to keep it anyway.
async function applyBackend(force) {
  const url = $('wurl').value.trim(), msg = $('wmsg');
  msg.className = 'err'; msg.style.color = ''; msg.textContent = 'Checking…';
  try {
    const r = await fetch('/api/backend?url=' + encodeURIComponent(url) + (force ? '&force=1' : ''), { method: 'POST' });
    const j = await r.json();
    if (j.ok) {
      msg.style.color = 'var(--ok)'; msg.textContent = j.warning ? 'Using it now, but ' + j.warning : 'Saved';
      $('wurl').blur();
      setTimeout(() => { if (msg.textContent.startsWith('Saved')) msg.textContent = ''; }, 3000);
    } else if (j.canForce && confirm(j.error + '\n\nUse this address anyway?')) {
      return applyBackend(true);
    } else {
      msg.textContent = j.error || 'Could not change the address';
    }
  } catch (e) { msg.textContent = 'Could not reach the captions app'; }
}
$('wapply').onclick = () => applyBackend(false);
$('wurl').addEventListener('keydown', e => { if (e.key === 'Enter') applyBackend(false); });

// CPU / GPU load meters in the header. A meter stays hidden when its value is not available (no NVIDIA GPU, not sampled yet).
function setLoad(id, v) {
  const m = $(id);
  m.hidden = v === undefined || v < 0;
  if (m.hidden) return;
  const f = m.querySelector('.fill');
  f.style.transform = 'scaleX(' + Math.min(1, v / 100) + ')';
  f.className = v >= 90 ? 'fill clip' : v >= 70 ? 'fill hot' : 'fill';
  m.querySelector('b').textContent = Math.round(v) + '%';
}

function render(s) {
  setLoad('mcpu', s.cpu); setLoad('mgpu', s.gpu);
  if (s.backend && document.activeElement !== $('wurl')) $('wurl').value = s.backend.replace(/^http:\/\//, '');
  if (document.activeElement !== $('chn')) $('chn').value = s.nch || s.channels;  // actual count once audio flows
  nch = s.nch || s.channels || 16;
  // Preset buttons that refer to channels beyond the selected count make no sense: hide them.
  document.querySelectorAll('#quick button').forEach(b => {
    const m = +b.dataset.m;
    b.style.display = (m === 0 || m === 0xFFFF || 32 - Math.clz32(m) <= nch) ? '' : 'none';
  });
  if (!devBuilt && s.devices) {
    $('dev').innerHTML = '';
    s.devices.forEach((name, i) => $('dev').add(new Option((i + 1) + ': ' + name, i)));
    devBuilt = true;
  }
  if (devBuilt && document.activeElement !== $('dev')) $('dev').value = s.device;
  if (s.mask !== undefined && document.activeElement.type !== 'checkbox' && s.mask !== mask) { mask = s.mask; applyMask(); }

  const st = $('status');
  if (s.error) { st.textContent = 'Input error'; st.className = 'pill bad'; }
  else if (s.signal) { st.textContent = 'Signal present'; st.className = 'pill ok'; }
  else { st.textContent = 'No signal'; st.className = 'pill bad'; }
  $('err').textContent = s.error || '';
  $('fmt').hidden = !s.format; $('fmt').textContent = s.format || '';

  for (let i = 0; i < 16; i++) {
    const active = i < nch, db = active ? s.levels[i] : -99;
    $('row' + i).style.display = active ? '' : 'none';  // only show the channels that are being captured
    const f = $('f' + i); f.style.transform = 'scaleX(' + dbToScale(db) + ')'; f.className = fillClass(db);
    $('d' + i).textContent = fmtDb(db);
  }
  const mf = $('mixfill'); mf.style.transform = 'scaleX(' + dbToScale(s.sel) + ')'; mf.className = fillClass(s.sel);
  $('mixdb').textContent = fmtDb(s.sel);
  if (s.gain !== undefined && document.activeElement !== $('gain')) {
    $('gain').value = s.gain; $('gainv').textContent = '+' + s.gain + ' dB';
  }
  const w = s.whisper, ws = $('wstat');
  if (w) {
    paused = !w.on; $('pause').textContent = paused ? 'Resume' : 'Pause';
    if (!w.ok) { ws.textContent = 'Whisper problem: ' + w.error; ws.className = 'bad'; }
    else if (paused) { ws.textContent = 'paused'; ws.className = ''; }
    else {
      let t = (s.backend || 'Whisper') + (w.audio ? ' · last chunk ' + (w.audio / 1000).toFixed(1) + 's took ' + (w.proc / 1000).toFixed(1) + 's' : '');
      if (w.speech) t += ' · hearing speech';
      if (w.queue) t += ' · ' + w.queue + ' queued';
      if (w.dropped) t += ' · ' + w.dropped + ' dropped (Whisper too slow)';
      ws.textContent = t; ws.className = w.dropped ? 'bad' : 'live';
    }
  }
}

const MAX_LIVE_LINES = 50;  // the live caption window shows the most recent 50 lines (logs and downloads keep everything)
let paused = false, lastCap = 0;
$('pause').onclick = () => fetch('/api/captions_enable?on=' + (paused ? 1 : 0), { method: 'POST' });
$('clear').onclick = () => { $('captions').innerHTML = ''; };
$('dl').onclick = () => { window.location = '/api/captions.txt'; };
$('dlsrt').onclick = () => { window.location = '/api/captions.srt'; };
$('dlsrt0').onclick = () => { window.location = '/api/captions.srt?zero=1'; };
async function pollCaptions() {
  try {
    const j = await (await fetch('/api/captions?since=' + lastCap)).json();
    if (j.last < lastCap) lastCap = 0;  // server restarted
    const box = $('captions');
    const atBottom = box.scrollHeight - box.scrollTop - box.clientHeight < 40;
    for (const c of j.captions) {
      const h = $('caphint'); if (h) h.remove();
      const d = document.createElement('div'); d.className = 'cap';
      const tm = document.createElement('time'); tm.textContent = new Date(c.t * 1000).toLocaleTimeString();
      d.appendChild(tm); d.appendChild(document.createTextNode(c.text));
      box.appendChild(d); lastCap = c.id;
      while (box.children.length > MAX_LIVE_LINES) box.removeChild(box.firstChild);  // scroll: drop the oldest line
    }
    if (j.captions.length && atBottom) box.scrollTop = box.scrollHeight;
  } catch (e) {}
  setTimeout(pollCaptions, 400);
}
pollCaptions();

async function init() {
  try { render(await (await fetch('/api/state')).json()); } catch (e) {}
  const es = new EventSource('/events');
  es.onmessage = e => render(JSON.parse(e.data));
  es.onerror = () => { $('status').textContent = 'Disconnected'; $('status').className = 'pill bad'; };
}
init();
</script>
</body></html>
)HTML";
