// IU2VTP DMR Terminal web page.
//
// - /api/status (polled every second): network, talkgroup, current caller,
//   last heard.
// - /ws (WebSocket): raw DMR AMBE+2 packets straight from the network,
//   decoded here by the same decoder as the firmware compiled to
//   WebAssembly (DMR deinterleave, mbelib, AGC).
// - /api/pair, /api/networks...: DMR network settings, only after pairing
//   with the PIN shown on the Cardputer. The session token lives in
//   sessionStorage (this tab) and in the device RAM (until it restarts).
'use strict';

const $ = (id) => document.getElementById(id);
const esc = (s) => String(s ?? '').replace(/[&<>"']/g, (c) => ({
  '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;', "'": '&#39;' }[c]));

// ---------------------------------------------------------------- status

let agcKey = '';

function fmtAgo(s) {
  if (s < 5) return 'now';
  if (s < 60) return s + 's';
  if (s < 3600) return Math.floor(s / 60) + 'm';
  return Math.floor(s / 3600) + 'h';
}

function fmtDur(ms) {
  const s = Math.floor(ms / 1000);
  return Math.floor(s / 60) + ':' + String(s % 60).padStart(2, '0');
}

function render(st) {
  const state = $('state');
  state.textContent = st.call && st.call.active ? 'RX' : st.state;
  state.className = 'pill ' + (st.state === 'READY' ? 'ready'
    : ['OFFLINE', 'NO WI-FI', 'NO NETWORK'].includes(st.state) ? 'fail' : 'busy');

  const priv = st.mode === 'PRIVATE';
  $('tgnum').textContent = priv ? (st.priv || '?') : 'TG ' + st.tg;
  $('tgnum').style.color = priv ? 'var(--yellow)' : '';
  $('tgname').textContent = priv ? (st.privName || '') : (st.tgName || '');
  $('mode').textContent = priv ? 'PRIVATE' : 'GROUP';
  $('mode').className = 'pill mode ' + (priv ? 'private' : 'group');
  $('net').textContent = st.net + (priv ? ' \u00b7 listening TG ' + st.tg : '');
  $('ver').textContent = 'v' + st.v;

  const c = st.call;
  const talk = $('talk');
  if (c && c.active) {
    talk.className = 'card talk live';
    $('talklabel').textContent = (c.priv ? 'Private call' : 'TG ' + c.dst) + ' \u00b7 ' + fmtDur(c.ms);
    $('call').textContent = c.call || c.src;
    $('who').textContent = c.name || '';
    $('where').textContent = c.loc || '';
    $('talkmeta').textContent = 'DMR ID ' + c.src;
  } else {
    talk.className = 'card talk idle';
    $('talklabel').textContent = 'Now';
    $('call').textContent = st.state === 'READY' ? 'Listening' : 'Connecting...';
    $('who').textContent = '';
    $('where').textContent = '';
    $('talkmeta').textContent = '';
  }

  const list = $('heard');
  if (!st.heard || !st.heard.length) {
    list.innerHTML = '<li class="empty">Nobody heard yet</li>';
  } else {
    list.innerHTML = st.heard.map((h) => `
      <li class="${h.active ? 'live' : ''}">
        <div><span class="c">${esc(h.call || h.id)}</span><span class="n">${esc(h.name)}</span></div>
        <div class="r">${h.active ? 'LIVE' : fmtAgo(h.ago)} &middot; TG ${h.tg}</div>
        <div class="l">${esc(h.loc || 'ID ' + h.id)}</div>
      </li>`).join('');
  }

  // Use the same AGC settings as the device.
  const key = `${st.agc.on}/${st.agc.level}/${st.agc.max}`;
  if (decoder && key !== agcKey) {
    decoder.configure_agc(st.agc.on ? 1 : 0, st.agc.level, st.agc.max);
    agcKey = key;
  }
}

async function poll() {
  try {
    const r = await fetch('/api/status', { cache: 'no-store' });
    if (r.ok) render(await r.json());
  } catch (e) {
    $('state').textContent = 'OFFLINE';
    $('state').className = 'pill fail';
  }
  setTimeout(poll, 1000);
}

// ---------------------------------------------------------------- audio

const RATE = 8000;
const TARGET_LATENCY = 0.15;   // seconds of jitter buffer

let decoder = null;
let ctx = null, gain = null, ws = null, listening = false;
let nextTime = 0, packets = 0, late = 0, lastStats = 0;

