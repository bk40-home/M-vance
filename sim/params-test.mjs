// SPDX-License-Identifier: GPL-3.0-only
// The JT-80x0 page's panel parameters (Kris 19 Dec 2026, P1): node sim/params-test.mjs
//   - every param="..." in sim/index.html is in the table (jt/js/gen/params.gen.js, from mv_params.h)
//   - the table matches mv_params.h: 152 patch parameters at their bytes, plus the 7 performance bytes
//   - bytes -> 0..1 -> bytes gives every stored value back (mvance.js normOf / rawFromNorm), and the JT panel's
//     own law (params.js toEng / toNorm) agrees with it, so a control shows exactly the byte the sound holds
//   - (P2) applyEdit writes the right byte(s) of the right part: UPPER, LOWER, both, the FX chain UPPER's only, the
//     performance bytes, two-byte values; nothing else in the sound moves; every stored value reads back
import { readFileSync } from 'node:fs';
import { PARAMS } from './jt/js/gen/params.gen.js';
import { param, toEng, toNorm } from './jt/js/params.js';
import { rawOf, normOf, rawFromNorm, applyEdit, UPPER_ONLY } from './jt/js/bridge/mvance.js';

let fails = 0, checks = 0;
const ok = (c, msg) => { checks++; if (!c) { fails++; console.log('FAIL', msg); } };

const html = readFileSync(new URL('./index.html', import.meta.url), 'utf8');
const used = [...html.matchAll(/param="([a-z0-9_]+)"/g)].map((m) => m[1]);
ok(used.length > 50, `index.html binds ${used.length} controls`);
for (const k of used) ok(PARAMS.some((p) => p.key === k), `index.html: ${k} is not in the table`);

const h = readFileSync(new URL('../firmware/gen/mv_params.h', import.meta.url), 'utf8');
const n = Number(/#define MV_NPARAMS (\d+)u/.exec(h)[1]);
ok(PARAMS.filter((p) => p.pf === undefined).length === n, `${n} patch parameters`);
ok(PARAMS.filter((p) => p.pf !== undefined).length === 7, '7 performance bytes');
ok(param('cutoff').off === 41 && param('cutoff').cc === 74, 'CUTOFF: byte 41, CC 74');
ok(param('flt_type').options.length === 7 && param('flt_type').options[2] === 'LPF', 'FILTER TYPE: 7 names, 2 = LPF');

for (const p of PARAMS) {
  for (let raw = p.bmin; raw <= p.bmax; raw++) {
    const norm = normOf(p, raw);
    ok(rawFromNorm(p, norm) === raw, `${p.key}: ${raw} -> ${norm} -> ${rawFromNorm(p, norm)}`);
    ok(toEng(p, norm) === raw - p.bmin + p.min, `${p.key}: the panel shows ${toEng(p, norm)} for byte ${raw}`);
    ok(Math.abs(toNorm(p, toEng(p, norm)) - norm) < 1e-9, `${p.key}: the panel's law round trip at ${raw}`);
  }
}

// a sound: the bytes come off the right part, a two-byte value is high * 128 + low
const sound = { up: new Uint8Array(248), lo: new Uint8Array(248), pf: new Uint8Array(16) };
sound.up[41] = 100; sound.lo[41] = 20; sound.up[74] = 1; sound.up[75] = 5; sound.pf[0] = 2;
ok(rawOf(param('cutoff'), sound, 'up') === 100 && rawOf(param('cutoff'), sound, 'lo') === 20, 'UPPER / LOWER bytes');
ok(rawOf(param('c_lfo1_rate'), sound) === 133, 'two-byte value 1, 5 = 133');
ok(rawOf(param('pf_mode'), sound, 'lo') === 2, 'a performance byte (either part)');

// P2: edits
const blank = () => ({ up: new Uint8Array(248), lo: new Uint8Array(248), pf: new Uint8Array(16) });
const diffs = (a, b) => { let n = 0; for (const k of ['up', 'lo', 'pf']) for (let i = 0; i < a[k].length; i++) n += a[k][i] !== b[k][i]; return n; };
{
  let s = blank(), s0 = blank();
  ok(applyEdit(s, param('cutoff'), 90, 'lo') && s.lo[41] === 90 && s.up[41] === 0 && diffs(s, s0) === 1, 'CUTOFF on LOWER only');
  ok(!applyEdit(s, param('cutoff'), 90, 'lo'), 'the same value again: no change');
  s = blank();
  ok(applyEdit(s, param('reso'), 33, 'both') && s.up[42] === 33 && s.lo[42] === 33 && diffs(s, s0) === 2, 'RESO on both parts');
  s = blank();
  ok(applyEdit(s, param('dly_level'), 77, 'lo') && s.up[66] === 77 && s.lo[66] === 0, 'DELAY LEVEL: UPPER whatever the part');
  ok(rawOf(param('dly_level'), s, 'lo') === 77, '... and LOWER shows UPPER\'s');
  ok(UPPER_ONLY.size === 9, 'the FX chain: 9 parameters');
  s = blank();
  ok(applyEdit(s, param('pf_mode'), 2, 'lo') && s.pf[0] === 2 && diffs(s, s0) === 1, 'KEY MODE: the performance byte');
  s = blank();
  ok(applyEdit(s, param('c_lfo1_rate'), 200, 'up') && s.up[74] === 1 && s.up[75] === 72, 'two-byte 200 = 1, 72');
  ok(applyEdit(s, param('cutoff'), 999, 'up') && s.up[41] === 127, 'clamped to the stored range');
}
for (const p of PARAMS) {                       // every stored value of every parameter: written, read back
  for (let raw = p.bmin; raw <= p.bmax; raw++) {
    const s = blank();
    applyEdit(s, p, raw, 'lo');
    ok(rawOf(p, s, 'lo') === raw, `${p.key}: ${raw} written, ${rawOf(p, s, 'lo')} read`);
  }
}

console.log(`params-test: ${checks - fails}/${checks} OK`);
process.exit(fails ? 1 : 0);
