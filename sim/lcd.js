// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// The JT-80x0 page's screen (Kris 19 Dec 2026, P3 of claude/jt80x0-web-app-proposal-2026-12-19.md, revision 1 D3'):
// the JT-8000 display (JT8000_Controller web/js/components/jt-lcd.js, MIT: its look, its menu and its keys) on
// JT-80x0's sound. jt/css/components.css draws it (.lcd, .lcd-top, .lcd-sys, .lcd-readout, .lcd-menu, .lcd-arrows).
//
//   HOME     top: OUTPUT (COMPARE while comparing) and the program: "SIM 01 PLUCK 01" / "FM-1 12 ...";
//            the status line: KEY MODE · EDIT part | where the sound is (SIM, FM-1 LINKED ...) | ● EDITED;
//            the trace: the sim's own output (engine.js onAudio: linked too, as the muted sim plays what the FM-1
//            plays), steadied on a rising zero crossing, auto-gained; a flat line when nothing sounds;
//            the readout along the bottom: the control just turned, its value and a bar (HOLD_MS)
//   ▲ ▼      (on the screen, or the mouse wheel over it) HOME: the program; MENU: the cursor
//   MENU     the pages: PATCH (load / download .syx, INIT, WRITE, KEEP, REVERT, COMPARE, UNDO), PERFORM, KEYS,
//            SYSTEM (connect, LINK, sim audio). EXIT goes back a level, ENTER opens a page or runs a row,
//            ◂ ▸ step a row's value (on HOME: the program, as before). The trace is not drawn under the menu.
//
//   const lcd = mountLcd(host, app)   app: { state() -> {...}, step(d), rows: { PAGE: [row, ...] } }
//   a row: { label, act: () => {} } runs on ENTER; { param: key } steps a panel parameter with ◂ ▸;
//          { label, get: () => text, set: (d) => {} } steps anything else
//   lcd.update()  the state again (the page calls it with its own refresh); lcd.message(name, value)
import { bridge } from "./jt/js/bridge/bridge.js";
import { param, hasParam, format, stepCount } from "./jt/js/params.js";

const HOLD_MS = 1600;                      // the readout stays this long after the last touch
const SCOPE_N = 2048;                      // samples kept (mono, 44.1 kHz: ~46 ms)
const SHOW_N = 600;                        // samples drawn (~13.6 ms)
const QUIET = 0.002;                       // below this peak: nothing sounds (a flat line)
const MENU_ROWS = 5;                       // rows visible at once (the list scrolls)

