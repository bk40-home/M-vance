// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// JT-80x0 backend for the JT-8000 panel's bridge (bridge.js): the panel's controls and JT-80x0's sound.
// (Kris 19 Dec 2026: claude/jt80x0-web-app-proposal-2026-12-19.md, revision 1: P1 shows, P2 edits.)
//
//   show(sound, part)   the sound being edited (bank-model.js soundOf: { up, lo, pf }) onto the controls: each
//                       parameter's bytes (params.gen.js off / size / bmin / bmax; pf for the performance bytes)
//                       as the bridge's 0..1 value. part: 'up', 'lo' or 'both' (both shows UPPER)
//   send(key, norm)     a control turned: the page's onEdit(p, raw) gets the parameter and its new stored value
//                       (the page writes it into the edit buffer: applyEdit below, then the link sends it on)
//   gesture(key, begin) a turn's start / end: the page's onGesture (Undo keeps the sound as a gesture starts)
//   perf(kind, v)       the wheels: the page's onPerf (MIDI where the keys go); status(st): wheels seen elsewhere
//
// The bytes <-> 0..1 law: a parameter's stored range bmin..bmax maps straight onto 0..1 (the table's min..max are
// the same range less the centre, for the display), so the norm is exact for every stored value. A two-byte value
// (the morph / velocity offsets, 0..254) is high (0/1) * 128 + low, as mv_params.h says.
import { allParams } from "../params.js";

/** TONE, MULTI-FX and DELAY are one chain: UPPER's bytes, whatever part is edited (mv_ui.h PERFORM). (PATCH GAIN is
 *  on the TONE page.) */
export const UPPER_ONLY = new Set(["tone_bass", "tone_treble", "patch_gain", "mfx_type", "mfx_level",
                                   "dly_type", "dly_time", "dly_fbk", "dly_level"]);

/** The patch a parameter of part `part` lives in ('both' reads UPPER). */
const partOf = (p, part) => (UPPER_ONLY.has(p.key) || part !== "lo" ? "up" : "lo");

/** A parameter's stored value in a sound: the patch's byte(s), or the performance byte. */
export function rawOf(p, sound, part = "up") {
  if (p.pf !== undefined) return sound.pf[p.pf];
  const b = sound[partOf(p, part)];
  return p.size === 2 ? (b[p.off] & 1) * 128 + (b[p.off + 1] & 0x7f) : b[p.off];
}

/** Stored value -> the bridge's 0..1 (clamped to the stored range). */
export function normOf(p, raw) {
  const span = p.bmax - p.bmin;
  if (span <= 0) return 0;
  return Math.min(1, Math.max(0, (raw - p.bmin) / span));
}

/** 0..1 -> the stored value. */
export function rawFromNorm(p, norm) {
  return p.bmin + Math.round(Math.min(1, Math.max(0, norm)) * (p.bmax - p.bmin));
}

/** Write a parameter's stored value into a sound (in place): the performance byte, or the patch byte(s) of the part
 *  edited ('both': UPPER and LOWER; the FX chain: UPPER only). Returns true when a byte changed. */
export function applyEdit(sound, p, raw, part = "up") {
  raw = Math.min(p.bmax, Math.max(p.bmin, Math.round(raw)));
  let changed = false;
  const put = (b, i, v) => { if (b[i] !== v) { b[i] = v; changed = true; } };
  if (p.pf !== undefined) { put(sound.pf, p.pf, raw); return changed; }
  const parts = UPPER_ONLY.has(p.key) ? ["up"] : part === "both" ? ["up", "lo"] : [part === "lo" ? "lo" : "up"];
  for (const k of parts) {
    const b = sound[k];
    if (p.size === 2) { put(b, p.off, raw >> 7); put(b, p.off + 1, raw & 0x7f); }
    else put(b, p.off, raw);
  }
  return changed;
}

export class MvanceBackend {
  constructor() {
    this.byKey = new Map(allParams().map((p) => [p.key, p]));
    this.onEdit = null;                  // (p, raw): set by the page (app.js)
    this.onGesture = null;               // (p, begin)
    this.onPerf = null;                  // (kind, v): the wheels (P4)
  }

  connect(onRemote, onMod, onInfo, onScope, onStatus) {
    Object.assign(this, { onRemote, onMod, onInfo, onScope, onStatus });
  }

  /** The sound onto the controls ("snapshot": no flash; a control being dragged still ignores it). */
  show(sound, part = "up", source = "snapshot") {
    if (!sound || !this.onRemote) return;
    for (const p of allParams()) this.onRemote(p.key, normOf(p, rawOf(p, sound, part)), source);
  }

  info(i) { this.onInfo?.(i); }

  send(key, norm) {
    const p = this.byKey.get(key);
    if (p) this.onEdit?.(p, rawFromNorm(p, norm));
  }
  gesture(key, isBegin) {
    const p = this.byKey.get(key);
    if (p) this.onGesture?.(p, isBegin);
  }
  /** The wheels (jt-wheel.js): 'bend' 0..16383 or 'mod' 0..127, at most one a frame; the page sends them (P4). */
  perf(kind, v) { this.onPerf?.(kind, v); }
  /** A wheel seen on a MIDI input: the on-screen wheels follow (bridge.onStatus: { wheel: { bend, mod } }). */
  status(st) { this.onStatus?.(st); }
  action(_name, _args) { /* P3: the screen's menu */ }
}
