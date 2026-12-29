// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// JT-80x0 web page (sim/index.html): the simulator and the sound editor in one page, on the JT-8000 controller
// page's panel (Kris 19 Dec 2026: claude/jt80x0-web-app-proposal-2026-12-19.md, revision 1, P1).
// What was editor.js, with what only the simulator page had (sim.js: the FM-1 found by name, a MIDI keyboard,
// the octave, program up / down), and the JT page's frame (panel.js: the scaled panel, the EXTENDED tabs).
//
//   the sound   one edit buffer (bank/link.js: link.cur), kept the same as what plays in the sim and, linked, on
//               the FM-1 (both ways). base: the sound as it was opened; Revert goes back to it, Compare plays it
//   the panel   the JT-8000's controls (jt/), bound to JT-80x0's parameters (jt/js/gen/params.gen.js from
//               mv_params.h) through jt/js/bridge/mvance.js: they show the sound and edit it (P2, Kris 19 Dec 2026):
//               a turn writes the part EDIT says (U, L, or BOTH; TONE / MULTI-FX / DELAY are UPPER's), into the edit
//               buffer, and the link sends it on (the sim at once, the FM-1 paced). Undo: each turn's start is kept
//               (UNDO, Ctrl+Z). OSC 1 / 2's CTRL legends are the firmware's for the wave (wsim_cell)
//   the screen  lcd.js (P3, Kris 19 Dec 2026): the JT display (the program, the state, the sim's output, the control
//               turned) and its MENU (PATCH, PERFORM, KEYS, SYSTEM: SCREEN_ROWS below); ▲ ▼ / ◂ ▸ on HOME: the program
//   EXTENDED    PATCH (names, Keep, Revert, Compare, Download), PERFORM, SEQ (seq-panel.js), WAVETABLES
//               (wt-panel.js), GENERATOR (gen-panel.js), GLOBALS (globals-panel.js: the FM-1's settings as knobs,
//               switches and selectors with their values; greyed while linked: Kris 19 Dec)
//   OSC views   osc-view.js: the firmware's picture of each oscillator, in OSC 1 and OSC 2 (Kris 19 Dec, A)
//   library     its Edit sends {id, where, sound} on BroadcastChannel "mvance-edit"; Keep sends it back (as before)
//   FM-1        bank/fm1-midi.js, one connection: found by name on load (as the simulator page did), or picked;
//               Link (bank/link.js), Write to slot, the mirror (mirror.js) as the editor had them
//   keys        the computer keys Z S X ... (F3..G5) and any MIDI keyboard: the sim, or, linked, the FM-1
//   wheels      BEND / MOD (P4): MIDI where the keys go; they follow a keyboard's and the FM-1's wheels
// Nothing is sent to the FM-1 unless it is connected, then Link or Write. ?load=/path.syx (same site): that file's
// first program becomes the sound (the sound-match tool's "Open in editor").
import { parseBankFile, nameOf, soundOf, soundCopy, soundEqual, itemFromSound, perfMsgs, PERF_DEF } from './bank/bank-model.js?v=20261229120836';
import { FM1 } from './bank/fm1-midi.js?v=20261229120836';
import { Link, GAP_MS } from './bank/link.js?v=20261229120836';
import { startEngine } from './engine.js?v=20261229120836';
import { mountSeq } from './seq-panel.js?v=20261229120836';
import { Mirror } from './mirror.js?v=20261229120836';
import { mountWt } from './wt-panel.js?v=20261229120836';
import { mountGen } from './gen-panel.js?v=20261229120836';
import { mountOscView } from './osc-view.js?v=20261229120836';
import { mountGlobals, mountCells, SET_AT, cellKey } from './globals-panel.js?v=20261229120836';
import { backend, bridge } from './jt/js/bridge/bridge.js';
import { applyEdit } from './jt/js/bridge/mvance.js';
import { PATCH_INIT } from './jt/js/gen/params.gen.js';
import { mountLcd } from './lcd.js?v=20261229120836';   // (no stamp: the panel's modules import it by this name too)

