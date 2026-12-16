// Checks that a WebAssembly decoder decodes exactly like the native code.
// Usage: node wasm_check.mjs <ambe.wasm> <native.pcm>
import fs from 'fs';

const [wasmPath, refPath] = process.argv.slice(2);
const { instance } = await WebAssembly.instantiate(fs.readFileSync(wasmPath), { env: {
  cosf: Math.cos, sinf: Math.sin, expf: Math.exp, powf: Math.pow, logf: Math.log, log2f: Math.log2 } });
const ex = instance.exports;
for (const name of ['memory', 'input_ptr', 'output_ptr', 'reset', 'configure_agc', 'decode_packet']) {
  if (!(name in ex)) { console.error('missing export', name); process.exit(1); }
}
ex.reset();
let st = 12345 >>> 0;
const next = () => { st ^= st << 13; st >>>= 0; st ^= st >>> 17; st ^= st << 5; st >>>= 0; return st; };
const out = [];
for (let k = 0; k < 400; ++k) {
  const inp = new Uint8Array(ex.memory.buffer, ex.input_ptr(), 27);
  for (let i = 0; i < 27; ++i) inp[i] = next() & 0xFF;
  const n = ex.decode_packet();
  out.push(...new Int16Array(ex.memory.buffer, ex.output_ptr(), n));
}
const ref = new Int16Array(new Uint8Array(fs.readFileSync(refPath)).buffer);
let maxDiff = 0, sig = 0, err = 0;
const n = Math.min(ref.length, out.length);
for (let i = 0; i < n; ++i) {
  const d = ref[i] - out[i];
  sig += ref[i] * ref[i];
  err += d * d;
  maxDiff = Math.max(maxDiff, Math.abs(d));
}
const snr = err ? 10 * Math.log10(sig / err) : Infinity;
// libm and JavaScript transcendental functions may differ in the last bit
// between platforms (amplified by synthesis and the AGC: ~74 dB on CI); a real difference in
// the decoder code drops the SNR far below this threshold.
const MIN_SNR_DB = 60;
if (ref.length !== out.length || snr < MIN_SNR_DB) {
  console.error(`WebAssembly decoder differs from the native code: SNR ${snr.toFixed(1)} dB, max diff ${maxDiff}, ${out.length}/${ref.length} samples`);
  process.exit(1);
}
console.log(`WebAssembly decoder matches the native code: ${out.length} samples, SNR ${Number.isFinite(snr) ? snr.toFixed(1) + ' dB' : 'exact'}, max diff ${maxDiff}`);
