// SPDX-License-Identifier: GPL-3.0-only
// sim/seq-auto.js's gestures on a pretend canvas (no browser): a line (shift + drag), a point's shape (keys 1-4), a
// move keeping the shape, and the lane drawing its ramps (Kris 19 Dec: claude/jt80x0-seq-cc-ramps-proposal-2026-12-19.md, 5a).
//   node sim/seq-auto-test.mjs
import * as S from './seq-model.js';
import { AutoLane } from './seq-auto.js';

let checks = 0, fails = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL', what); } };
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

globalThis.getComputedStyle = () => ({ getPropertyValue: () => '' });
const ops = [];
const ctx = new Proxy({}, { get: (o, k) => (k in o ? o[k] : (...a) => { ops.push([k, ...a]); }), set: (o, k, v) => { o[k] = v; return true; } });
const L = {};
const cv = { clientWidth: 34 + 384, clientHeight: 133, width: 0, height: 0, tabIndex: -1, focus() {}, getContext: () => ctx,
  getBoundingClientRect: () => ({ left: 0, top: 0 }), addEventListener: (k, f) => { L[k] = f; } };
// 1 px a tick (W - 34 = 384 = 1 bar); a value's y: 3 + (1 - v / 127) * 127
const xy = (t, v) => ({ clientX: 34 + t + 0.5, clientY: 3 + (1 - v / 127) * 127, button: 0 });
let edits = [];
const lane = new AutoLane(cv, { onEdit: (pts, what) => edits.push([what, pts]), grid: () => 4, cc: () => 74 });
let clip = { bars: 1, root: null, quant: 1, name: '', events: [] };
const apply = () => { const [, pts] = edits.at(-1); clip = { ...clip, events: S.withPoints(clip.events, pts, 1) }; lane.draw(clip); };
lane.draw(clip);

// 1. shift + drag: LIN where it starts, STEP where it ends
L.pointerdown({ ...xy(0, 0), shiftKey: true }); L.pointermove(xy(192, 127)); L.pointerup();
check(edits.length === 1 && edits[0][0] === 'draw a line', `a line drawn (${edits[0] && edits[0][0]})`);
apply();
check(same(S.pointsOf(clip).map((p) => [p.t, p.v, p.s]), [[0, 0, 1], [192, 127, 0]]), `LIN at its start, STEP at its end (${JSON.stringify(S.pointsOf(clip))})`);
check(same(clip.events.map((e) => e.t), [1, 192]), 'on the wire: the LIN point a tick past its grid line');
// 2. the lane draws the ramp: a y half way at t = 96
ops.length = 0; lane.paint();
const ys = ops.filter((o) => o[0] === 'lineTo' && Math.abs(o[1] - (34 + 96)) < 0.01).map((o) => o[2]);
check(ys.length && Math.abs(ys[0] - (3 + (1 - S.rampValue(0, 127, 96, 192, 1) / 127) * 127)) < 0.01, 'the lane draws the ramp (half way at half the time)');
// 3. keys: select the first point (click it), 4: LOG
L.pointerdown(xy(0, 0)); L.pointerup();
L.keydown({ key: '4', preventDefault() {} });
check(edits.at(-1)[0] === 'shape: LOG', `key 4: shape LOG (${edits.at(-1)[0]})`);
apply();
check(S.pointsOf(clip)[0].s === 3 && clip.events[0].t === 3, 'the point is LOG (tick 3 on the wire)');
// 4. move it: its shape stays
L.pointerdown(xy(0, 0)); L.pointermove(xy(48, 20)); L.pointerup();
apply();
check(same(S.pointsOf(clip).map((p) => [p.t, p.s]), [[48, 3], [192, 0]]), `moved: LOG kept (${JSON.stringify(S.pointsOf(clip))})`);
// 5. key 1: back to STEP
L.pointerdown(xy(48, 20)); L.pointerup(); L.keydown({ key: '1', preventDefault() {} }); apply();
check(S.pointsOf(clip)[0].s === 0 && clip.events[0].t === 48, 'key 1: STEP (on its grid line)');
// 6. shift + click: one LIN point
L.pointerdown({ ...xy(300, 64), shiftKey: true }); L.pointerup(); apply();
check(edits.at(-1)[0] === 'add a LIN point' && S.pointsOf(clip).at(-1).s === 1, 'shift + click: a LIN point');

console.log(`seq-auto: ${checks} checks, ${fails} failed`);
process.exit(fails ? 1 : 0);