const NPROG = 64;                          // program slots on the FM-1
const OSC1_WAVE = 30, WAVE_WT = 8;         // patch byte 30, OSC1 WAVE: 8 = WT (firmware/gen/mv_params.h)
const KEEP_WAIT_MS = 1500;                 // Keep: the library answers within this, or it is not open
const ENC_PRESETS = 6, ENC_KNOB4 = 5, BTN_OCT_DOWN = 0, BTN_OCT_UP = 1;   // platform.c, the FM-1 layout (wsim_enc / wsim_btn ids)
const KEY_MODE = ['SINGLE', 'DUAL', 'SPLIT'];
const PART_TAG = { up: 'U', lo: 'L', both: 'U+L' }, PART_NAME = { up: 'UPPER', lo: 'LOWER', both: 'UPPER + LOWER' };
const UNDO_MAX = 64;
const $ = (id) => document.getElementById(id);
const esc = (s) => String(s).replace(/[&<>]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;' }[c]));
// the status line: bad = true (warn colour), 'ok', else plain
const status = (msg, bad) => { const s = $('status'); s.textContent = msg; s.className = bad === 'ok' ? 'hint ok' : bad ? 'hint bad' : 'hint'; };

let engine = null, link = null, seq = null, mirror = null, wtPanel = null, genPanel = null;
let base = null;                           // the sound as opened (Revert, Compare, "modified")
let comparing = null;                      // comparing: the edit, held while base plays
let what = "the sim's program";            // what is being edited (the edit line)
let lib = null;                            // opened from the library: {id, where} (Keep goes back there)
let part = 'up';                           // the part the panel edits and shows: 'up', 'lo', 'both' (EDIT U / L / U+L)
let prog = 0;                              // the program number shown (the sim's or, linked, the FM-1's)
let oct = 0;                               // the keys' octave (-2..+2): the sim's OCT, or linked the notes sent

// ---- the scaled panel (JT8000_Controller web/js/panel.js fit(), MIT): the 1700 x 640 canvas to the page's width ----
const DESIGN_W = 1700, DESIGN_H = 640;        // (Kris 19 Dec 2026: 640 high, the FX row)
const canvas = $('canvas'), stage = canvas.parentElement;
let lastScale = 0;
function fit() {
  const s = Math.min(1.5, stage.clientWidth / DESIGN_W);
  if (Math.abs(s - lastScale) * DESIGN_W < 0.5) return;   // (no sub-pixel refits: a resize never feeds back)
  lastScale = s;
  canvas.style.transform = `scale(${s})`;
  stage.style.height = `${DESIGN_H * s}px`;
}
new ResizeObserver(fit).observe(stage);
addEventListener('resize', fit);
fit();

// ---- the FM-1 (WebMIDI) ----
let busy = false;                          // a write is running
const fm1 = new FM1({
  onProgress: (v, max) => { const p = $('prog'); p.hidden = max === 0; p.max = max || 1; p.value = v; },
  onPorts: (ports) => fillPorts(ports),
  onTemp: (m) => { if (link) link.fromFm1(m); },     // the FM-1's sound: a dump or a change (linked)
  onProgram: (n) => fm1Program(n),                   // PRESETS turned on the FM-1
  onSeq: (m) => { if (seq && seqDev().kind === 'fm1') seq.feed(m); },   // the FM-1's tracks and clips (linked)
  onLive: (m) => {                                 // its clock, START / STOP, keys, CCs, wheels (Kris 19 Dec)
    const wheel = ((m[0] & 0xf0) === 0xb0 && m[1] === 1) || (m[0] & 0xf0) === 0xe0;   // (B0 01 or E0: its / the SMK-37's)
    if (wheel) wheelSeen(m);
    if (!(link && link.fm1)) {                     // not linked: the MIDI IN is a keyboard for the sim, as any other
      if (m[0] < 0xf0 && engine) engine.midi(m[0], m[1] || 0, m[2] || 0);   // input is (keyboards); no clock
      return;
    }
    if (wheel) { if (link.linked && engine) engine.midi(m[0], m[1], m[2]); return; }   // (the muted sim follows)
    if (mirror) mirror.fromFm1(m);
  },
});
// where the Sequences panel works: the FM-1 while linked (paced, the sound's link held meanwhile), else the sim
function seqDev() {
  if (link && link.fm1 && fm1.out) return {
    kind: 'fm1', label: 'FM-1',
    send: async (ms) => { link.hold = true; try { await fm1.send(ms); } finally { link.hold = false; } },
    rt: (st) => fm1.sendNow(new Uint8Array([st])),
  };
  return { kind: 'sim', label: 'sim', send: async (ms) => { for (const m of ms) engine.sysexIn(m); }, rt: (st) => engine.midi(st, 0, 0) };
}
async function connect(quiet) {
  try { fillPorts(await fm1.connect()); }
  catch (e) { if (!quiet) status(e.message, true); }
}
function fillPorts(p) {                    // both port lists, the choice kept or guessed, then used
  const fill = (sel, list, id) => {
    sel.innerHTML = '';
    for (const x of list) sel.add(new Option(x.name, x.id));
    if (id) sel.value = id;
    sel.disabled = !list.length;
  };
  fill($('outSel'), p.outs, p.outId);
  fill($('inSel'), p.ins, p.inId);
  usePorts();
}
function usePorts() {
  const ok = fm1.use($('outSel').value, $('inSel').value);
  if (ok) status(`Connected: ${fm1.out.name}. LINK edits its sound here; WRITE puts the edit into a program.`, 'ok');
  if (!ok && link && link.fm1) setLink(false);       // the FM-1 went: unlinked
  keyboards();
  soundUi();
}
// a MIDI keyboard (any input but the FM-1's): it plays the sim, or, linked, the FM-1 (simulator page, sim.js)
function keyboards() {
  if (!fm1.access) return;
  for (const inp of fm1.access.inputs.values()) {
    if (fm1.inp && inp.id === fm1.inp.id) continue;  // (the FM-1's: fm1-midi.js reads it)
    inp.onmidimessage = (ev) => {
      const d = ev.data;
      if (d.length !== 3) return;
      wheelSeen(d);                                 // (its wheels move the on-screen ones)
      if (link && link.linked && fm1.out) {         // linked: to the FM-1 (the sim too, muted: its keys light)
        fm1.sendNow(new Uint8Array(d));
        if ((d[0] & 0xe0) === 0x80 && mirror) mirror.note(d[0], d[1], d[2]);
      } else if (engine) engine.midi(d[0], d[1], d[2]);
    };
  }
}

// ---- the edit line, the screen and their buttons (cheap: on every change, at most once a frame) ----
const modified = () => !!(link && base && !soundEqual(link.cur, base));
// an unkept edit is dropped only if the user says so (true: go on)
const dropEdit = () => !modified() || comparing || confirm('Drop the changes not kept or written?');
let uiQueued = false;
function scheduleUi() { if (!uiQueued) { uiQueued = true; requestAnimationFrame(() => { uiQueued = false; soundUi(); }); } }
function soundUi() {
  $('link').disabled = !link || !fm1.ready;
  $('write').disabled = !link || !fm1.out || busy || !!comparing;
  $('connect').textContent = fm1.ready ? 'CONNECTED' : 'CONNECT';
  if (!link) return;
  const m = modified();
  $('editing').innerHTML = `Editing ${esc(what)}: "${esc(nameOf(link.cur.up))}"`
    + (comparing ? ' — <span class="mod">comparing: as opened</span>' : m ? ' <span class="mod">● modified</span>' : '');
  $('from').textContent = lib ? `From the library: ${lib.where}. Keep puts the edit back there.` : '';
  $('keep').disabled = !lib || !!comparing;
  $('revert').disabled = !m || !!comparing;
  $('compare').disabled = !base || (!m && !comparing);
  $('compare').textContent = comparing ? 'BACK TO THE EDIT' : 'COMPARE';
  $('save').disabled = !!comparing;
  const ls = $('linkState');
  ls.textContent = link.linked ? 'LINKED: you hear the FM-1'
      + (mirror && mirror.clock ? '' : ' (CLK OUT off on the FM-1: GLO, MIDI. The page follows PLAY with it on)')
    : link.fm1 ? 'linking…' : fm1.ready ? 'FM-1 connected · sim plays' : 'sim only';
  ls.className = 'wm-status' + (link.linked ? ' on' : '');
  $('link').checked = !!link.fm1;
  for (const [id, b] of [['nameUp', link.cur.up], ['nameLo', link.cur.lo]]) {   // (not while being typed in)
    const el = $(id);
    if (document.activeElement !== el) el.value = nameOf(b);
    el.disabled = !!comparing;
  }
  const single = link.cur.pf[0] === 0;
  if (single && part !== 'up') { part = 'up'; syncPanel(); }
  lcd.update();                            // the screen: the program, the state
  $('part').textContent = `EDIT ${PART_TAG[part]}`;
  $('part').disabled = single;
  showOct();
  $('undo').disabled = !undoStack.length || !!comparing;
  backend.show(link.cur, part);            // the panel shows the sound (the part edited; U+L: UPPER's)
  legends();
}

// ---- the panel edits (P2): a turn into the edit buffer, the link sends it on ----
const undoStack = [];                      // the sound as each turn started (newest last)
function pushUndo() {
  const s = soundCopy(link.cur), top = undoStack[undoStack.length - 1];
  if (top && soundEqual(top, s)) return;   // (a turn that changed nothing kept nothing)
  undoStack.push(s);
  if (undoStack.length > UNDO_MAX) undoStack.shift();
}
function undo() {
  if (!link || comparing || !undoStack.length) return;
  link.load(undoStack.pop());              // (the sim at once; linked, the FM-1 too)
  soundUi();
}
backend.onGesture = (p, begin) => { if (begin && link && !comparing) pushUndo(); };
backend.onEdit = (p, raw) => {
  if (!link) return;
  if (comparing) { status('Comparing: press BACK TO THE EDIT (EXTENDED › PATCH) first, then edit.', true); scheduleUi(); return; }
  if (applyEdit(link.cur, p, raw, link.cur.pf[0] === 0 ? 'up' : part)) { link.tick(); scheduleUi(); }
};
// EDIT U -> L -> U+L (DUAL / SPLIT): the part the panel edits. The sim's own PANEL (PERFORM 1/2, KNOB 4) is set the
// same, so the oscillator views and the CTRL legends show that part. One detent at a time (PANEL stops at its ends)
const PANEL_IDX = { up: 0, lo: 1, both: 2 };   // mv_ui.h MV_UI_UPPER / LOWER / BOTH
let panelT = 0;
function syncPanel() {
  const M = engine && engine.M;
  if (!M || typeof M._wsim_cell !== 'function') return;
  const pg = pageOf('PERFORM', 0);
  if (pg < 0) return;
  clearTimeout(panelT);
  const step = () => {
    const c = cellOf(pg, 3);
    const d = c ? PANEL_IDX[part] - c.idx : 0;
    if (!d || M.ccall('wsim_goto', 'number', ['number'], [pg]) < 0) return;
    engine.enc(ENC_KNOB4, d > 0 ? 1 : -1);
    panelT = setTimeout(step, 120);
  };
  step();
}
// the firmware's pages and cells (sim/mv_tiles.c): a page by title and sub-page; a column's cell (kind, idx, label)
const pageIdx = new Map();
function pageOf(title, sub) {
  const k = `${title}/${sub}`;
  if (pageIdx.has(k)) return pageIdx.get(k);
  const M = engine.M, n = M.ccall('wsim_npages', 'number', [], []);
  let r = -1;
  for (let i = 0; i < n && r < 0; i++)
    if (M.ccall('wsim_page_title', 'string', ['number'], [i]) === title && (M.ccall('wsim_page_sub', 'number', ['number'], [i]) & 255) === sub) r = i;
  pageIdx.set(k, r);
  return r;
}
function cellOf(page, col) {
  const M = engine.M, p = M.ccall('wsim_cell', 'number', ['number', 'number'], [page, col]);
  if (!p) return null;
  const q = new Int32Array(M.HEAPU8.buffer, p, 5);
  return { w: q[0], n: q[1], idx: q[2], lab: M.UTF8ToString(p + 20, 16), val: M.UTF8ToString(p + 36, 16) };
}
// OSC 1 / OSC 2 CTRL 1 / 2: the firmware's names for the wave (SUPER SAW: DETUNE MIX, SAW: SHAPE LFO1 ...)
const LEGENDS = [['osc1_c1', 'OSC 1', 1], ['osc1_c2', 'OSC 1', 2], ['osc2_c1', 'OSC 2', 1], ['osc2_c2', 'OSC 2', 2]];
function legends() {
  if (!engine || typeof engine.M._wsim_cell !== 'function') return;
  for (const [key, title, col] of LEGENDS) {
    const pg = pageOf(title, 0), c = pg >= 0 ? cellOf(pg, col) : null;
    const el = document.querySelector(`jt-knob[param="${key}"] .jt-legend`);
    const t = c && c.lab && c.lab !== '-' ? c.lab : `CTRL ${col}`;
    if (el && el.textContent !== t) el.textContent = t;
  }
}

// ---- the wheels (P4, Kris 19 Dec 2026): BEND and MOD are performance MIDI, never saved ----
// They go where the keys go (the same channel, so the same parts hear them): the sim (wsim_midi), or, linked, the
// FM-1 (unpaced, as the notes) and the muted sim too (its screen shows it). The engine's bend and mod wheel are the
// whole engine's (mvance.c: eng.bend14, eng.wheel), so one message serves SINGLE, DUAL and SPLIT. To the FM-1 the bend
// goes when its top 7 bits change, or at the centre (as the SMK-37's wheel, mvance.c); the sim takes every value.
// The on-screen wheels follow a MIDI keyboard's wheels and the FM-1's own (the SMK-37's) for display (jt-wheel.js).
const KEY_CH = 0;                          // the channel the page's keys play on (channel 1)
let bendFm1 = 8192;                        // the last bend sent to the FM-1
function wheelOut(m) {
  if (link && link.linked && fm1.out) {
    if ((m[0] & 0xf0) === 0xe0) {
      const v = m[2] << 7 | m[1];
      if ((v >> 7) !== (bendFm1 >> 7) || (v === 8192 && bendFm1 !== 8192)) { bendFm1 = v; fm1.sendNow(new Uint8Array(m)); }
    } else fm1.sendNow(new Uint8Array(m));
  }
  if (engine) engine.midi(m[0], m[1], m[2]);   // (the sim: heard, or muted while linked)
}
backend.onPerf = (kind, v) => {
  if (kind === 'bend') wheelOut([0xe0 | KEY_CH, v & 0x7f, (v >> 7) & 0x7f]);
  else if (kind === 'mod') wheelOut([0xb0 | KEY_CH, 1, v & 0x7f]);
};
function bendCentre() {                    // never a bend left hanging: Link on / off, the page closing
  wheelOut([0xe0 | KEY_CH, 0, 64]);
  backend.status({ wheel: { bend: 8192 } });
}
// a wheel seen on a MIDI input (a keyboard, or the FM-1's own): the on-screen one follows (display only)
function wheelSeen(d) {
  if ((d[0] & 0xf0) === 0xe0 && d.length >= 3) backend.status({ wheel: { bend: d[2] << 7 | d[1] } });
  else if ((d[0] & 0xf0) === 0xb0 && d[1] === 1 && d.length >= 3) backend.status({ wheel: { mod: d[2] } });
}
addEventListener('pagehide', bendCentre);

// ---- the screen (lcd.js): its HOME lines and its MENU ----
function screenState() {
  if (!link) return { mode: 'OUTPUT', patch: 'STARTING…', perf: '', link: '', dots: '' };
  const m = modified();
  return {
    mode: comparing ? 'COMPARE' : 'OUTPUT',
    patch: `${link.linked ? 'FM-1' : 'SIM'} ${String(prog + 1).padStart(2, '0')} ${nameOf(link.cur[part === 'lo' ? 'lo' : 'up']) || '—'}`,
    perf: `${KEY_MODE[link.cur.pf[0]] || 'SINGLE'} · EDIT ${PART_TAG[part]}`,
    link: link.linked ? 'FM-1 LINKED' : link.fm1 ? 'LINKING' : fm1.ready ? 'FM-1 READY' : 'SIM',
    dots: comparing ? '' : m ? '● EDITED' : lib ? 'LIBRARY' : '',
  };
}
const onOff = (b) => (b ? 'ON' : 'OFF');
const SCREEN_ROWS = {
  PATCH: [
    { label: 'LOAD .SYX…', act: () => $('syxFile').click() },
    { label: 'DOWNLOAD .SYX', act: () => { saveSyx(); lcd.message('DOWNLOAD', '.SYX'); } },
    { label: 'WRITE TO FM-1…', act: () => write(), hint: () => (fm1.out ? '›' : 'NO FM-1') },
    { label: 'KEEP IN LIBRARY', act: () => keep(), hint: () => (lib ? '›' : '—') },
    { label: 'INIT', act: () => initSound() },
    { label: 'UNDO', act: () => undo(), hint: () => String(undoStack.length) },
    { label: 'REVERT', act: () => revert() },
    { label: 'COMPARE', act: () => compare(), hint: () => onOff(!!comparing) },
  ],
  PERFORM: [
    { param: 'pf_mode' }, { label: 'EDIT', get: () => PART_TAG[part], set: (d) => stepPart(d) },
    { param: 'pf_split' }, { param: 'pf_bal' }, { param: 'pf_vsplit' }, { param: 'pf_arp' },
  ],
  KEYS: [
    { label: 'OCTAVE', get: () => $('oct-val').textContent, set: (d) => octStep(d) },
    { param: 'bend_up' }, { param: 'bend_down' },
  ],
  SYSTEM: [
    { label: 'FM-1', get: () => (fm1.out ? fm1.out.name.toUpperCase().slice(0, 14) : 'NOT FOUND') },
    { label: 'CONNECT', act: () => connect(false), hint: () => (fm1.ready ? 'OK' : '›') },
    { label: 'LINK', get: () => onOff(!!(link && link.fm1)), set: (d) => setLink(d > 0) },
    { label: 'SIM AUDIO', get: () => onOff(!!(engine && engine.audioOn)), set: (d) => { if (d > 0) startAudio(); } },
    { label: 'LIBRARY', act: () => window.open('../library.html', 'mvance-library') },
  ],
};
const lcd = mountLcd($('lcd'), { state: screenState, step: (d) => stepProgram(d), rows: SCREEN_ROWS });
// INIT: the init patch on both parts, the default performance (as the FM-1's SAVE MODE INIT, Kris 3 Dec)
function initSound() {
  if (!link || !dropEdit()) return;
  open({ up: Uint8Array.from(PATCH_INIT), lo: Uint8Array.from(PATCH_INIT), pf: Uint8Array.from(PERF_DEF) }, 'INIT');
  lcd.message('INIT', 'INIT PATCH');
}
// MENU › PATCH › LOAD .SYX: a file's first program becomes the sound (as ?load=)
$('syxFile').addEventListener('change', async (e) => {
  const f = e.target.files && e.target.files[0];
  e.target.value = '';
  if (!f || !link || !dropEdit()) return;
  try {
    const items = parseBankFile(new Uint8Array(await f.arrayBuffer()));
    if (!items.length) throw new Error('no JP-8000/8080 patch in it');
    open(soundOf(items[0]), f.name);
    lcd.message('LOADED', items.length > 1 ? `1 OF ${items.length}` : f.name.toUpperCase().slice(0, 14));
    status(`${f.name}: ${items.length > 1 ? `its first program of ${items.length}` : 'loaded'}. LINK to hear it on the FM-1; WRITE keeps it there.`, 'ok');
  } catch (err) { status(`could not load ${f.name}: ${err.message}`, true); lcd.message('LOAD FAILED', ''); }
});
function stepPart(d) {
  if (link && link.cur.pf[0] === 0) { lcd.message('EDIT', 'SINGLE: U'); return; }
  const order = ['up', 'lo', 'both'];
  part = order[(order.indexOf(part) + d + 3) % 3];
  syncPanel(); soundUi();
}

// ---- the sound ----
// a new sound to edit: it becomes base and plays (sim; linked: the FM-1 too)
function open(sound, label, from) {
  comparing = null; base = soundCopy(sound); what = label; lib = from || null;
  undoStack.length = 0;                    // (Undo is within one sound: a new one starts it again)
  link.load(base);
  soundUi();
}
// the names: a patch's first 16 bytes, ASCII 32..125 (as the FM-1's SAVE page); each keystroke is an edit
const nameBytes = (str) => Array.from((str + ' '.repeat(16)).slice(0, 16), (c) => { const v = c.charCodeAt(0); return v >= 32 && v <= 125 ? v : 32; });
function setName(lower, str) {
  if (!link || comparing) return;
  const s = soundCopy(link.cur);
  (lower ? s.lo : s.up).set(nameBytes(str), 0);
  link.load(s);
}
function revert() { if (link && base) { comparing = null; link.load(base); } }
function compare() {                       // as opened, then back to the edit
  if (!link || !base) return;
  if (comparing) { const e = comparing; comparing = null; link.load(e); }
  else { comparing = soundCopy(link.cur); link.load(base); }
  soundUi();
}
// LINK with edits here (Kris 19 Dec 2026, F2 Q4): send them to the FM-1, or read the FM-1's sound and settings
// ('page' | 'fm1' | null: cancelled). No edits: the FM-1's are read, nothing asked
function askLead() {
  const dlg = $('linkAsk');
  if (!dlg || typeof dlg.showModal !== 'function')
    return Promise.resolve(confirm('Send this edit to the FM-1? (Cancel reads the FM-1\'s sound instead)') ? 'page' : 'fm1');
  return new Promise((res) => {
    const done = (v) => { dlg.close(); res(v); };
    dlg.querySelector('[data-lead=page]').onclick = () => done('page');
    dlg.querySelector('[data-lead=fm1]').onclick = () => done('fm1');
    dlg.querySelector('[data-lead=cancel]').onclick = () => done(null);
    dlg.oncancel = (e) => { e.preventDefault(); done(null); };   // (Esc)
    dlg.showModal();
  });
}
async function setLink(on) {
  if (!link) return;
  if (on) {
    if (link.fm1) return;
    if (comparing) { link.load(comparing); comparing = null; }   // (the edit, not the opened sound, is the one asked about)
    let lead = 'fm1';
    if (modified() || link.stEdited) {
      lead = await askLead();
      if (!lead || !fm1.ready) { $('link').checked = false; soundUi(); return; }
    }
    allNotesOff(); bendCentre();
    if (lead === 'fm1') lib = null;        // (the FM-1's sound comes in: the library's is no longer the one edited)
    link.linkFm1((m) => fm1.sendNow(m), lead);
    mirror.start();                        // (the panel reads the FM-1's tracks once its sound is adopted: onTrack)
    engine.muted = true;                   // (you hear the FM-1)
    status(lead === 'page' ? 'Linking: sending this edit to the FM-1...' : 'Linking: reading the FM-1\'s sound...');
  } else {
    allNotesOff(); bendCentre();
    link.unlinkFm1(); mirror.stop(); engine.muted = false;
    if (seq) seq.readAll();                // (the panel shows the sim's tracks again)
    status('Unlinked: the sim plays the edit again; the FM-1 keeps what it has.', 'ok');
  }
  soundUi();
}
// a new program plays (here or on the FM-1): what is edited from now, its sound the new base once its reports are in.
// (Kris 19 Dec 2026: ◂ ▸ linked sent the Program Change and left base at the old program. The FM-1 does not echo a
// Program Change it receives (mvance.c prog_select, send 0), so fm1Program never ran and the new program's sound
// counted as an edit: "Drop the changes" at the next step)
function newProgram(label, ms) {
  comparing = null; lib = null; what = label; base = null;
  undoStack.length = 0;
  clearTimeout(newProgram.t);
  newProgram.t = setTimeout(() => { if (link) { base = soundCopy(link.cur); soundUi(); } }, ms);
}
function fm1Program(n) {                   // PRESETS turned on the FM-1 (linked): its reports bring the sound here
  if (!link || !link.linked) return;
  const lost = modified() && !comparing;
  prog = n;
  newProgram(`FM-1 program ${n + 1}`, 600);   // (its reports take a moment)
  soundUi();
  status(`The FM-1 changed to program ${n + 1}` + (lost ? ': the edit here went too, as on the FM-1.' : '.'), lost ? true : 'ok');
}
// ◂ ▸: the program down / up. Linked: a Program Change to the FM-1 (its new sound then comes here, fm1Program);
// else the sim's PRESETS knob, one detent (its new sound comes through the link's reports)
function stepProgram(d) {
  if (!link || busy) return;
  if (!dropEdit()) return;
  prog = (prog + d + NPROG) % NPROG;
  lcd.message('PROGRAM', String(prog + 1));
  if (link.linked && fm1.out) {
    fm1.sendNow(new Uint8Array([0xc0, prog]));
    newProgram(`FM-1 program ${prog + 1}`, 600);
    soundUi(); return;
  }
  newProgram(`the sim's program ${prog + 1}`, 400);
  engine.enc(ENC_PRESETS, d);
  soundUi();
}
// Write to slot: the edit into program slot n on the FM-1 (it saves it to flash when nothing sounds)
async function write() {
  if (!link || !fm1.out || busy) return;
  const a = prompt('Write the edit into FM-1 program slot (1-64):', String(prog + 1));
  if (a == null) return;
  const n = parseInt(a, 10) - 1;
  if (!(n >= 0 && n < NPROG)) { status(`"${a}" is not a slot (1-64).`, true); return; }
  if (!confirm(`Write "${nameOf(link.cur.up)}" into program ${n + 1} on the FM-1? What is there now is replaced.`)) return;
  busy = true; link.hold = true; soundUi();
  try {
    await fm1.sendSlots([[itemFromSound(link.cur), n]]);
    base = soundCopy(link.cur); what = `FM-1 program ${n + 1}`;
    status(`Written to program ${n + 1}. The FM-1 saves it a moment after (when nothing sounds); the library's Read shows it.`, 'ok');
  } catch (e) { status(e.message, true); }
  link.hold = false; busy = false; soundUi();
}
function saveSyx() {                       // the edit as one program (03 00: slot 1), a file the library opens
  if (!link) return;
  const ms = perfMsgs(itemFromSound(link.cur), 0x03, 0x00), out = new Uint8Array(ms.reduce((t, m) => t + m.length, 0));
  let o = 0; for (const m of ms) { out.set(m, o); o += m.length; }
  const a = document.createElement('a');
  a.href = URL.createObjectURL(new Blob([out], { type: 'application/octet-stream' }));
  a.download = (nameOf(link.cur.up).trim().replace(/[^\w.-]+/g, '_') || 'jt80x0') + '.syx';
  a.click();
  setTimeout(() => URL.revokeObjectURL(a.href), 1000);
}

// ---- the library: Edit comes in, Keep goes back ----
const chan = typeof BroadcastChannel === 'function' ? new BroadcastChannel('mvance-edit') : null;
let incoming = null;                       // an Edit that came before the sim was ready
let keepT = 0;
function fromLibrary(m) {
  const sound = { up: Uint8Array.from(m.sound.up), lo: Uint8Array.from(m.sound.lo), pf: Uint8Array.from(m.sound.pf) };
  if (!dropEdit()) { status(`Not opened: "${m.name}" from the library (the edit here was kept).`, true); return; }
  open(sound, m.where, { id: m.id, where: m.where });   // (linked: it goes to the FM-1 too)
  showPage('patch');
  status(`Opened ${m.name} from the library. KEEP IN LIBRARY (EXTENDED › PATCH) puts the edit back into ${m.where}.`, 'ok');
  window.focus();
}
if (chan) {
  chan.onmessage = (e) => {
    const m = e.data || {};
    if (m.type === 'edit') {
      chan.postMessage({ type: 'took', id: m.id });
      if (link && link.sim.has) fromLibrary(m); else incoming = m;   // (before the sim's first dump: after it)
    } else if (m.type === 'kept' && lib && m.id === lib.id) {
      clearTimeout(keepT);
      if (m.ok) { base = soundCopy(link.cur); status(`Kept in the library: ${lib.where}. Send there writes it to the FM-1.`, 'ok'); }
      else status(`The library did not keep it: ${m.why}`, true);
      soundUi();
    }
  };
}
function keep() {
  if (!lib || !chan || !link) return;
  chan.postMessage({ type: 'keep', id: lib.id, sound: { up: Array.from(link.cur.up), lo: Array.from(link.cur.lo), pf: Array.from(link.cur.pf) } });
  clearTimeout(keepT);
  keepT = setTimeout(() => status('The library page is closed (or was reloaded): open the program there with Edit again, '
                                  + 'or DOWNLOAD .SYX and open that in the library.', true), KEEP_WAIT_MS);
}

// ---- the keys: Z S X ... (F3..G5) to the sim's 27 keys, or, linked, to the FM-1 over MIDI in the octave set ----
const ROW = 'zsxdcvgbhnjm,l.;/', KEY0_MIDI = 53;   // key 0 = F3 (mvance.c KEY0)
const NOTE = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];
const held = new Int16Array(27).fill(-1);          // linked: the MIDI note each key sounds on the FM-1 (-1 = up)
let noteMask = 0;
function noteKey(i, on) {
  if (link && link.linked && fm1.out) {    // (the sim too, muted: its keys light)
    if (on) {
      const n = KEY0_MIDI + i + 12 * oct;
      if (n < 0 || n > 127) return;
      held[i] = n;
      fm1.sendNow(new Uint8Array([0x90, n, 100])); if (mirror) mirror.note(0x90, n, 100);
    } else if (held[i] >= 0) {             // (off the note sent, wherever the octave is now)
      fm1.sendNow(new Uint8Array([0x80, held[i], 0])); if (mirror) mirror.note(0x80, held[i], 0);
      held[i] = -1;
    }
    return;
  }
  if (!engine) return;
  noteMask = on ? noteMask | (1 << i) : noteMask & ~(1 << i);
  engine.keys(noteMask);
}
function allNotesOff() {                   // nothing left sounding where the keys played (Link on / off)
  for (let i = 0; i < 27; i++) noteKey(i, false);
  noteMask = 0; if (engine) engine.keys(0);
}
// OCT − / +: the sim's own OCT buttons (its keys move) and, linked, the octave the keys play the FM-1 in
function octStep(d) {
  const o = Math.max(-2, Math.min(2, oct + d));
  if (o === oct) return;
  oct = o;
  if (engine) { const b = d > 0 ? BTN_OCT_UP : BTN_OCT_DOWN; engine.btn(b, 1); engine.btn(b, 0); }   // (linked too: the muted
                                           // sim keeps the same octave, so unlinking changes nothing)
  showOct();
  lcd.message('OCTAVE', $('oct-val').textContent);
}
function showOct() { const n = 60 + 12 * oct; $('oct-val').textContent = `${NOTE[n % 12]}${Math.floor(n / 12) - 1}`; }
const typing = (e) => e.target && e.target.closest && e.target.closest('input[type=text],input[type=search],input[type=number],textarea,select');
addEventListener('keydown', (e) => {
  if (typing(e)) return;
  const i = ROW.indexOf(e.key);
  if (i >= 0 && !e.repeat) noteKey(i, true);
  else if (e.key === '[') octStep(-1);
  else if (e.key === ']') octStep(1);
});
addEventListener('keyup', (e) => { const i = ROW.indexOf(e.key); if (i >= 0 && !typing(e)) noteKey(i, false); });