async function loadDecoder() {
  const imports = { env: {
    cosf: Math.cos, sinf: Math.sin, expf: Math.exp, powf: Math.pow, logf: Math.log, log2f: Math.log2,
  } };
  const res = await fetch('ambe.wasm');
  const { instance } = await WebAssembly.instantiate(await res.arrayBuffer(), imports);
  decoder = instance.exports;
  decoder.reset();
  agcKey = '';
}

function playPacket(bytes) {
  new Uint8Array(decoder.memory.buffer, decoder.input_ptr(), 27).set(bytes);
  const n = decoder.decode_packet();
  const pcm = new Int16Array(decoder.memory.buffer, decoder.output_ptr(), n);
  const buf = ctx.createBuffer(1, n, RATE);
  const ch = buf.getChannelData(0);
  for (let i = 0; i < n; ++i) ch[i] = pcm[i] / 32768;

  const now = ctx.currentTime;
  if (nextTime < now) {                 // first packet or underrun: rebuild the buffer
    if (nextTime) ++late;
    nextTime = now + TARGET_LATENCY;
  }
  const src = ctx.createBufferSource();
  src.buffer = buf;
  src.connect(gain);
  src.start(nextTime);
  nextTime += n / RATE;
  ++packets;

  if (performance.now() - lastStats > 500) {
    lastStats = performance.now();
    const ahead = Math.max(0, (nextTime - ctx.currentTime) * 1000).toFixed(0);
    $('stats').textContent = `Buffer ${ahead} ms \u00b7 packets ${packets} \u00b7 gaps ${late}`;
  }
}

function connect() {
  ws = new WebSocket(`ws://${location.host}/ws`);
  ws.binaryType = 'arraybuffer';
  ws.onmessage = (ev) => {
    if (!(ev.data instanceof ArrayBuffer)) return;
    const b = new Uint8Array(ev.data);
    if (b[0] === 2) {                   // a new call starts: fresh decoder state
      decoder.reset();
      agcKey = '';
      nextTime = 0;
    } else if (b[0] === 1 && b.length === 28) {
      playPacket(b.subarray(1));
    }
  };
  ws.onclose = () => {
    if (listening) {
      $('stats').textContent = 'Reconnecting...';
      setTimeout(connect, 2000);
    }
  };
}

async function start() {
  try {
    if (!decoder) await loadDecoder();
    ctx = ctx || new (window.AudioContext || window.webkitAudioContext)({ latencyHint: 'interactive' });
    await ctx.resume();
    gain = gain || ctx.createGain();
    gain.connect(ctx.destination);
    gain.gain.value = $('vol').value / 100;
    listening = true;
    nextTime = 0;
    connect();
    $('listen').textContent = 'Stop';
    $('listen').className = 'stop';
    $('stats').textContent = 'Connected, waiting for audio...';
  } catch (e) {
    $('stats').textContent = 'Audio failed: ' + e.message;
  }
}

function stop() {
  listening = false;
  if (ws) ws.close();
  $('listen').textContent = 'Listen';
  $('listen').className = '';
  $('stats').textContent = 'Stopped.';
}

$('listen').onclick = () => (listening ? stop() : start());
$('vol').oninput = () => { if (gain) gain.gain.value = $('vol').value / 100; };

// ---------------------------------------------------------------- settings

let token = sessionStorage.getItem('dmrToken') || '';
let nets = [];
let editing = null;   // index being edited, -1 for a new network

function setToken(t) {
  token = t;
  if (t) sessionStorage.setItem('dmrToken', t); else sessionStorage.removeItem('dmrToken');
  $('pairbox').hidden = !!t;
  $('netbox').hidden = !t;
}

function msg(id, text, kind) {
  $(id).textContent = text || '';
  $(id).className = 'msg' + (kind ? ' ' + kind : '');
}

async function api(path, body) {
  const opt = { method: body === undefined ? 'GET' : 'POST', cache: 'no-store', headers: {} };
  if (token) opt.headers['X-Token'] = token;
  if (body !== undefined) {
    opt.headers['Content-Type'] = 'application/json';
    opt.body = JSON.stringify(body);
  }
  const r = await fetch(path, opt);
  let j = {};
  try { j = await r.json(); } catch (e) { /* not JSON */ }
  if (r.status === 401 && token) {
    setToken('');
    msg('pairmsg', 'The device forgot this browser (restart or new pairing). Pair again.', 'err');
  }
  if (!r.ok || !j.ok) throw new Error(j.error || 'HTTP ' + r.status);
  return j;
}

async function pairStart() {
  msg('pairmsg', '');
  try {
    const j = await api('/api/pair/start', {});
    $('pinrow').hidden = false;
    $('pin').value = '';
    $('pin').focus();
    msg('pairmsg', `Type the PIN shown on the Cardputer (valid ${j.ttl} s).`);
  } catch (e) {
    msg('pairmsg', e.message, 'err');
  }
}

