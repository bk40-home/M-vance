// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// Bank generator for the bank editor (Kris 14 Dec 2026: patch-lab/bank-generator-in-sim-proposal-2026-12-14.md,
// G1a G2c G3a): a 64-slot bank of NEW patches bred from source banks, in the browser. No DOM here (editor.js draws
// the Generate panel; test/generate.test.mjs runs this in Node).
//
//   sources   patches to breed from: the supplied set (supplied.bin: Kris's chosen banks, shipped encrypted and with
//             every name replaced, INIT PATCH ones too: "LD 012") and / or banks the user loads (their own names kept)
//   layout    64 slots by kind: 1-16 leads, 17-28 pads and strings, 29-40 basses, 41-48 plucks and arps,
//             49-56 sync and sequence, 57-64 FX and other (each slot's kind can be changed)
//   a slot    its source (the original, flagged: another designer's patch) plus BREEDS new candidates
//   a breed   one to three whole SECTIONS (oscillators, filter, amp, LFOs, effects) from a partner of the same kind
//             (one of the PARTNERS closest by setting distance), the rest from the slot's source, then 2-4 settings
//             nudged a little. NEW only when at least MIN_DIFFER settings differ from every source and from the
//             slot's other candidates; dropped when its amp level is 0
//   families  sources within MIN_DIFFER settings of each other are one family (a reused patch, a tweaked copy):
//             a family is the source of one slot only
//
// The settings compared are the 72 PARAMS (the same table as Patch Lab's model, tools/lab/g3data.py); the byte
// offsets are those of a 248-byte JP-8080 patch as bank-model.js holds it (item.up), name in bytes 0-15.

export const SLOTS = 64;
export const BREEDS = 3;                   // new candidates a fill makes per slot
export const TRIES = 16;                   // attempts per slot to find them
export const PARTNERS = 12;                // a breed's partner: one of the source's this-many closest of its kind
export const MIN_DIFFER = 6;               // settings: a "new" patch, and one family
export const MUTATE = [2, 4];              // settings nudged per breed (inclusive) ...
export const MUTATE_SD = 6;                // ... by about this much (0..127 settings only)

// [key, byte offset, min, max]: every setting of a patch the generator compares and changes
export const PARAMS = [
  ['LFO1_WAVE', 16, 0, 3], ['LFO1_RATE', 17, 0, 127], ['LFO1_FADE', 18, 0, 127], ['LFO2_RATE', 19, 0, 127],
  ['LFO2_DSEL', 20, 0, 2], ['RING', 21, 0, 1], ['XMOD', 22, 0, 127], ['BALANCE', 23, 0, 127], ['MOD_DEST', 24, 0, 2],
  ['OSC_LFO1', 25, 0, 127], ['PITCH_LFO2', 26, 0, 127], ['PENV_DEPTH', 27, 0, 127], ['PENV_A', 28, 0, 127],
  ['PENV_D', 29, 0, 127], ['OSC1_WAVE', 30, 0, 8], ['OSC1_C1', 31, 0, 127], ['OSC1_C2', 32, 0, 127],
  ['OSC2_WAVE', 33, 0, 5], ['OSC2_SYNC', 34, 0, 1], ['OSC2_RANGE', 35, 0, 50], ['OSC2_FINE', 36, 0, 100],
  ['OSC2_C1', 37, 0, 127], ['OSC2_C2', 38, 0, 127], ['FLT_TYPE', 39, 0, 4], ['FLT_SLOPE', 40, 0, 1],
  ['CUTOFF', 41, 0, 127], ['RESO', 42, 0, 127], ['KEYFOLLOW', 43, 0, 127], ['FLT_LFO1', 44, 0, 127],
  ['FLT_LFO2', 45, 0, 127], ['FENV_DEPTH', 46, 0, 127], ['FENV_A', 47, 0, 127], ['FENV_D', 48, 0, 127],
  ['FENV_S', 49, 0, 127], ['FENV_R', 50, 0, 127], ['AMP_LEVEL', 51, 0, 127], ['AMP_LFO1', 52, 0, 127],
  ['AMP_LFO2', 53, 0, 127], ['AENV_A', 54, 0, 127], ['AENV_D', 55, 0, 127], ['AENV_S', 56, 0, 127],
  ['AENV_R', 57, 0, 127], ['PAN_MODE', 58, 0, 2], ['TONE_BASS', 59, 0, 127], ['TONE_TREBLE', 60, 0, 127],
  ['MFX_TYPE', 61, 0, 12], ['MFX_LEVEL', 62, 0, 127], ['DLY_TYPE', 63, 0, 4], ['DLY_TIME', 64, 0, 127],
  ['DLY_FBK', 65, 0, 127], ['DLY_LEVEL', 66, 0, 127], ['BEND_UP', 67, 0, 24], ['BEND_DOWN', 68, 0, 24],
  ['PORTA_SW', 69, 0, 1], ['PORTA_TIME', 70, 0, 127], ['MONO', 71, 0, 1], ['LEGATO', 72, 0, 1],
  ['OSC_SHIFT', 73, 0, 4], ['MORPH_BEND', 152, 0, 1], ['VELO_SW', 155, 0, 1], ['IND_BENDER', 236, 0, 1],
  ['IND_VELO', 237, 0, 1], ['IND_CTRL', 238, 0, 1], ['ENV_SOLO', 239, 0, 1], ['OCT_CTRL', 240, 0, 127],
  ['OSC2_EXT', 241, 0, 1], ['VMOD_SEND', 242, 0, 1], ['UNISON', 243, 0, 1], ['UNISON_DET', 244, 0, 50],
  ['PATCH_GAIN', 245, 0, 2], ['OSC1_TABLE', 246, 0, 7], ['OSC2_TABLE', 247, 0, 7],
];
const OFFS = PARAMS.map((p) => p[1]);
const SMOOTH = PARAMS.filter((p) => p[3] - p[2] >= 100 && p[1] < 74);   // the 0..127 panel settings (nudged)