// ?load=/path.syx (same site only: a leading /, so a link cannot make the page fetch from elsewhere)
async function loadUrl() {
  const u = new URLSearchParams(location.search).get('load');
  if (!u || !u.startsWith('/') || u.startsWith('//')) return;
  const name = decodeURIComponent(u.split('/').pop());
  try {
    const r = await fetch(u);
    if (!r.ok) throw new Error(`HTTP ${r.status}`);
    const it = parseBankFile(new Uint8Array(await r.arrayBuffer()))[0];
    if (!it) throw new Error('no JP-8000/8080 patch in it');
    open(soundOf(it), name);
    status(`${name} is playing here. LINK to hear it on the FM-1; WRITE keeps it there.`, 'ok');
  } catch (e) { status(`could not load ${name}: ${e.message}`, true); }
}

function startAudio() {
  if (!engine) return;
  engine.startAudio().then(() => { $('audio').textContent = '▶ AUDIO ON'; $('audio').classList.add('on'); })
    .catch((e) => { $('audio').textContent = '⚠ AUDIO FAILED'; console.error('Start audio failed:', e); });
}

async function start() {
  try { engine = await startEngine({ base: './', stamp: '?v=20261229120836', screen: null }); }
  catch (e) {                              // no simulator built: nothing to play or edit
    $('nosim').hidden = false;
    console.warn('JT-80x0 page: no simulator:', e.message);
    return;
  }
  engine.onAudio = lcd.audio;               // the screen's trace: the sim's output
  link = new Link({
    simSend: (m) => engine.sysexIn(m),
    onChange: (why, dev) => {
      if (why === 'adopt') {               // a device's sound became the edit buffer
        comparing = null; base = soundCopy(link.cur); undoStack.length = 0;
        if (dev === 'fm1') { what = "the FM-1's sound"; status('Linked: the FM-1\'s sound is here. Its knobs show on the panel and the tiles; the tiles turn it.', 'ok'); seq.readAll(); }
        else if (incoming) { const m = incoming; incoming = null; fromLibrary(m); }   // (an Edit waited for the sim)
        else loadUrl();
        soundUi();
      } else if (why === 'linked' && dev === 'fm1') {   // (LINK, sending this edit: the FM-1 has it at the next ticks)
        status('Linked: the FM-1 now plays this edit (not saved there: WRITE does that).', 'ok'); seq.readAll(); soundUi();
      } else if (why === 'st-old' && dev === 'fm1') {
        status('Linked. This FM-1\'s firmware cannot take its settings from the page (greyed): update it to edit them here.');
      } else if (why === 'st-part' && dev === 'fm1') {
        status('Linked. This FM-1\'s firmware takes REVERB and OUT GAIN from the page, not the arp, TEMPO, PATCH VELO and CLICK (greyed): update it to edit them here.');
      } else scheduleUi();
    },
  });
  // the mirror is fed by the Sequences panel (a second reader would cut the panel's reads short)
  mirror = new Mirror({ simSysex: (m) => engine.sysexIn(m), simMidi: (st, d1, d2) => engine.midi(st, d1, d2), onState: scheduleUi });
  seq = mountSeq($('seq'), { dev: seqDev, status,
    onTrack: (tt, c, h) => { if (seqDev().kind === 'fm1') mirror.track(tt, c, h); } });
  engine.onSysEx = (m) => {                // area 04: the panel's (only while it works on the sim); the rest: the link's
    if (m[5] === 0x12 && m[6] === 0x04) { if (seqDev().kind === 'sim') seq.feed(m); return; }
    link.fromSim(m);
  };
  link.linkSim();
  seq.readAll();
  setInterval(() => link.tick(), GAP_MS);
  // linked: a setting the link carries and this FM-1 has (link.js stHas) turns the FM-1's; the rest is greyed
  const fm1Locked = (key) => !!(link && link.fm1) && !(key in SET_AT && link.stHas(SET_AT[key]));
  mountGlobals(engine.M, $('globals'), { linked: () => !!(link && link.fm1), locked: fm1Locked });   // GLOBALS (Kris 19 Dec)
  // the FX row's firmware cells (Kris 19 Dec): data-cell="TITLE/sub/col"; data-global: an FM-1 setting (REVERB, OUT
  // GAIN), not the sound's, so greyed while linked to one that cannot take it (the sync rates are the sound's)
  mountCells(engine.M, [...document.querySelectorAll('[data-cell]')].map((el) => {
    const [title, sub, col] = el.dataset.cell.split('/');
    return { el, title, sub: Number(sub), col: Number(col), global: el.hasAttribute('data-global') };
  }), { locked: (c) => c.global && fm1Locked(cellKey(c.title, c.sub, c.col)) });
  mountOscView(engine.M, $('osc1View'), { title: 'OSC 1' });               // the oscillator views (Kris 19 Dec, A)
  mountOscView(engine.M, $('osc2View'), { title: 'OSC 2' });
  wtPanel = mountWt($('wt'), { M: engine.M, status,
    useOsc1: () => {                         // the edit's OSC1 WAVE to WT (an ordinary edit: Revert undoes it)
      if (!link || comparing) return;
      const s = soundCopy(link.cur);
      s.up[OSC1_WAVE] = WAVE_WT;
      link.load(s);
      status('OSC1 WAVE is WT in the edit: turn OSC1 CTRL1 (SCAN) on the tiles to sweep the wavetable.', 'ok');
    },
    note: () => (link && link.fm1 ? '(Linked: you hear the FM-1, which has no audition bank yet: unlink to hear it here.)' : '') });
  genPanel = mountGen($('gen'), { status, base: 'bank/', stamp: '?v=20261229120836',
    open: (sound, label) => {
      if (!dropEdit()) return;
      startAudio();                          // (a click: audio may start)
      open(sound, label);
    },
    notes: (st, d1, d2) => {
      if (link && link.linked && fm1.out) { fm1.sendNow(new Uint8Array([st, d1, d2])); if (mirror) mirror.note(st, d1, d2); }
      else engine.midi(st, d1, d2);
    },
    editSound: () => (link ? soundCopy(link.cur) : null),
    canSend: () => !!fm1.out && !busy,
    sendBank: async (pairs) => {
      busy = true; if (link) link.hold = true; soundUi();
      try { await fm1.sendSlots(pairs); } finally { if (link) link.hold = false; busy = false; soundUi(); }
    },
  });
  if (chan) chan.postMessage({ type: 'hello' });   // (an Edit sent while this page was opening comes again)
  // the FM-1, found by name as the simulator page did (the browser may ask for MIDI with SysEx first)
  if (navigator.requestMIDIAccess) connect(true);
  soundUi();
}