async function pairConfirm() {
  const pin = $('pin').value.replace(/\D/g, '');
  if (pin.length !== 6) { msg('pairmsg', 'The PIN has 6 digits.', 'err'); return; }
  try {
    const j = await api('/api/pair', { pin });
    $('pinrow').hidden = true;
    msg('pairmsg', '');
    setToken(j.token);
    await loadNets();
    msg('netmsg', 'Paired.', 'ok');
  } catch (e) {
    msg('pairmsg', e.message, 'err');
  }
}

function renderNets(st) {
  $('nets').innerHTML = nets.map((n, i) => `
    <li>
      <div class="t">${esc(n.name)}${i === st.active ? '<span class="tag on">ACTIVE</span>' : ''}${n.ready ? '' : '<span class="tag inc">INCOMPLETE</span>'}</div>
      <div class="b">
        ${i === st.active || !n.ready ? '' : `<button class="small" data-act="use" data-i="${i}">Use</button>`}
        <button class="small ghost" data-act="edit" data-i="${i}">Edit</button>
        ${nets.length > 1 ? `<button class="small danger" data-act="del" data-i="${i}">Delete</button>` : ''}
      </div>
      <div class="d">${esc(n.host || 'no host')}:${n.port} &middot; ID ${n.id || '?'} &middot; ${n.hasPassword ? 'password set' : 'no password'}</div>
    </li>`).join('');
  $('netadd').hidden = nets.length >= st.max;
}

async function loadNets() {
  try {
    const st = await api('/api/networks');
    nets = st.list;
    renderNets(st);
    if (st.tx) msg('netmsg', 'Transmitting: changes to the active network wait for PTT release.', 'err');
  } catch (e) {
    if (token) msg('netmsg', e.message, 'err');
  }
}

function openForm(i) {
  editing = i;
  const n = i >= 0 ? nets[i] : { name: '', host: '', port: 54006, id: '', hasPassword: false };
  $('formtitle').textContent = i >= 0 ? 'Edit network' : 'New network';
  $('f_name').value = n.name;
  $('f_host').value = n.host;
  $('f_port').value = n.port || 54006;
  $('f_id').value = n.id || '';
  $('f_pass').value = '';
  $('f_pass').placeholder = n.hasPassword ? 'stored: leave empty to keep it' : '';
  $('netform').hidden = false;
  $('f_name').focus();
}

function closeForm() {
  editing = null;
  $('f_pass').value = '';
  $('netform').hidden = true;
}

async function saveForm(ev) {
  ev.preventDefault();
  const body = {
    index: editing,
    name: $('f_name').value.trim(),
    host: $('f_host').value.trim(),
    port: Number($('f_port').value),
    id: Number($('f_id').value || 0),
  };
  const pass = $('f_pass').value;
  if (pass) body.password = pass;   // omitted: the device keeps the stored one
  try {
    await api('/api/networks/save', body);
    closeForm();
    msg('netmsg', 'Saved on the device.', 'ok');
  } catch (e) {
    msg('netmsg', e.message, 'err');
  }
  await loadNets();
}

async function netAction(act, i) {
  try {
    if (act === 'edit') { openForm(i); return; }
    if (act === 'del') {
      if (!confirm(`Delete network "${nets[i].name}"?`)) return;
      await api('/api/networks/delete', { index: i });
      msg('netmsg', 'Deleted.', 'ok');
    } else if (act === 'use') {
      await api('/api/networks/activate', { index: i });
      msg('netmsg', `Connecting to ${nets[i].name}...`, 'ok');
    }
    closeForm();
  } catch (e) {
    msg('netmsg', e.message, 'err');
  }
  await loadNets();
}

$('pairbtn').onclick = pairStart;
$('pinok').onclick = pairConfirm;
$('pin').onkeydown = (ev) => { if (ev.key === 'Enter') pairConfirm(); };
$('netadd').onclick = () => openForm(-1);
$('f_cancel').onclick = closeForm;
$('netform').onsubmit = saveForm;
$('nets').onclick = (ev) => {
  const b = ev.target.closest('button[data-act]');
  if (b) netAction(b.dataset.act, Number(b.dataset.i));
};
$('unpair').onclick = async () => {
  try { await api('/api/unpair', {}); } catch (e) { /* forget locally anyway */ }
  closeForm();
  setToken('');
  msg('pairmsg', 'This browser is no longer paired.');
};

setToken(token);
if (token) loadNets();
poll();
