// SPDX-License-Identifier: GPL-3.0-only
// Test of sim/wt-panel.js against tools/gen_wt.py (Kris 7 Dec 2026, wavetables A2): the page must build the same
// waves the generator builds, so what is auditioned is what a factory build plays.
//   node sim/wt-panel-test.mjs [wav ...]      (from the repo root; python3 + numpy; default: the WAVs below if present)
// Checks: WAV reading (16 / 24-bit PCM and float, written here; plus the given files) frame for frame; the `@` picks
// against gen_wt.pick; every picked wave's 576 samples against gen_wt.levels (allowed: 0 differences); the default pick.
import { readWav, pick, defaultPick, levels, buildBank, bankName, SPF, wave0, gram, bestPickFrom, pickErrors, pickText, WT_FLASH, WAVE_BYTES } from './wt-panel.js';
import { execFileSync } from 'node:child_process';
import { writeFileSync, readFileSync, existsSync, mkdtempSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

let checks = 0, fails = 0;
const check = (ok, msg) => { checks++; if (!ok) { fails++; console.log('FAIL', msg); } };
const tmp = mkdtempSync(join(tmpdir(), 'wtp-'));

// gen_wt.py's own answer: the picked waves of a file as int16 (raw), and its frame count
function ref(path, spec) {
  const out = join(tmp, 'ref.bin');
  const py = `import sys, numpy as np; sys.path.insert(0, 'tools'); import gen_wt
fr, fl = gen_wt.read_wav(sys.argv[1]); idx = gen_wt.pick(sys.argv[2], len(fr), 'test', fr)
np.concatenate([np.concatenate(gen_wt.levels(fr[i])) for i in idx]).astype('<i2').tofile(sys.argv[3]); print(len(fr), fl)`;
  const [nf, fl] = execFileSync('python3', ['-c', py, path, spec, out]).toString().trim().split(' ').map(Number);
  return { nf, fl, data: new Int16Array(Uint8Array.from(readFileSync(out)).buffer) };
}
function pyPick(spec, nf) {
  const py = `import sys, json; sys.path.insert(0, 'tools'); import gen_wt
gen_wt.fail = lambda m: (_ for _ in ()).throw(ValueError(m))
try: print(json.dumps(gen_wt.pick(sys.argv[1], int(sys.argv[2]), 'test')))
except ValueError: print('null')`;
  return JSON.parse(execFileSync('python3', ['-c', py, spec, String(nf)]).toString());
}
function jsPick(spec, nf) { try { return pick(spec, nf); } catch { return null; } }

// a test WAV: one cycle (or frames, with a clm chunk) of a bright saw-ish wave, in the given format
function makeWav(fmtTag, bits, ch, frames, flen, clm) {
  const n = frames * flen, bps = bits / 8, dataLen = n * ch * bps;
  const clmBody = clm ? new TextEncoder().encode(`<!>${flen} 10000000 wavetable (test)`) : null;
  const parts = 12 + 8 + 16 + (clmBody ? 8 + clmBody.length + (clmBody.length & 1) : 0) + 8 + dataLen;
  const b = new DataView(new ArrayBuffer(parts));
  let o = 0;
  const str = (s) => { for (const c of s) b.setUint8(o++, c.charCodeAt(0)); };
  str('RIFF'); b.setUint32(o, parts - 8, true); o += 4; str('WAVE');
  str('fmt '); b.setUint32(o, 16, true); o += 4;
  b.setUint16(o, fmtTag, true); b.setUint16(o + 2, ch, true); b.setUint32(o + 4, 44100, true);
  b.setUint32(o + 8, 44100 * ch * bps, true); b.setUint16(o + 12, ch * bps, true); b.setUint16(o + 14, bits, true); o += 16;
  if (clmBody) { str('clm '); b.setUint32(o, clmBody.length, true); o += 4; for (const v of clmBody) b.setUint8(o++, v); if (clmBody.length & 1) o++; }
  str('data'); b.setUint32(o, dataLen, true); o += 4;
  for (let f = 0; f < frames; f++)
    for (let i = 0; i < flen; i++) {
      const t = i / flen, v = 0.8 * ((2 * t - 1) * (1 - f / (frames + 1)) + Math.sin(2 * Math.PI * 3 * t) * f / (frames + 1));
      for (let c = 0; c < ch; c++) {
        const x = c ? -v : v;
        if (fmtTag === 3 && bits === 32) b.setFloat32(o, x, true);
        else if (fmtTag === 3) b.setFloat64(o, x, true);
        else if (bits === 16) b.setInt16(o, Math.round(x * 32767), true);
        else if (bits === 24) { const q = Math.round(x * 8388607) & 0xFFFFFF; b.setUint8(o, q & 255); b.setUint8(o + 1, (q >> 8) & 255); b.setUint8(o + 2, q >> 16); }
        else b.setInt32(o, Math.round(x * 2147483647), true);
        o += bps;
      }
    }
  return new Uint8Array(b.buffer);
}

function compare(path, bytes, spec) {
  const w = readWav(bytes), r = ref(path, spec);
  check(w.frames.length === r.nf && w.flen === r.fl, `${path}: frames ${w.frames.length} x ${w.flen}, gen_wt ${r.nf} x ${r.fl}`);
  const w0 = () => w.frames.map(wave0);
  const idx = pick(spec, w.frames.length, w0);
  const bank = buildBank(w.frames, idx.length >= 2 ? idx : [0, 0]);
  const mine = new Int16Array(idx.length * SPF);
  idx.forEach((f, j) => mine.set(levels(w.frames[f]), j * SPF));
  let diff = 0, worst = 0;
  for (let i = 0; i < r.data.length; i++) { const d = Math.abs(mine[i] - r.data[i]); if (d) { diff++; worst = Math.max(worst, d); } }
  check(mine.length === r.data.length && diff === 0, `${path} @ ${spec}: ${diff} of ${r.data.length} samples differ (worst ${worst})`);
  check(bank.length === Math.max(idx.length, 2) * SPF, `${path}: bank length`);
  return { n: idx.length, diff };
}

// 1. the formats (written here)
for (const [tag, bits, ch, frames, flen, clm, spec] of [
  [1, 16, 1, 1, 600, false, '0'], [1, 16, 2, 1, 256, false, '0'], [1, 24, 1, 1, 2048, false, '0'],
  [1, 32, 1, 1, 1000, false, '0'], [3, 32, 1, 5, 2048, true, 'all'], [3, 64, 2, 3, 512, true, '0,2'],
  [3, 32, 1, 40, 2048, true, 'even 8'],
]) {
  const p = join(tmp, `t_${tag}_${bits}_${ch}_${frames}.wav`), bytes = makeWav(tag, bits, ch, frames, flen, clm);
  writeFileSync(p, bytes);
  compare(p, bytes, spec);
}

// 2. real files (the ESW set in tools/wt/local, if there)
const real = process.argv.slice(2).length ? process.argv.slice(2) : [
  'tools/wt/local/ESW/Analog/ESW Analog - 303 Saw.wav', 'tools/wt/local/ESW/Analog/ESW Analog - Juno 60 Square.wav',
  'tools/wt/local/ESW/Analog/ESW Analog - Sys8.wav', 'tools/wt/local/ESW/Digital/' ].filter((p) => existsSync(p) && p.endsWith('.wav'));
for (const p of real) {
  const bytes = Uint8Array.from(readFileSync(p));
  const nf = readWav(bytes).frames.length;
  for (const spec of new Set([defaultPick(nf), '0', nf > 9 ? '0-9/3' : '0'])) compare(p, bytes, spec);
}

// 3. the picks, as gen_wt.pick (and the same errors)
for (const [spec, nf] of [['even 8', 256], ['even 8', 255], ['even 8', 33], ['even 3', 4], ['even 1', 7], ['all', 5],
  ['0-255/32', 256], ['0, 10-20/5, 255', 256], ['3', 4], ['0,7,12', 13], ['even 9', 8], ['5', 5], ['4-2', 9], ['x', 3], ['0-4/0', 9]]) {
  const a = jsPick(spec, nf), b = pyPick(spec, nf);
  check(JSON.stringify(a) === JSON.stringify(b), `pick "${spec}" of ${nf}: js ${JSON.stringify(a)}, gen_wt ${JSON.stringify(b)}`);
}
check(defaultPick(1) === '0,0' && defaultPick(2) === 'all' && defaultPick(32) === 'all' && defaultPick(33) === 'best 8', 'default pick');

// 4. `best N` (Kris 10 Dec 2026, viewer W2): the same frames as gen_wt.best_pick, on the test tables and the real ones
function pyBest(path, ns) {
  const py = `import sys, json; sys.path.insert(0, 'tools'); import gen_wt
fr, fl = gen_wt.read_wav(sys.argv[1]); print(json.dumps([gen_wt.pick('best %s' % n, len(fr), 'test', fr) for n in sys.argv[2:]]))`;
  return JSON.parse(execFileSync('python3', ['-c', py, path, ...ns.map(String)]).toString());
}
{
  const t40 = join(tmp, 't_best40.wav'), b40 = makeWav(3, 32, 1, 40, 2048, true);
  writeFileSync(t40, b40);
  const bestFiles = [t40, ...[
    'tools/wt/local/ESW/Analog/ESW Analog - 303 Saw.wav', 'tools/wt/local/ESW/Chill/ESW Chill - Kick it.wav',
    'tools/wt/local/ESW/Analog/ESW Analog - JP800 Square.wav', 'tools/wt/local/ESW/Analog/ESW Analog - Ultra Saw.wav',
  ].filter((p) => existsSync(p))];
  for (const p of bestFiles) {
    const w = readWav(Uint8Array.from(readFileSync(p))), nf = w.frames.length, w0 = w.frames.map(wave0), G = gram(w0);
    const ns = [2, 3, 8, 16, 32].filter((n) => n <= nf + 1), py = pyBest(p, ns);
    ns.forEach((n, i) => {
      const js = bestPickFrom(w0, n, G);
      check(JSON.stringify(js) === JSON.stringify(py[i]), `${p} best ${n}: js ${JSON.stringify(js)}, gen_wt ${JSON.stringify(py[i])}`);
      check(js[0] === 0 && js[js.length - 1] === nf - 1 && js.length === Math.min(n, nf), `${p} best ${n}: ends and count`);
      check(JSON.stringify(pick(`best ${n}`, nf, () => w0)) === JSON.stringify(js), `${p}: pick("best ${n}")`);
      const err = pickErrors(w0, js, G);
      check(js.every((f) => err[f] === -Infinity), `${p} best ${n}: kept frames show no error`);
    });
    const all = pickErrors(w0, Array.from({ length: nf }, (_, j) => j), G);
    check(all.every((e) => e === -Infinity), `${p}: all frames kept: no error anywhere`);
  }
  let t = false; try { pick('best 1', 9, () => []); } catch { t = true; } check(t, 'best 1 refused');
  t = false; try { pick('0, best 4', 9, () => []); } catch { t = true; } check(t, 'best mixed with other picks refused');
  t = false; try { pick('best 4', 9); } catch { t = true; } check(t, 'best without the frames refused');
  console.log(`best N: ${bestFiles.length} tables`);
}
// 5. the frame list a click writes (the strip), read back by pick; the flash figures
for (const idx of [[0, 1, 2, 3, 9], [255, 0, 30, 31], [4, 4, 7], [0, 255]]) {
  const t = pickText(idx), back = pick(t, 256), want = [...new Set(idx)].sort((a, b) => a - b);
  check(JSON.stringify(back) === JSON.stringify(want) && JSON.stringify(pyPick(t, 256)) === JSON.stringify(want), `pickText ${JSON.stringify(idx)} -> "${t}"`);
}
check(pickText([0, 1, 2, 3, 9]) === '0-3,9' && pickText([5, 6]) === '5,6', 'pickText runs');
check(WAVE_BYTES === 1152 && WT_FLASH === 0x8DFBC - (493064 - 77 * 1152), `flash for wavetables ${WT_FLASH}`);
{
}
check(bankName('ESW Analog - 303 Saw.wav', new Set()) === '303SAW', 'bank name');
check(bankName('ESW Analog - Jupiter 8 Saw.wav', new Set(['JUPITER'])) === 'JUPITE2', `bank name taken: ${bankName('ESW Analog - Jupiter 8 Saw.wav', new Set(['JUPITER']))}`);
let threw = false; try { buildBank([new Float64Array(64)], [0]); } catch { threw = true; }
check(threw, 'a 1-wave bank is refused');

console.log(`wt-panel-test: ${checks - fails}/${checks} checks passed (${real.length} real files)`);
process.exit(fails ? 1 : 0);