// ---- OSC TABLE: shown only while that oscillator's WAVEFORM is WT (Kris 19 Dec 2026) ----
const WT_WAVE = { osc1_wave: ['osc1Table', 8, 10], osc2_wave: ['osc2Table', 5, 5] };   // [the TABLE, WT's index, the
                                           // last index]: mv_params.h MV_N_OSC1_WAVE / MV_N_OSC2_WAVE
for (const [key, [id, wt, last]] of Object.entries(WT_WAVE)) {
  const show = (norm) => { $(id).hidden = Math.round(norm * last) !== wt; };
  bridge.subscribe(key, show);
  show(bridge.get(key));
}

// ---- EXTENDED: one page at a time, the last one shown remembered; the button shows / hides it all ----
const TAB_KEY = 'mvance-app-ext';
const tabs = [...document.querySelectorAll('.ext-tab')];
const pages = [...document.querySelectorAll('.ext-page')];
function showPage(name) {
  if (!pages.some((p) => p.dataset.page === name)) name = 'patch';   // (a remembered tab that is gone: PATCH)
  for (const p of pages) p.hidden = p.dataset.page !== name;
  for (const t of tabs) {
    const on = t.dataset.page === name;
    t.setAttribute('aria-selected', String(on));
    t.querySelector('jt-led').toggleAttribute('on', on);
  }
  try { localStorage.setItem(TAB_KEY, name); } catch { /* (storage off) */ }
  dispatchEvent(new Event('resize'));      // (canvases sized while hidden: the rolls, the wavetable pictures)
  if (name === 'wt' && wtPanel) wtPanel.redraw();
  if (name === 'gen' && genPanel) genPanel.redraw();
}
tabs.forEach((t) => t.addEventListener('click', () => showPage(t.dataset.page)));
showPage((() => { try { return localStorage.getItem(TAB_KEY) || 'patch'; } catch { return 'patch'; } })());
const extBtn = $('ext-toggle'), ext = $('ext-stage');
extBtn.addEventListener('click', () => {
  ext.hidden = !ext.hidden;
  extBtn.setAttribute('aria-expanded', String(!ext.hidden));
  extBtn.querySelector('jt-led').toggleAttribute('on', !ext.hidden);
  if (!ext.hidden) { dispatchEvent(new Event('resize')); ext.scrollIntoView({ behavior: 'smooth', block: 'nearest' }); }
});