export function mountLcd(host, app) {
  host.innerHTML = `
    <div class="lcd">
      <canvas></canvas>
      <div class="lcd-top"><span class="lcd-mode">OUTPUT</span><span class="lcd-patch"></span></div>
      <div class="lcd-sys"><span class="lcd-perf"></span><span class="lcd-link"></span><span class="lcd-dots"></span></div>
      <div class="lcd-readout"><span class="lcd-name"></span><span class="lcd-value"></span><div class="lcd-bar"><i></i></div></div>
      <div class="lcd-menu" hidden><div class="lcd-menu-title"></div><ul class="lcd-menu-list"></ul></div>
      <div class="lcd-arrows">
        <button data-d="1" aria-label="Up: the next program, or the menu's cursor">▲</button>
        <button data-d="-1" aria-label="Down: the previous program, or the menu's cursor">▼</button>
      </div>
    </div>`;
  const $ = (s) => host.querySelector(s);
  const cv = $("canvas"), ctx = cv.getContext("2d");
  const el = { mode: $(".lcd-mode"), patch: $(".lcd-patch"), perf: $(".lcd-perf"), link: $(".lcd-link"),
               dots: $(".lcd-dots"), readout: $(".lcd-readout"), name: $(".lcd-name"), value: $(".lcd-value"),
               bar: $(".lcd-bar i"), menu: $(".lcd-menu"), title: $(".lcd-menu-title"), list: $(".lcd-menu-list") };
  const trace = getComputedStyle(host).getPropertyValue("--lcd-trace").trim() || "#39d0e6";
  const PAGES = Object.entries(app.rows).map(([title, rows]) => ({ title, rows }));

  // ---- the output: a ring of the sim's samples (mono) ----
  const ring = new Float32Array(SCOPE_N);
  let wr = 0, gain = 1;
  function audio(stereo, frames) {           // engine.js onAudio: L R interleaved
    for (let i = 0; i < frames; i++) { ring[wr] = 0.5 * (stereo[2 * i] + stereo[2 * i + 1]); wr = (wr + 1) % SCOPE_N; }
  }

  // ---- the menu ----
  let menu = null;                           // null = HOME; { level 0 | 1, page, cursor, top }
  let lastPage = 0, holdT = 0, raf = 0, visible = true;
  const rowLabel = (r) => r.label ?? (hasParam(r.param) ? param(r.param).name : r.param);
  function rowValue(r) {
    if (r.param) return hasParam(r.param) ? format(param(r.param), bridge.get(r.param)).toUpperCase() : "—";
    if (r.get) return String(r.get());
    if (r.act) return r.hint ? r.hint() : "›";
    return "";
  }
  function render() {
    if (!menu) return;
    const items = menu.level === 0 ? PAGES.map((pg) => ({ label: pg.title, value: "›" }))
      : PAGES[menu.page].rows.map((r) => ({ label: rowLabel(r), value: rowValue(r) }));
    if (menu.cursor < menu.top) menu.top = menu.cursor;
    if (menu.cursor >= menu.top + MENU_ROWS) menu.top = menu.cursor - MENU_ROWS + 1;
    el.title.textContent = menu.level === 0 ? "MENU" : `MENU › ${PAGES[menu.page].title}`;
    let html = "";
    for (let i = menu.top; i < Math.min(items.length, menu.top + MENU_ROWS); i++)
      html += `<li data-i="${i}"${i === menu.cursor ? ' class="sel"' : ""}><span>${esc(items[i].label)}</span><b>${esc(items[i].value)}</b></li>`;
    el.list.innerHTML = html;
  }
  function open() {
    menu = { level: 0, page: 0, cursor: lastPage, top: 0 };
    el.menu.hidden = false; host.classList.add("menu-on");
    render();
  }
  function close() {
    menu = null; el.menu.hidden = true; host.classList.remove("menu-on");
    loop();
  }
  function cursor(d) {
    const n = menu.level === 0 ? PAGES.length : PAGES[menu.page].rows.length;
    menu.cursor = (menu.cursor + d + n) % n;
    render();
  }
  function adjust(d) {
    const r = PAGES[menu.page].rows[menu.cursor];
    if (r.param && hasParam(r.param)) {     // a panel parameter: one step (a choice) or one stored unit
      const p = param(r.param), steps = stepCount(p) || 101;
      const idx = Math.round(bridge.get(r.param) * (steps - 1));
      bridge.beginGesture(r.param);
      bridge.set(r.param, Math.max(0, Math.min(steps - 1, idx + d)) / (steps - 1));
      bridge.endGesture(r.param);
    } else if (r.set) r.set(d);
    render();
  }

  const api = {
    /** MENU: the page list, or HOME again. */
    menu() { menu ? close() : open(); },
    /** EXIT: up a level; from the page list, HOME. */
    exit() {
      if (!menu) return;
      if (menu.level === 1) { menu = { level: 0, page: 0, cursor: menu.page, top: 0 }; render(); } else close();
    },
    /** ENTER: open a page, or run its row (an action closes the menu: its result shows on HOME). */
    enter() {
      if (!menu) { open(); return; }
      if (menu.level === 0) { lastPage = menu.cursor; menu = { level: 1, page: menu.cursor, cursor: 0, top: 0 }; render(); return; }
      const r = PAGES[menu.page].rows[menu.cursor];
      if (r.act) { close(); r.act(); }
      else adjust(1);
    },
    /** ◂ ▸: a row's value; on the page list ▸ opens the page; on HOME, the program. */
    left() { if (!menu) app.step(-1); else if (menu.level === 1) adjust(-1); },
    right() { if (!menu) app.step(1); else if (menu.level === 0) api.enter(); else adjust(1); },
    /** The state again: the top line, the status line (and the open menu's values). */
    update() {
      const s = app.state();
      set(el.mode, s.mode); set(el.patch, s.patch); set(el.perf, s.perf); set(el.link, s.link); set(el.dots, s.dots);
      render();
    },
    /** A short message along the bottom (a program changed, a file loaded ...). */
    message(name, value) {
      el.name.textContent = name; el.value.textContent = value ?? "";
      el.bar.parentElement.hidden = true;
      show();
    },
  };
  const set = (e, t) => { if (e.textContent !== t) e.textContent = t; };
  const esc = (s) => String(s).replace(/[&<>]/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;" }[c]));
  function show() {
    el.readout.classList.add("on");
    clearTimeout(holdT);
    holdT = setTimeout(() => el.readout.classList.remove("on"), HOLD_MS);
  }

  // a control turned on the panel (not a snapshot of a new sound): its name, value and bar
  bridge.subscribeAll((key, norm, source) => {
    if (menu) { render(); return; }
    if (source !== "ui" || !hasParam(key)) return;
    const p = param(key);
    el.name.textContent = p.name;
    el.value.textContent = format(p, norm);
    const list = p.type === "select";
    el.bar.parentElement.hidden = list;
    if (!list) el.bar.style.width = `${(norm * 100).toFixed(1)}%`;
    show();
  });

  // ▲ ▼ and the wheel: the program on HOME, the cursor in the menu
  const step = (d) => (menu ? cursor(-d) : app.step(d));
  host.querySelectorAll(".lcd-arrows button").forEach((b) => b.addEventListener("click", () => step(Number(b.dataset.d))));
  $(".lcd").addEventListener("wheel", (e) => { e.preventDefault(); step(e.deltaY < 0 ? 1 : -1); }, { passive: false });
  el.list.addEventListener("click", (e) => {   // a row clicked: chosen; clicked again (or on the page list): ENTER
    const li = e.target.closest("li");
    if (!li || !menu) return;
    const i = Number(li.dataset.i);
    if (menu.level === 0 || menu.cursor === i) { menu.cursor = i; api.enter(); } else { menu.cursor = i; render(); }
  });

  // ---- the trace ----
  function draw() {
    const dpr = window.devicePixelRatio || 1, w = cv.clientWidth, h = cv.clientHeight;
    const bw = Math.round(w * dpr), bh = Math.round(h * dpr);
    if (cv.width !== bw || cv.height !== bh) { cv.width = bw; cv.height = bh; }
    ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
    ctx.clearRect(0, 0, w, h);
    // the newest SHOW_N samples, from a rising zero crossing in the half before them (a steady picture)
    let start = (wr - SHOW_N - SHOW_N / 2 + 2 * SCOPE_N) % SCOPE_N, peak = 0;
    for (let k = 0; k < SHOW_N / 2; k++) {
      const a = ring[(start + k) % SCOPE_N], b = ring[(start + k + 1) % SCOPE_N];
      if (a < 0 && b >= 0) { start = (start + k + 1) % SCOPE_N; break; }
    }
    for (let k = 0; k < SHOW_N; k++) peak = Math.max(peak, Math.abs(ring[(start + k) % SCOPE_N]));
    const target = peak > QUIET ? 0.9 / Math.max(peak, 0.05) : gain;
    gain += (target - gain) * 0.2;
    const mid = h * 0.55, amp = h * 0.28;
    ctx.beginPath();
    for (let k = 0; k < SHOW_N; k++) {
      const x = (k / (SHOW_N - 1)) * w;
      const v = peak > QUIET ? ring[(start + k) % SCOPE_N] * gain : 0;
      const y = mid - amp * Math.max(-1.2, Math.min(1.2, v));
      k ? ctx.lineTo(x, y) : ctx.moveTo(x, y);
    }
    ctx.lineJoin = "round"; ctx.strokeStyle = trace;
    ctx.globalAlpha = 0.25; ctx.lineWidth = 5; ctx.stroke();
    ctx.globalAlpha = 1; ctx.lineWidth = 1.4; ctx.stroke();
    const g = ctx.createLinearGradient(0, 0, w, 0);      // the edges fade into the glass
    g.addColorStop(0, "rgba(5,8,12,1)"); g.addColorStop(0.06, "rgba(5,8,12,0)");
    g.addColorStop(0.94, "rgba(5,8,12,0)"); g.addColorStop(1, "rgba(5,8,12,1)");
    ctx.fillStyle = g; ctx.fillRect(0, 0, w, h);
  }
  function loop() {
    if (!visible || raf || menu) return;    // (no trace under the menu, nor off screen)
    raf = requestAnimationFrame(() => { raf = 0; if (!document.hidden) draw(); loop(); });
  }
  new IntersectionObserver(([e]) => { visible = e.isIntersecting; if (visible) loop(); }).observe(host);
  loop();

  api.audio = audio;
  api.update();
  return api;
}
