// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// EXTENDED › GLOBALS on the JT-80x0 page (Kris 19 Dec 2026: "the values with relevant knobs or selectors"): the FM-1's
// own settings (not the sound's) as the JT-8000 panel's knobs, switches and selectors, each with its value.
//
//   what     the firmware's settings pages, grouped as sections: GLOBAL, MIDI, ARP, KEYS, CLICK (GROUPS; REVERB is on the panel)
//   read     each column's cell as the FM-1's screen draws it (sim/mv_tiles.c wsim_cell: the kind of control, its
//            angle, the label and the value text), so every value reads exactly as on the FM-1. Read again only when
//            the page's key changes (wsim_page_key), checked REFRESH_MS apart
//   edit     as the FM-1's knob does: wsim_goto(page), then wsim_enc(KNOB1 + column, detents). A knob: drag (6 px a
//            detent) or the mouse wheel; a selector: ◂ ▸ or the wheel; a switch: its button
//   linked   a control the link carries (SET_AT: the arp, PATCH VELO, TEMPO, OUT GAIN, CLICK; Kris 29 Dec 2026) turns the
//            FM-1's. The others would turn the sim's only, or cut the FM-1's notes or clock (MIDI): greyed, with a note
//
//   mountGlobals(M, host, { linked: () => bool, locked: (cell) => bool })  ->  { tick }     cell: SET_AT's keys
//   mountCells(M, specs, { locked: (spec) => bool })  ->  { tick }    (Kris 19 Dec, the panel's FX row: REVERB, OUT
//            GAIN, the sync rates) single cells into elements of the page: spec { el, title, sub, col }; locked: greyed

const ENC_KNOB1 = 2;                       // platform.c, the FM-1 layout: KNOB1..4 = encoder ids 2..5
const REFRESH_MS = 100;
const DRAG_PX = 6;                         // as the sim's knobs: 6 px of drag = one detent
const W = { NONE: 0, VALUE: 1, CENTRE: 2, CHOICE: 3, SWITCH: 4, ROUTE: 5, READ: 6 };   // mv_kit.h KIT_W_*
const SWEEP = 3840;                        // mv_kit.h: a cell's angle, 0..3840 along the sweep
// the sections, in order: [title, the pages' titles]
const GROUPS = [                           // (rows of two at the panel's width: GLOBAL MIDI / ARP KEYS / CLICK. REVERB is on
  ['Global', ['GLOBAL']], ['MIDI', ['MIDI']],   // the panel's FX row, not here: Kris 19 Dec 2026)
  ['Arpeggiator', ['ARP']], ['Keys', ['KEYS']],
  ['Click', ['CLICK']],
];

// the cells ("TITLE/sub/column") that are settings of area 72: their byte there (mv_xfer.h MV_XF_ST_*; the columns: mv_ui.c
// PAGES). ARP ON has no cell, as it is the ARP button: the tab's own switch (wsim_arp_on), 'ARP/ON'
export const SET_AT = {
  'ARP/ON': 0x08,
  'REVERB/0/0': 0x00, 'REVERB/0/1': 0x01, 'REVERB/0/2': 0x02, 'REVERB/0/3': 0x03,
  'REVERB/1/0': 0x04, 'REVERB/1/1': 0x05, 'REVERB/1/2': 0x06, 'GLOBAL/0/3': 0x07,
  'ARP/0/0': 0x09, 'ARP/0/1': 0x0a, 'ARP/0/2': 0x0b, 'ARP/0/3': 0x0c,      // MODE RATE OCT GATE
  'ARP/1/0': 0x0f, 'ARP/1/1': 0x0d, 'ARP/1/2': 0x0e, 'ARP/1/3': 0x10,      // HOLD SWING CHANCE ORDER
  'ARP/2/0': 0x11, 'KEYS/0/3': 0x12, 'GLOBAL/0/2': 0x13,                   // SYNC; PATCH VELO; TEMPO
  'CLICK/5/0': 0x15, 'CLICK/5/1': 0x16, 'CLICK/5/2': 0x17, 'CLICK/5/3': 0x18,   // CLICK LEVEL COUNT-IN GATE DEPTH
};
export const cellKey = (title, sub, col) => `${title}/${sub}/${col}`;