// ---- wiring ----
$('connect').addEventListener('click', () => connect(false));
$('outSel').addEventListener('change', usePorts);
$('inSel').addEventListener('change', usePorts);
$('link').addEventListener('change', () => setLink($('link').checked));
$('audio').addEventListener('click', startAudio);
$('keep').addEventListener('click', keep);
$('write').addEventListener('click', write);
$('revert').addEventListener('click', revert);
$('compare').addEventListener('click', compare);
$('save').addEventListener('click', saveSyx);
$('part').addEventListener('click', () => stepPart(1));
$('undo').addEventListener('click', undo);
addEventListener('keydown', (e) => {         // Ctrl+Z (Cmd+Z): Undo, unless typing in a field
  if ((e.ctrlKey || e.metaKey) && !e.shiftKey && e.key.toLowerCase() === 'z' && !typing(e)) { e.preventDefault(); undo(); }
});
document.querySelectorAll('[data-nav]').forEach((b) => b.addEventListener('click', () => lcd[b.dataset.nav]()));
document.querySelectorAll('[data-oct]').forEach((b) => b.addEventListener('click', () => octStep(Number(b.dataset.oct))));
$('nameUp').addEventListener('input', (e) => setName(false, e.target.value));
$('nameLo').addEventListener('input', (e) => setName(true, e.target.value));
for (const id of ['nameUp', 'nameLo']) $(id).addEventListener('blur', soundUi);   // (shows it as kept: trimmed)
addEventListener('beforeunload', (e) => { if (modified() && !comparing) { e.preventDefault(); e.returnValue = ''; } });
showOct();
start();
