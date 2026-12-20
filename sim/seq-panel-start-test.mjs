// SPDX-License-Identifier: GPL-3.0-only
// sim/seq-panel.js at its start, against a pretend device that serves reads as mv_seqx.c does: one at a time, a new
// request replacing the one being sent, one message a main-loop pass (Kris 19 Dec: claude/jt80x0-seq-panel-start-
// proposal-2026-12-19.md, 1a 2a 2b): every read waits its turn, so both tracks and every clip head arrive; a lane is
// a new, empty clip that takes edits before any read; one edited meanwhile is kept (Take / Keep mine); Open's
// "new (empty)"; a read nothing answers moves on after READ_MS.
//   npm i jsdom (anywhere on the module path), then: node sim/seq-panel-start-test.mjs
let JSDOM;
try { ({ JSDOM } = await import('jsdom')); } catch { console.log('seq-panel-start: jsdom is not installed: skipped'); process.exit(0); }
const dom = new JSDOM('<!doctype html><body><section id="a"></section><section id="b"></section></body>', { pretendToBeVisual: true, url: 'http://localhost/' });
Object.assign(globalThis, { window: dom.window, document: dom.window.document, getComputedStyle: dom.window.getComputedStyle, localStorage: dom.window.localStorage,
  requestAnimationFrame: (f) => setTimeout(f, 0), addEventListener: () => {} });
dom.window.HTMLCanvasElement.prototype.getContext = () => new Proxy({}, { get: () => () => {} });
globalThis.confirm = () => true;
const D = new URL('.', import.meta.url).pathname.replace(/\/$/, '');
const S = await import(`${D}/seq-model.js`);
const { mountSeq } = await import(`${D}/seq-panel.js`);

let checks = 0, fails = 0;
const check = (ok, what) => { checks++; if (!ok) { fails++; console.log('FAIL', what); } };
const tick = (ms = 2) => new Promise((r) => setTimeout(r, ms));
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);
const mk = (bars, name, notes) => ({ bars, root: notes.length ? notes[0].n : null, quant: 1, name, events: S.eventsOf(notes, bars) });

// the firmware's way: one read served at a time (a new RQ1 replaces it), one message a pass
function device({ answer = true } = {}) {
  const d = {
    tracks: [mk(2, '', [{ t: 0, len: 48, n: 48, v: 100 }]), mk(1, '', Array.from({ length: 60 }, (_, i) => ({ t: i * 6, len: 3, n: 36 + (i % 12), v: 90 })))],
    user: Array.from({ length: S.NUSER }, (_, k) => (k === 5 ? mk(4, 'BASS6', [{ t: 0, len: 96, n: 40, v: 90 }]) : null)),
    fac: [mk(1, 'P ONE', [{ t: 0, len: 12, n: 50, v: 100 }]), mk(1, 'P TWO', [{ t: 0, len: 12, n: 52, v: 100 }])],
    serving: [], cut: 0, panel: null, answer,
    rx(m) {
      if (m[5] !== 0x11 || !this.answer) return;
      const tt = m[7], head = m[13] === 0x20;
      if (this.serving.length) this.cut++;   // (a read being sent: replaced, as mv_seqx.c does)
      const c = tt < 2 ? this.tracks[tt] : tt < 0x20 ? this.user[tt - 0x10] : this.fac[tt - 0x20];
      if (tt >= 0x20 && !c) { this.serving = []; return; }   // (no such factory clip: no answer)
      const cc = c || S.emptyClip(2), h = S.headBytes(cc);
      h[5] = c ? (tt >= 0x20 ? 3 : 0) : 4; h[14] = 9;
      if (tt >= 0x20) for (let i = 0; i < 16; i++) h[16 + i] = (cc.name + ' '.repeat(16)).charCodeAt(i);
      this.serving = [S.dt1(S.addrOf(tt, 0), h), ...(head || !c ? [] : S.writeMsgs(tt, cc).slice(0, -1))];
    },
    pass() { if (this.serving.length) this.panel.feed(this.serving.shift()); },
  };
  setInterval(() => d.pass(), 1);
  return d;
}
const mount = (id, d) => mountSeq(document.getElementById(id), { dev: () => ({ kind: 'sim', label: 'sim', send: async (ms) => { for (const m of ms) d.rx(m); }, rt: () => {} }), status: () => {} });
const wait = async (f, ms = 3000) => { const t0 = Date.now(); while (!f() && Date.now() - t0 < ms) await tick(5); return f(); };