// byte offsets of each section; everything else (name, bender, portamento, mono / legato, morph and velocity
// settings) comes from the slot's source, so a breed plays like it
export const SECTIONS = {
  osc: [21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 73, 241, 243, 244, 246, 247],
  filter: [39, 40, 41, 42, 43, 44, 45, 46, 47, 48, 49, 50],
  amp: [51, 52, 53, 54, 55, 56, 57, 245],
  lfo: [16, 17, 18, 19, 20],
  fx: [58, 59, 60, 61, 62, 63, 64, 65, 66],
};

// ---- kinds, the layout, names, phrases
export const GROUPS = { lead: 'Leads', pad: 'Pads and strings', bass: 'Basses', pluck: 'Plucks and arps',
                        sync: 'Sync and sequence', fx: 'FX and other' };
export const GROUP_ORDER = ['lead', 'pad', 'bass', 'pluck', 'sync', 'fx'];
export const DEFAULT_LAYOUT = [...Array(16).fill('lead'), ...Array(12).fill('pad'), ...Array(12).fill('bass'),
                               ...Array(8).fill('pluck'), ...Array(8).fill('sync'), ...Array(8).fill('fx')];
export const PREFIX = { lead: 'LD', pad: 'PD', bass: 'BA', pluck: 'PL', sync: 'SQ', fx: 'FX' };

// the audition phrase per kind: [ms, note, velocity, length ms] (tools/lab/preview.py's)
const seq = (notes, step, gate) => notes.map((n, i) => [300 + i * step, n, 100, gate]);
export const PHRASES = {
  lead: seq([60, 63, 65, 67, 70, 67, 65, 63, 60], 250, 230),
  pad: [48, 52, 55, 59].map((n) => [300, n, 100, 3000]),
  bass: seq([36, 36, 48, 36, 39, 36, 43, 41, 36, 36, 48, 36, 39, 36, 43, 41], 125, 100),
  pluck: seq([60, 64, 67, 72, 76, 72, 67, 64], 250, 120),
  sync: seq([60, 64, 67, 72, 76, 72, 67, 64], 250, 120),
  fx: [[300, 60, 100, 2000]],
};

// a patch's kind from its name (a user's own bank: the supplied set carries its kinds): the usual prefixes and
// words; a lead with OSC2 sync or cross-mod on is sync and sequence; nothing known: FX and other
const NAME_KINDS = [
  [/^(SQ|SEQ)\b|\b(SEQ|SEQUENCE|ARP)\b/i, 'sync'],
  [/^(LD|LEAD)\b|\bLEAD\b/i, 'lead'],
  [/^(PD|PAD|STR|ST|SY|SYN)\b|\b(PAD|STRINGS?|CHOIR|VOX|BRASS)\b/i, 'pad'],
  [/^(BA|BS|BASS)\b|\b(BASS|SUB)\b/i, 'bass'],
  [/^(PL|PLK|KY|KEY|BL|BEL)\b|\b(PLUCK|PIKES?|KEYS?|BELL|STAB|PIANO|ORGAN|HARP)\b/i, 'pluck'],
  [/^(FX|SFX|DR|PERC|PC)\b/i, 'fx'],
];
export function kindOf(name, up) {
  let g = 'fx';
  for (const [re, k] of NAME_KINDS) if (re.test(name || '')) { g = k; break; }
  if (g === 'lead' && (up[34] === 1 || up[22] > 0)) g = 'sync';
  return g;
}

