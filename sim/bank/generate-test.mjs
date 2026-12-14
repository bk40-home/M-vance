// SPDX-License-Identifier: GPL-3.0-only
// Tests for generate.js (the sound editor's Bank generator, Kris 14 Dec 2026). Run from the repo root:
//   node sim/bank/generate-test.mjs
// 1 the supplied set decrypts: 651 sounds, every name replaced ("LD 001"), none called INIT, every kind present
// 2 kindOf: names and the sync rule
// 3 prepare: a repeated sound once; a tweaked copy in the same family; the supplied set's families kept
// 4 breed: whole sections from the partner, the rest from the source, 2-4 nudges within range
// 5 fillSlot: the original first, BREEDS new ones each MIN_DIFFER from every source and from each other, names
//   that never repeat on a redo, one family per slot across a whole bank; a kept candidate survives a redo
// 6 the bank: every slot gives a patch; makeBankSyx of it reads back as 64 programs with the names given
import { readFileSync } from 'node:fs';
import { readSupplied, kindOf, prepare, breed, rng, differ, newState, fillSlot, chosen, SECTIONS, MIN_DIFFER,
         BREEDS, PARAMS, SLOTS, withName } from './generate.js';
import { makeBankSyx, parseBankFile } from './bank-model.js';

let fails = 0;
const check = (ok, what) => { console.log((ok ? 'ok   ' : 'FAIL ') + what); if (!ok) fails++; };
const nm = (up) => String.fromCharCode(...up.subarray(0, 16)).trimEnd();

// 1
const sup = await readSupplied(new Uint8Array(readFileSync(new URL('./supplied.bin', import.meta.url))));
const kinds = {}; for (const s of sup) kinds[s.kind] = (kinds[s.kind] || 0) + 1;
check(sup.length === 651, `supplied: ${sup.length} sounds`);
check(sup.every((s) => /^(LD|PD|BA|PL|SQ|FX) \d{3}$/.test(s.name) && nm(s.up) === s.name), 'supplied: every name replaced (LD 001 ...), in the bytes too');
check(!sup.some((s) => /INIT/i.test(nm(s.up))), 'supplied: no INIT PATCH names');
check(['lead', 'pad', 'bass', 'pluck', 'sync', 'fx'].every((k) => kinds[k] >= 8), `supplied: every kind has 8+ (${JSON.stringify(kinds)})`);

// 2
const blank = new Uint8Array(248);
const sync = Uint8Array.from(blank); sync[34] = 1;
check(kindOf('PD Warm', blank) === 'pad' && kindOf('BS Deep', blank) === 'bass' && kindOf('Nice Seq', blank) === 'sync'
      && kindOf('LD Sync', sync) === 'sync' && kindOf('Whatever', blank) === 'fx', 'kindOf: names and the sync rule');

// 3
const r0 = rng(1);
const mk = (name) => {                     // a valid patch: every setting within its range
  const u = new Uint8Array(248);
  for (const [, o, lo, hi] of PARAMS) u[o] = lo + Math.floor(r0() * (hi - lo + 1));
  return withName(u, name);
};
const a = mk('LD A'), b = mk('LD B'), tweak = Uint8Array.from(a); tweak[41] = (tweak[41] + 9) % 128;
const p = prepare([{ name: 'LD A', up: a, bank: 'x' }, { name: 'LD A copy', up: withName(a, 'LD A copy'), bank: 'y' },
                   { name: 'LD A tweak', up: tweak, bank: 'y' }, { name: 'LD B', up: b, bank: 'x' }]);
check(p.length === 3, 'prepare: the same sound under another name once');
check(p[0].family === p[1].family && p[0].family !== p[2].family, 'prepare: a tweaked copy is one family, another sound is not');
const ps = prepare(sup);
check(ps.filter((s) => String(s.family).startsWith('s')).length > 500, 'prepare: the supplied families are kept');

// 4
const r = rng(7);
let okB = true;
for (let t = 0; t < 300; t++) {
  const x = breed(a, b, r), fromB = new Set(x.took.flatMap((s) => SECTIONS[s]));
  okB &&= x.took.length >= 1 && x.took.length <= 3 && x.nudged.length >= 2 && x.nudged.length <= 4;
  for (let o = 0; o < 248; o++) {
    const want = fromB.has(o) ? b[o] : a[o];
    const key = (PARAMS.find((q) => q[1] === o) || [])[0];
    if (x.up[o] !== want && !x.nudged.includes(key)) okB = false;
  }
  for (const [, o, lo, hi] of PARAMS) if (x.up[o] < lo || x.up[o] > hi) okB = false;
}
check(okB, 'breed: whole sections from the partner, the rest from the source, 2-4 nudges in range (300 tries)');

// 5
const st = newState(42);
const t0 = Date.now();
for (let i = 0; i < SLOTS; i++) fillSlot(st, i, ps);
const ms = Date.now() - t0;
const s0 = st.slots[0];
check(!s0.cands[0].new && s0.cands.filter((c) => c.new).length === BREEDS, `fillSlot: the original then ${BREEDS} new`);
let newOk = true;
for (const s of st.slots) for (const c of s.cands.filter((c) => c.new)) {
  if (ps.some((q) => differ(c.up, q.up) < MIN_DIFFER)) newOk = false;
  if (s.cands.some((d) => d !== c && differ(c.up, d.up) < MIN_DIFFER)) newOk = false;
}
check(newOk, 'fillSlot: every new one at least 6 settings from every source and from the slot\'s others');
const fams = st.slots.map((s) => s.family);
check(new Set(fams).size === SLOTS, 'fillSlot: one family per slot across the bank');
check(st.slots.filter((s) => s.cands.filter((c) => c.new).length === BREEDS).length >= 60, `fillSlot: 60+ slots with ${BREEDS} new (${ms} ms for 64)`);
st.slots[0].keep = 2; const kept = st.slots[0].cands[2], before = st.slots[0].cands.map((c) => c.name);
fillSlot(st, 0, ps);
const after = st.slots[0].cands.map((c) => c.name);
check(st.slots[0].cands[st.slots[0].keep] === kept && after.filter((n) => before.includes(n)).length === 2,
      `redo: the original and the kept one stay, the rest new names (${after.join(', ')})`);

// 6
const items = st.slots.map((s, i) => { const c = chosen(s); const name = i === 3 ? 'MY OWN NAME' : c.name; return { kind: 'U', name, up: withName(c.up, name) }; });
const back = parseBankFile(makeBankSyx(items)).filter((x) => x.kind === 'P');
check(back.length === 64 && back[3].name.trim() === 'MY OWN NAME' && back.every((x, i) => x.name.trim() === items[i].name.trim()),
      'the bank: 64 programs read back with their names');
check(st.slots.every((s) => chosen(s) && chosen(s).new), 'the bank: by default every slot gives a new patch');

console.log(fails ? `${fails} FAILED` : 'all passed');
process.exit(fails ? 1 : 0);