// 1. every read in turn: both tracks (LOWER: 120 events, 4 messages), the user heads, the factory heads until none
{
  const d = device(), panel = mount('a', d); d.panel = panel;
  const p = panel.readAll();
  await wait(() => panel.lanes[0].dev && panel.lanes[1].dev);
  check(same(panel.lanes[0].clip.events, d.tracks[0].events) && same(panel.lanes[1].clip.events, d.tracks[1].events),
        'both tracks read whole, though each read would replace the one before');
  await p;
  const opts = [...document.querySelectorAll('#a .lane[data-p="0"] select[data-a="open"] option')].map((o) => o.textContent);
  check(opts.some((t) => t.startsWith('6 BASS6')) && opts.some((t) => t.includes('P TWO')), `the clips' heads: user 6 and both read-only clips (${opts.length} options)`);
  check(d.cut === 0, `no read cut short by the next (${d.cut})`);
  check(opts[1] === 'new (empty)', `Open: "new (empty)" (2b) (${opts[1]})`);
  // 2b: Open -> new (empty)
  const sel = document.querySelector('#a .lane[data-p="0"] select[data-a="open"]');
  sel.value = 'n'; sel.dispatchEvent(new dom.window.Event('change', { bubbles: true })); await tick(5);
  check(panel.lanes[0].clip.events.length === 0 && panel.lanes[0].clip.bars === 2 && document.querySelector('#a .lane[data-p="0"] .lane-mod').textContent.includes('not sent'),
        'new (empty): an empty 2-bar lane, not sent');
}
// 2. nothing answers: a lane is a new, empty clip at once; it takes an edit; Clear is on; the reads move on
{
  const d = device({ answer: false }), panel = mount('b', d); d.panel = panel;
  const t0 = Date.now(); const p = panel.readAll();
  await tick(5);
  const L = panel.lanes[0], el = document.querySelector('#b .lane[data-p="0"]');
  check(L.clip && L.clip.events.length === 0 && el.querySelector('.lane-src').textContent.includes('new (empty)'), 'before any answer: a new, empty lane');
  check(!el.querySelector('[data-a="clear"]').disabled && !el.querySelector('[data-a="send"]').disabled, 'Clear and Send on at once');
  L.roll.opts.onEdit([{ t: 0, len: 48, n: 60, v: 100 }], 'add a note');
  check(S.noteCount(L.clip) === 1, 'a note added before any read (2a)');
  // now the device answers: the edited lane is kept and asks
  d.answer = true;
  await p;                                  // (the first reads timed out: READ_MS each)
  check(Date.now() - t0 >= 600, 'the unanswered reads moved on after READ_MS');
  await panel.readAll().catch(() => {});
  await wait(() => panel.lanes[1].dev);
  check(S.noteCount(panel.lanes[1].clip) === 60, 'an untouched new lane takes the track as it is read');
}
// 3. edited before the first read: kept, Take / Keep mine
{
  const dom2 = document.createElement('section'); dom2.id = 'c'; document.body.appendChild(dom2);
  const d = device({ answer: false }), panel = mount('c', d); d.panel = panel;
  panel.lanes[0].roll.opts.onEdit([{ t: 0, len: 48, n: 61, v: 100 }], 'add a note');
  d.answer = true;
  const L = panel.lanes[0];
  panel.feed(S.dt1(S.addrOf(0, 0), (() => { const h = S.headBytes(d.tracks[0]); h[14] = 3; return h; })()));   // (a report: the track changed)
  await wait(() => L.ask || L.dev, 1500);
  check(S.noteCount(L.clip) === 1 && L.clip.events[0].n === 61, 'a lane edited before the first read keeps the edit');
}
console.log(`seq-panel-start: ${checks} checks, ${fails} failed`);
process.exit(fails ? 1 : 0);
