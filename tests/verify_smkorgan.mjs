// SPDX-License-Identifier: GPL-3.0-only
// Automated verification of SMKOrgan v0.3-hifi (Giubiasco Mascioni 2008 6-bit BRR 3-Sound Engine):
// Tests zero-import WASM boot, 240x240 LCD renders, earthy 2x8 RGB pad palette, all 3 Core Sounds
// across long >1.8s sustain loops, Momentary Auto-Bass Sustain Pedal (CC64), 100% MASTER soft-limiter
// headroom guard (zero hard clipping!), and outputs build/emu/giubiasco_demo.wav + LCD screenshots.
import fs from "node:fs";
import path from "node:path";

const wasmPath = path.resolve("build/emu/felucca.wasm");
const bytes = fs.readFileSync(wasmPath);
const mod = new WebAssembly.Module(bytes);
const imports = WebAssembly.Module.imports(mod);
if (imports.length !== 0) {
  throw new Error(`Expected 0 WASM imports, got ${imports.length}: ${JSON.stringify(imports)}`);
}
const { exports: ex } = new WebAssembly.Instance(mod, {});
ex._initialize();
ex.web_nor_erase();
ex.web_boot();

const FS = ex.web_sample_rate();
if (FS !== 44100) throw new Error(`Unexpected sample rate: ${FS}`);

function captureRGB565toPPM(filePath) {
  const fb = new Uint16Array(ex.memory.buffer, ex.web_screen(), 240 * 240);
  const rgb = Buffer.alloc(240 * 240 * 3);
  let nonZero = 0;
  for (let i = 0; i < 240 * 240; i++) {
    const sw = fb[i];
    const px = ((sw & 0xff) << 8) | (sw >> 8);
    const r = ((px >> 11) & 31) * 255 / 31;
    const g = ((px >> 5) & 63) * 255 / 63;
    const b = (px & 31) * 255 / 31;
    rgb[i * 3] = Math.round(r);
    rgb[i * 3 + 1] = Math.round(g);
    rgb[i * 3 + 2] = Math.round(b);
    if (px !== 0) nonZero++;
  }
  const hdr = Buffer.from("P6\n240 240\n255\n");
  fs.writeFileSync(filePath, Buffer.concat([hdr, rgb]));
  return nonZero;
}

const wavChunksL = [];
const wavChunksR = [];

function renderMs(ms, record = false) {
  let rem = Math.round(ms * FS / 1000);
  let sumSqL = 0, sumSqR = 0, sumSqDiff = 0, peak = 0, total = 0;
  while (rem > 0) {
    const n = Math.min(rem, 512);
    ex.web_render(n);
    const L = new Float32Array(ex.memory.buffer, ex.web_out_l(), n);
    const R = new Float32Array(ex.memory.buffer, ex.web_out_r(), n);
    if (record) {
      wavChunksL.push(new Float32Array(L));
      wavChunksR.push(new Float32Array(R));
    }
    for (let i = 0; i < n; i++) {
      const l = L[i], r = R[i];
      if (!Number.isFinite(l) || !Number.isFinite(r)) {
        throw new Error(`Non-finite audio sample at frame ${total + i}`);
      }
      sumSqL += l * l;
      sumSqR += r * r;
      const d = l - r;
      sumSqDiff += d * d;
      const a = Math.max(Math.abs(l), Math.abs(r));
      if (a > peak) peak = a;
    }
    total += n;
    rem -= n;
  }
  return {
    rmsL: Math.sqrt(sumSqL / Math.max(1, total)),
    rmsR: Math.sqrt(sumSqR / Math.max(1, total)),
    rmsDiff: Math.sqrt(sumSqDiff / Math.max(1, total)),
    peak,
  };
}

function sendMidi(status, d1, d2) {
  ex.web_midi(status, d1, d2);
}

function tapButton(mask) {
  ex.web_smk_buttons(mask);
  renderMs(35);
  ex.web_smk_buttons(0);
  renderMs(40);
}

function tapPad(p) {
  ex.web_smk_pad(p, 110);
  renderMs(35);
  ex.web_smk_pad(p, 0);
  renderMs(40);
}

