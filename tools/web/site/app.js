// IU2VTP DMR Terminal web page.
//
// - /api/status (polled every second): network, talkgroup, current caller,
//   last heard.
// - /ws (WebSocket): raw DMR AMBE+2 packets straight from the network,
//   decoded here by the same decoder as the firmware compiled to
//   WebAssembly (DMR deinterleave, mbelib, AGC).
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

poll();