// ---- the JT-8000 knob's drawing (jt/js/components/jt-knob.js, MIT): the same SVG, so jt/css draws it the same ----
const START = -135, R_ARC = 37.5, R_TICK0 = 41, R_TICK1 = 45, N_TICKS = 21;
const pt = (r, deg) => { const a = deg * Math.PI / 180; return [50 + r * Math.sin(a), 50 - r * Math.cos(a)]; };
function arc(r, d0, d1) {
  if (Math.abs(d1 - d0) < 0.2) return '';
  const [a, b] = d0 < d1 ? [d0, d1] : [d1, d0];
  const [x0, y0] = pt(r, a), [x1, y1] = pt(r, b);
  return `M${x0.toFixed(2)},${y0.toFixed(2)} A${r},${r} 0 ${b - a > 180 ? 1 : 0} 1 ${x1.toFixed(2)},${y1.toFixed(2)}`;
}
function ticks(centre) {
  let s = '';
  for (let i = 0; i < N_TICKS; i++) {
    const d = START + 270 * i / (N_TICKS - 1);
    const major = i === 0 || i === N_TICKS - 1 || (centre && i === (N_TICKS - 1) / 2);
    const [x0, y0] = pt(R_TICK0, d), [x1, y1] = pt(major ? R_TICK1 + 2.5 : R_TICK1, d);
    s += `<line x1="${x0.toFixed(2)}" y1="${y0.toFixed(2)}" x2="${x1.toFixed(2)}" y2="${y1.toFixed(2)}"${major ? ' class="major"' : ''}/>`;
  }
  return s;
}
const ang = (v) => START + 270 * Math.min(1, Math.max(0, v / SWEEP));
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