// ---- small helpers
export function rng(seed) {                // mulberry32: a seeded random 0..1 (repeatable fills, tests)
  let a = seed >>> 0;
  return () => { a = (a + 0x6d2b79f5) >>> 0; let t = a; t = Math.imul(t ^ (t >>> 15), t | 1);
                 t ^= t + Math.imul(t ^ (t >>> 7), t | 61); return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
}
const pick = (r, n) => Math.floor(r() * n);
function gauss(r) { return Math.sqrt(-2 * Math.log(1 - r())) * Math.cos(2 * Math.PI * r()); }

// settings that differ (the "new" and family rule)
export function differ(a, b) { let n = 0; for (const o of OFFS) if (a[o] !== b[o]) n++; return n; }
// how far apart two sounds are (partners): mean distance over the settings, each scaled to its range
function distance(a, b) {
  let s = 0; for (const [, o, lo, hi] of PARAMS) s += Math.abs(a[o] - b[o]) / (hi - lo); return s / PARAMS.length;
}
export function withName(up, name) {
  const out = Uint8Array.from(up);
  for (let i = 0; i < 16; i++) { const c = (name.charCodeAt(i) || 32); out[i] = c >= 32 && c <= 125 ? c : 32; }
  return out;
}

// ---- sources: {up, name, kind?, bank, fam?} -> the pool (same sounds once, families marked). fam: a family the
// source already has (the supplied set's, from Patch Lab's library); others are grouped here: within MIN_DIFFER
// settings of a family's first sound
export function prepare(list) {
  const out = [], seen = new Set();
  for (const s of list) {
    const key = Array.from(s.up.subarray(16, 248)).join(',');
    if (seen.has(key)) continue;          // the same sound saved twice
    seen.add(key);
    out.push({ ...s, kind: s.kind || kindOf(s.name, s.up), family: s.fam != null ? `s${s.fam}` : null });
  }
  const firsts = new Map();               // family -> its first sound
  for (const x of out) if (x.family && !firsts.has(x.family)) firsts.set(x.family, x);
  let next = 0;
  for (const x of out) {
    if (x.family) continue;
    for (const [f, y] of firsts) if (differ(x.up, y.up) < MIN_DIFFER) { x.family = f; break; }
    if (!x.family) { x.family = `c${next++}`; firsts.set(x.family, x); }
  }
  return out;
}

// ---- the supplied set (supplied.bin, tools/lab/supplied.py): b"JTS1" + nonce + AES-GCM(gzip(JSON)). Its sounds
// carry no names: each is named here by kind and number ("LD 001"). Returns [{up, name, kind, bank, fam}].
// (The key is in this file: the encryption only keeps the data from being read casually.)
const SUPPLIED_KEY = '6a74383078305f737570706c6965645f6b65795f323032365f313231345f3031';
export async function loadSupplied(url) {
  const r = await fetch(url);
  if (!r.ok) throw new Error(`the supplied set did not load (HTTP ${r.status})`);
  return readSupplied(new Uint8Array(await r.arrayBuffer()));
}
export async function readSupplied(all, subtle = globalThis.crypto.subtle) {
  if (String.fromCharCode(...all.subarray(0, 4)) !== 'JTS1') throw new Error('the supplied set is not a JTS1 file');
  const key = await subtle.importKey('raw', Uint8Array.from(SUPPLIED_KEY.match(/../g), (h) => parseInt(h, 16)),
                                     'AES-GCM', false, ['decrypt']);
  const zipped = await subtle.decrypt({ name: 'AES-GCM', iv: all.subarray(4, 16) }, key, all.subarray(16));
  const text = await new Response(new Blob([zipped]).stream().pipeThrough(new DecompressionStream('gzip'))).text();
  const count = {};
  return JSON.parse(text).sounds.map((x) => {
    const n = (count[x.k] = (count[x.k] || 0) + 1);
    const name = `${PREFIX[x.k]} ${String(n).padStart(3, '0')}`;
    const up = withName(Uint8Array.from(atob(x.p), (c) => c.charCodeAt(0)), name);
    return { up, name, kind: x.k, bank: `supplied ${x.b}`, fam: x.f };
  });
}

// the order a kind's slots take sources: a seeded shuffle within each bank, then the banks in turn
export function order(pool, kind, seed) {
  const r = rng(seed);
  let got = pool.filter((s) => s.kind === kind);
  if (!got.length) got = pool.slice();   // (no source of that kind: any)
  const perBank = new Map();
  for (const s of got.map((s) => [r(), s]).sort((a, b) => a[0] - b[0]).map((x) => x[1])) {
    if (!perBank.has(s.bank)) perBank.set(s.bank, []);
    perBank.get(s.bank).push(s);
  }
  const banks = [...perBank.values()].map((b) => [r(), b]).sort((a, b) => a[0] - b[0]).map((x) => x[1]);
  const out = [];
  for (let k = 0; banks.some((b) => k < b.length); k++) for (const b of banks) if (k < b.length) out.push(b[k]);
  return out;
}

// ---- breeding
export function breed(a, b, r) {
  const secs = Object.keys(SECTIONS);
  for (let i = secs.length - 1; i > 0; i--) { const j = pick(r, i + 1); [secs[i], secs[j]] = [secs[j], secs[i]]; }
  const took = secs.slice(0, 1 + pick(r, 3)).sort();
  const child = Uint8Array.from(a);
  for (const s of took) for (const o of SECTIONS[s]) child[o] = b[o];
  const nudged = [], idx = SMOOTH.map((_, i) => i);
  const n = MUTATE[0] + pick(r, MUTATE[1] - MUTATE[0] + 1);
  for (let i = 0; i < n; i++) {
    const j = i + pick(r, idx.length - i); [idx[i], idx[j]] = [idx[j], idx[i]];
    const [key, o, lo, hi] = SMOOTH[idx[i]];
    const d = Math.round(gauss(r) * MUTATE_SD) || (r() < 0.5 ? -3 : 3);
    child[o] = Math.max(lo, Math.min(hi, child[o] + d));
    nudged.push(key);
  }
  return { up: child, took, nudged };
}

function partner(pool, a, kind, r) {
  let cand = pool.filter((s) => s.kind === kind && s.family !== a.family);
  if (!cand.length) cand = pool.filter((s) => s.family !== a.family);
  if (!cand.length) return a;
  cand = cand.map((s) => [distance(a.up, s.up), s]).sort((x, y) => x[0] - y[0]).slice(0, PARTNERS).map((x) => x[1]);
  return cand[pick(r, cand.length)];
}

// is it new: MIN_DIFFER from every source and from `others` (the slot's other candidates)
export function isNew(up, pool, others = []) {
  for (const s of pool) if (differ(up, s.up) < MIN_DIFFER) return false;
  for (const o of others) if (differ(up, o) < MIN_DIFFER) return false;
  return true;
}

// ---- the generator's state: {seed, slots: [{kind, source, family, cands: [{name, up, new, from, took?}], keep}]}
export function newState(seed = (Math.random() * 2 ** 31) >>> 0, layout = DEFAULT_LAYOUT) {
  return { seed, slots: layout.map((kind) => ({ kind, source: null, family: null, cands: [], keep: null, next: 0 })) };
}

function nextTag(slot) {                   // a, b, ... z, a1 ...: a slot's candidates never repeat a name
  const n = slot.next++;
  return 'abcdefghijklmnopqrstuvwxyz'[n % 26] + (n >= 26 ? String(Math.floor(n / 26)) : '');
}

// (re)fill slot i: its source (a new one when newSource, or it has none) as the original, plus BREEDS breeds.
// A kept candidate stays. Returns a line for the status, or null when the kind has no unused source left.
export function fillSlot(state, i, pool, { newSource = false } = {}) {
  const slot = state.slots[i];
  const r = rng((state.seed ^ Math.imul(i + 1, 2654435761) ^ (Date.now() & 0xffff)) >>> 0);
  if (newSource || !slot.source) {
    const used = new Set(state.slots.filter((s, k) => k !== i && s.family != null).map((s) => s.family));
    const s = order(pool, slot.kind, state.seed).find((x) => !used.has(x.family) && x !== slot.source);
    if (!s) return null;
    Object.assign(slot, { source: s, family: s.family, cands: [], keep: null });
  }
  const a = slot.source;
  const kept = slot.keep != null ? slot.cands[slot.keep] : null;
  const cands = [];
  if (!kept || kept.new) cands.push({ name: a.name, up: a.up, new: false, from: [a.name] });
  if (kept) cands.push(kept);
  let made = 0, tries = 0;
  while (made < BREEDS && tries++ < TRIES) {
    const b = partner(pool, a, slot.kind, r);
    const x = breed(a.up, b.up, r);
    if (x.up[51] === 0) continue;                                  // AMP LEVEL 0: silent
    if (!isNew(x.up, pool, cands.map((c) => c.up))) continue;
    const name = `${PREFIX[slot.kind]} NEW ${String(i + 1).padStart(2, '0')}${nextTag(slot)}`;
    cands.push({ name, up: withName(x.up, name), new: true, from: [a.name, b.name], took: x.took, nudged: x.nudged });
    made++;
  }
  slot.cands = cands;
  slot.keep = kept ? cands.indexOf(kept) : null;
  return `slot ${i + 1}: ${a.name} + ${made} new`;
}

// the candidate a slot gives the bank: the kept one, else the first new one, else the original
export function chosen(slot) {
  if (slot.keep != null && slot.cands[slot.keep]) return slot.cands[slot.keep];
  return slot.cands.find((c) => c.new) || slot.cands[0] || null;
}
