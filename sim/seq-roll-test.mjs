// SPDX-License-Identifier: GPL-3.0-only
// sim/seq-roll.js's edit commands (the panel's buttons, the S key; Kris 16 Dec, SEQ EDIT step 2): SLIDE as the FM-1's
// mv_sed_slide (to the next start elsewhere + 1 tick, round the loop), velocity, octave, touch. No DOM needed.
//   node sim/seq-roll-test.mjs
const D = process.argv[2] || new URL('.', import.meta.url).pathname.replace(/\/$/, '');
const { Roll } = await import(`${D}/seq-roll.js`);
let checks = 0, fails = 0;
const check = (c, m) => { checks++; if (!c) { fails++; console.log('FAIL', m); } };
const cv = { style: {}, addEventListener() {}, clientWidth: 600, clientHeight: 180, getContext: () => null };
let got = null;
const r = new Roll(cv, { onEdit: (n, what) => { got = { n, what }; }, grid: () => 24 });
r.paint = () => {};
r.clip = { bars: 2 };
r.notes = [{ t: 0, len: 96, n: 60, v: 100 }, { t: 0, len: 96, n: 64, v: 100 }, { t: 384, len: 96, n: 62, v: 100 }];
check(cv.style.touchAction === 'none', 'touch drags notes, not the page');
r.sel = new Set();
check(r.cmd('slide') === false, 'nothing selected: nothing done');
r.sel = new Set([0, 1]);
r.cmd('slide');
check(got.what === 'slide' && got.n[0].len === 385 && got.n[1].len === 385 && got.n[2].len === 96, 'SLIDE: the chord to the next start + 1');
r.notes = got.n; r.sel = new Set([2]);
r.cmd('slide');
check(got.n[2].len === 385, 'SLIDE round the loop');
r.cmd('vel+'); check(got.what === 'velocity' && got.n[2].v === 108, 'vel+ by 8');
r.sel = new Set([0]); r.cmd('oct+'); check(got.n[0].n === 72, 'oct+');
r.cmd('right'); check(got.n[0].t === 24, 'right: a grid step');
r.cmd('all'); check(r.sel.size === 3, 'all');
r.cmd('delete'); check(got.n.length === 0, 'delete the selection');
console.log(`seq-roll: ${checks} checks, ${fails} failed`);
process.exit(fails ? 1 : 0);