// the cell machinery: one per simulator (the wsim_ calls, reading a cell, turning it, a control for it)
function cellKit(M) {
  if (typeof M._wsim_cell !== 'function') return null;   // (a simulator built before 19 Dec: sh sim/build.sh)
  const api = {
    npages: M.cwrap('wsim_npages', 'number', []),
    title: M.cwrap('wsim_page_title', 'string', ['number']),
    sub: M.cwrap('wsim_page_sub', 'number', ['number']),
    key: M.cwrap('wsim_page_key', 'number', ['number']),
    cell: M.cwrap('wsim_cell', 'number', ['number', 'number']),
    go: M.cwrap('wsim_goto', 'number', ['number']),
    enc: M.cwrap('wsim_enc', null, ['number', 'number']),
  };
  // a cell: five int32 then lab[16], val[16] (sim/mv_tiles.c wsim_cell_t)
  function readCell(page, col) {
    const p = api.cell(page, col);
    if (!p) return null;
    const q = new Int32Array(M.HEAPU8.buffer, p, 5);   // (through HEAPU8: the build exports no HEAP32; read fresh)
    return { w: q[0], n: q[1], idx: q[2], v: q[3], c: q[4],
             lab: M.UTF8ToString(p + 20, 16), val: M.UTF8ToString(p + 36, 16) };
  }
  function pageOf(title, sub = 0) {
    for (let i = 0, n = api.npages(); i < n; i++) if (api.title(i) === title && (api.sub(i) & 255) === sub) return i;
    return -1;
  }
  // one control, by the kind of cell: a knob (VALUE / CENTRE), a switch (SWITCH), a selector (the rest).
  // locked(): no turn (greyed by the caller's CSS). own { read, turn(d) }: a control that is no cell of a page
  function build(el, page, col, c, locked, own = null) {
    const turn = (d) => {
      if (!d || locked()) return;
      if (own) { own.turn(d); show(t, own.read()); return; }
      if (api.go(page) < 0) return;         // refused (the bank question or a transfer holds the screen)
      api.enc(ENC_KNOB1 + col, d);
    };
    const kind = c.w === W.VALUE || c.w === W.CENTRE ? 'knob' : c.w === W.SWITCH ? 'switch' : 'sel';
    const t = { el, page, col, kind, w: c.w };
    el.classList.add('jt-ctl', 'glob-ctl');
    if (kind === 'knob') {
      el.innerHTML = `<div class="jt-legend"></div>
        <div class="knob" tabindex="0" role="slider">
          <svg viewBox="0 0 100 100" aria-hidden="true"><g class="k-ticks">${ticks(c.w === W.CENTRE)}</g>
            <path class="k-track" d="${arc(R_ARC, START, START + 270)}"/><path class="k-value"/></svg>
          <div class="k-body"><div class="k-rot"><i class="k-pointer"></i></div></div>
        </div>
        <div class="glob-val"></div>`;
      const knob = el.querySelector('.knob');
      let down = false, acc = 0;
      knob.addEventListener('pointerdown', (e) => { if (locked()) return; down = true; acc = 0; knob.setPointerCapture(e.pointerId); el.classList.add('dragging'); });
      knob.addEventListener('pointermove', (e) => {
        if (!down) return;
        acc += e.movementY;
        while (acc <= -DRAG_PX) { turn(1); acc += DRAG_PX; }
        while (acc >= DRAG_PX) { turn(-1); acc -= DRAG_PX; }
      });
      const end = () => { down = false; el.classList.remove('dragging'); };
      knob.addEventListener('pointerup', end);
      knob.addEventListener('pointercancel', end);
      knob.addEventListener('wheel', (e) => { e.preventDefault(); turn(e.deltaY < 0 ? 1 : -1); }, { passive: false });
      knob.addEventListener('keydown', (e) => {
        const d = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1 }[e.key];
        if (d) { e.preventDefault(); turn(d); }
      });
      t.value = el.querySelector('.k-value'); t.rot = el.querySelector('.k-rot');
    } else if (kind === 'switch') {
      el.innerHTML = `<div class="jt-legend"></div>
        <div class="switch-body"><div class="switch-stack"><jt-led></jt-led><button class="rubber"></button></div></div>
        <div class="glob-val"></div>`;
      el.querySelector('.rubber').addEventListener('click', () => turn(t.on ? -1 : 1));
      t.led = el.querySelector('jt-led');
    } else {
      el.innerHTML = `<div class="jt-legend"></div>
        <div class="combo"><button class="combo-step" data-d="-1" aria-label="Previous">◂</button>
          <div class="combo-window" tabindex="0"><span class="combo-text"></span></div>
          <button class="combo-step" data-d="1" aria-label="Next">▸</button></div>`;
      el.querySelectorAll('.combo-step').forEach((b) => b.addEventListener('click', () => turn(Number(b.dataset.d))));
      el.querySelector('.combo-window').addEventListener('wheel', (e) => { e.preventDefault(); turn(e.deltaY < 0 ? 1 : -1); }, { passive: false });
    }
    t.legend = el.querySelector('.jt-legend');
    t.text = el.querySelector('.glob-val, .combo-text');
    show(t, c);
    return t;
  }
  function show(t, c) {
    t.legend.textContent = c.lab;
    t.text.textContent = c.val || '–';
    if (t.kind === 'knob') {
      const zero = t.w === W.CENTRE ? c.c : 0;
      t.rot.style.transform = `rotate(${ang(c.v).toFixed(2)}deg)`;
      t.value.setAttribute('d', arc(R_ARC, ang(zero), ang(c.v)));
      t.el.querySelector('.knob').setAttribute('aria-label', `${c.lab} ${c.val}`);
    } else if (t.kind === 'switch') {
      t.on = c.v >= SWEEP / 2;
      t.led.toggleAttribute('on', t.on);
    }
  }
  // the controls of a page read again when its key changed (an edit of what it shows); visible() says when to look
  function ticker(pages, visible) {
    const tick = () => {
      if (document.hidden || !visible()) return;
      for (const pg of pages) {
        const k = pg.own ? pg.own.read().v : api.key(pg.page);
        if (k === pg.key) continue;
        pg.key = k;
        for (const t of pg.ctl) { const c = pg.own ? pg.own.read() : readCell(t.page, t.col); if (c) show(t, c); }
      }
    };
    setInterval(tick, REFRESH_MS);
    return tick;
  }
  return { api, readCell, pageOf, build, ticker };
}

