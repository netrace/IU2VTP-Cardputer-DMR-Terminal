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
let maxDiff = ref.length === out.length ? 0 : Infinity;
for (let i = 0; i < ref.length && i < out.length; ++i) maxDiff = Math.max(maxDiff, Math.abs(ref[i] - out[i]));
// libm and JavaScript transcendental functions may differ in the last bit
// on some platforms; a real code difference is orders of magnitude larger.
const TOLERANCE = 4;
if (maxDiff > TOLERANCE) {
  console.error(`WebAssembly decoder differs from the native code (max diff ${maxDiff}, ${out.length}/${ref.length} samples)`);
  process.exit(1);
}
console.log(`WebAssembly decoder matches the native code (${out.length} samples, max diff ${maxDiff})`);