// 1. Splash screen render check
renderMs(200);
const splashPx = captureRGB565toPPM("build/emu/screen_splash.ppm");
console.log(`Splash LCD non-black pixels: ${splashPx} / 57600`);
if (splashPx < 5000) throw new Error("Splash screen looks blank!");

// 2. Advance past 1.2s splash to HOME console (boots in Sound 1: 1 SUAVE)
renderMs(1300);
const homePx = captureRGB565toPPM("build/emu/screen_home.ppm");
console.log(`Home LCD non-black pixels:   ${homePx} / 57600 (draws=${ex.web_screen_draws()})`);
if (homePx < 8000) throw new Error("Home console screen looks blank!");

// Verify earthy RGB pad layout in Sound 1 (MAN=0, PED=0, Scene=0)
const rgb = (p) => ex.web_smk_pad_rgb(p);
console.log(
  `Pad LEDs Sound 1: MAN_SV(P0)=0x${rgb(0).toString(16)} MAN_PL(P1)=0x${rgb(1).toString(16)} ` +
  `PED_SV(P8)=0x${rgb(8).toString(16)} PED_FT(P9)=0x${rgb(9).toString(16)} ` +
  `S1(P5)=0x${rgb(5).toString(16)} S2(P6)=0x${rgb(6).toString(16)} S3(P7)=0x${rgb(7).toString(16)}`
);
if (rgb(0) === 0 || rgb(2) === 0 || rgb(8) === 0 || rgb(10) === 0) {
  throw new Error("Active division/selection pads must be lit!");
}
if (rgb(1) !== 0 || rgb(3) !== 0 || rgb(4) !== 0 || rgb(9) !== 0 || rgb(12) !== 0) {
  throw new Error("Inactive individual selection pads must be completely OFF (0x000000)!");
}
if (rgb(5) <= rgb(6) || rgb(6) === 0 || rgb(7) === 0) {
  throw new Error("Sound 1 (P5) must be vivid and inactive Sounds 2/3 (P6/P7) must remain dimly lit!");
}

// 3. Test all 3 Core Sounds (P5, P6, P7) with long >2.0s holds crossing the ~1.0s BRR-6 sustain loops!
function playSceneDemo(label, scenePad, notesCh1, holdMs = 2200, relMs = 900) {
  tapPad(scenePad);
  renderMs(60);
  for (const n of notesCh1) sendMidi(0x90, n, 100);
  const st = renderMs(holdMs, true);
  for (const n of notesCh1) sendMidi(0x80, n, 0);
  const tail = renderMs(relMs, true);
  console.log(
    `${label.padEnd(24)} | RMS L=${st.rmsL.toFixed(4)} R=${st.rmsR.toFixed(4)} Diff=${st.rmsDiff.toFixed(4)} Peak=${st.peak.toFixed(4)} | ReverbTail=${tail.rmsL.toFixed(4)}`
  );
  if (st.rmsL < 0.012 || st.rmsR < 0.012) throw new Error(`${label}: signal too quiet!`);
  if (st.peak >= 0.495) throw new Error(`${label}: DAC hard clipping detected (${st.peak} / 0.5000 FS)!`);
  if (st.rmsDiff < 0.003) throw new Error(`${label}: stereo image collapsed!`);
  if (tail.rmsL < 0.0015) throw new Error(`${label}: church reverb tail missing!`);
  return { st, tail };
}

playSceneDemo("S1 Suave (Prin+Fl)",     5, [48, 55, 60, 64, 67]);
playSceneDemo("S2 Suave + Ped Forte",   6, [48, 55, 60, 64, 67, 72]);
playSceneDemo("S3 Tutti Organo Pleno",  7, [48, 52, 55, 60, 64, 67, 72, 76]);

// 4. Test Momentary Auto-Bass Sustain Pedal (CC64) with Pedale unlatched (P10)!
tapPad(10); // Mute Pedale fixed ON -> Pedale now responds ONLY to Sustain Pedal!
renderMs(60);
if (rgb(10) !== 0) throw new Error("Expected Pad 10 (PED ON) OFF when Pedale unlatched!");