export function mountGlobals(M, host, { linked = () => false, locked = linked } = {}) {
  const kit = cellKit(M);
  if (!kit) {
    host.innerHTML = '<p class="globals-note">This simulator is older than the GLOBALS tab: rebuild it (sh sim/build.sh).</p>';
    return null;
  }
  const { api, readCell } = kit;
  // ---- build: a section per group, its pages' columns in order (a rule between pages) ----
  const pages = [], all = [], n = api.npages();   // all: [element, its SET_AT key]
  host.innerHTML = '';
  const row = document.createElement('div');
  row.className = 'ext-row glob-row';
  host.appendChild(row);
  for (const [name, titles] of GROUPS) {
    const ps = [];
    for (let i = 0; i < n; i++) if (titles.includes(api.title(i))) ps.push(i);
    if (!ps.length) continue;
    const sec = document.createElement('section');
    sec.className = 'jt-section glob-sec';
    sec.innerHTML = `<h2>${esc(name)}</h2><div class="jt-row nowrap glob-cells"></div>`;
    const cells = sec.querySelector('.glob-cells');
    if (titles.includes('ARP') && typeof M._wsim_arp_on === 'function') {   // (a simulator from before 29 Dec: no switch)
      const own = { read: () => { const on = M._wsim_arp_on(-1); return { w: W.SWITCH, v: on ? SWEEP : 0, lab: 'ARP', val: on ? 'ON' : 'OFF' }; },
                    turn: (d) => M._wsim_arp_on(d > 0 ? 1 : 0) };
      const el = document.createElement('div');
      cells.appendChild(el);
      pages.push({ own, key: null, ctl: [kit.build(el, -1, 0, own.read(), () => locked('ARP/ON'), own)] });
      all.push([el, 'ARP/ON']);
    }
    ps.forEach((page, k) => {
      if (k) { const r = document.createElement('span'); r.className = 'jt-vrule'; cells.appendChild(r); }
      const pg = { page, key: null, ctl: [] };
      for (let col = 0; col < 4; col++) {
        const c = readCell(page, col);
        if (!c || c.w === W.NONE) continue;
        const el = document.createElement('div');
        cells.appendChild(el);
        const key = cellKey(api.title(page), api.sub(page) & 255, col);
        pg.ctl.push(kit.build(el, page, col, c, () => locked(key)));
        all.push([el, key]);
      }
      pages.push(pg);
    });
    row.appendChild(sec);
  }
  const look = kit.ticker(pages, () => !!host.offsetParent);
  const locks = () => { host.classList.toggle('linked', linked()); for (const [el, key] of all) el.classList.toggle('locked', !!locked(key)); };
  const tick = () => { locks(); look(); };
  setInterval(locks, REFRESH_MS);
  return { tick };
}

// single cells into the page's own elements (the panel's FX row): each spec { el, title, sub, col }; locked(spec):
// greyed (the .locked class) and not turned. Returns null on a simulator without wsim_cell (the elements say so)
export function mountCells(M, specs, { locked = () => false } = {}) {
  const kit = cellKit(M);
  if (!kit) {
    for (const s of specs) { s.el.classList.add('jt-ctl', 'glob-ctl'); s.el.innerHTML = '<div class="jt-legend">—</div><div class="glob-val">REBUILD</div>'; }
    return null;
  }
  const byPage = new Map();
  for (const s of specs) {
    const page = kit.pageOf(s.title, s.sub || 0), c = page >= 0 ? kit.readCell(page, s.col) : null;
    if (!c || c.w === W.NONE) continue;
    if (!byPage.has(page)) byPage.set(page, { page, key: null, ctl: [] });
    byPage.get(page).ctl.push(kit.build(s.el, page, s.col, c, () => locked(s)));
    s.page = page;
  }
  const look = kit.ticker([...byPage.values()], () => true);
  setInterval(() => { for (const s of specs) s.el.classList.toggle('locked', !!locked(s)); }, REFRESH_MS);
  return { tick: look };
}