for (const n of [48, 55, 60, 64]) sendMidi(0x90, n, 100);
const noPed = renderMs(900, true);
sendMidi(0xB0, 64, 127);
const withPed = renderMs(1200, true);
if (rgb(10) === 0) throw new Error("Expected Pad 10 to light up while Sustain Pedal Auto-Bass is held!");
sendMidi(0xB0, 64, 0);
renderMs(250, true);
for (const n of [48, 55, 60, 64]) sendMidi(0x80, n, 0);
renderMs(900, true);
console.log(
  `Auto-Bass CC64 Test      | NoPed RMS=${noPed.rmsL.toFixed(4)} -> WithPed RMS=${withPed.rmsL.toFixed(4)} (Peak=${withPed.peak.toFixed(4)})`
);
if (withPed.rmsL <= noPed.rmsL * 1.03) {
  throw new Error(`Expected Auto-Bass Pedale Forte to boost energy (${noPed.rmsL} -> ${withPed.rmsL})`);
}

// Re-enable Pedale fixed ON and test 100% MASTER soft-knee limiter stress test!
tapPad(10);
renderMs(60);
captureRGB565toPPM("build/emu/screen_tutti.ppm");

// Crank K1 (MASTER encoder, index 0) to 100% and play an 8-note Organo Pleno + Pedale Forte chord!
for (let i = 0; i < 40; i++) {
  ex.web_smk_enc(0, 4);
  renderMs(5);
}
for (const n of [36, 48, 52, 55, 60, 64, 67, 72]) sendMidi(0x90, n, 127);
const stress = renderMs(1000, false);
for (const n of [36, 48, 52, 55, 60, 64, 67, 72]) sendMidi(0x80, n, 0);
renderMs(300, false);
console.log(
  `100% MASTER Limiter Test | RMS L=${stress.rmsL.toFixed(4)} Peak=${stress.peak.toFixed(4)} / 0.5000 FS`
);
if (stress.peak >= 0.495) {
  throw new Error(`100% MASTER stress test hard-clipped (${stress.peak} / 0.5000 FS)!`);
}

// Capture MIX + FX + GLO screens
tapButton(1 << 13); // PARA -> DIVISIONS/MIXER
renderMs(60);
captureRGB565toPPM("build/emu/screen_mix.ppm");

tapButton(1 << 14); // FX -> ACOUSTICS
renderMs(60);
captureRGB565toPPM("build/emu/screen_fx.ppm");

tapButton(1 << 10); // GLOBE -> GLOBAL
renderMs(60);
captureRGB565toPPM("build/emu/screen_glo.ppm");

// Write stereo 16-bit WAV demo
const totalFrames = wavChunksL.reduce((s, a) => s + a.length, 0);
const pcm = Buffer.alloc(totalFrames * 4);
let off = 0;
for (let c = 0; c < wavChunksL.length; c++) {
  const L = wavChunksL[c], R = wavChunksR[c];
  for (let i = 0; i < L.length; i++) {
    const il = Math.max(-32767, Math.min(32767, Math.round(L[i] * 32767)));
    const ir = Math.max(-32767, Math.min(32767, Math.round(R[i] * 32767)));
    pcm.writeInt16LE(il, off);
    pcm.writeInt16LE(ir, off + 2);
    off += 4;
  }
}
const wavHdr = Buffer.alloc(44);
wavHdr.write("RIFF", 0);
wavHdr.writeUInt32LE(36 + pcm.length, 4);
wavHdr.write("WAVEfmt ", 8);
wavHdr.writeUInt32LE(16, 16);
wavHdr.writeUInt16LE(1, 20);
wavHdr.writeUInt16LE(2, 22);
wavHdr.writeUInt32LE(FS, 24);
wavHdr.writeUInt32LE(FS * 4, 28);
wavHdr.writeUInt16LE(4, 32);
wavHdr.writeUInt16LE(16, 34);
wavHdr.write("data", 36);
wavHdr.writeUInt32LE(pcm.length, 40);
fs.writeFileSync("build/emu/giubiasco_demo.wav", Buffer.concat([wavHdr, pcm]));
console.log(`ALL v0.3 HI-FI BRR-6 TESTS PASSED! Wrote build/emu/giubiasco_demo.wav (${(totalFrames / FS).toFixed(1)}s stereo)`);
