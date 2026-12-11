// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// The Wavetables panel's pictures (Kris 10 Dec 2026: claude/jt80x0-wt-viewer-proposal-2026-12-10.md W1/W2): drawing
// only, no audio, no state. wt-panel.js decides what to show.
//
//   drawStack(cv, waves, opt)   a table as the FM-1's OSC page draws it (mv_kui.c g_wt_stack): wave 0 at the front
//                               (bottom left), the last at the back (up, right), drawn back to front, each hiding what
//                               is behind it. opt.marks: the waves drawn brighter (kept frames); opt.lit: the wave
//                               (an array) drawn in the accent colour at stack position opt.litPos (0 .. n-1, fractional)
//   drawStrip(cv, err, opt)     one column a frame: the error of the firmware's crossfade there (dB), the kept frames
//                               as full-height ticks, opt.pos (fractional frame) as a line
//   stripFrame(cv, clientX, n)  the frame under a click on the strip

const css = (v, d) => (typeof getComputedStyle === 'function'
  && getComputedStyle(document.documentElement).getPropertyValue(v).trim()) || d;
export function colours() {
  return { bg: css('--bg', '#111'), surf: css('--surf', '#1a1a1a'), line: css('--line', '#333'), dim: css('--dim', '#888'),
           theme: css('--theme', '#f0a030'), accent: css('--accent', '#ffd060'), text: css('--text', '#ddd'),
           warn: css('--warn', '#e05040') };
}

// the canvas at its shown size, in device pixels; -> [ctx, width, height] in CSS pixels
function fit(cv) {
  const dpr = (typeof devicePixelRatio === 'number' && devicePixelRatio) || 1;
  const w = Math.max(50, cv.clientWidth || 600), h = Math.max(30, cv.clientHeight || 160);
  if (cv.width !== Math.round(w * dpr) || cv.height !== Math.round(h * dpr)) { cv.width = Math.round(w * dpr); cv.height = Math.round(h * dpr); }
  const g = cv.getContext('2d');
  g.setTransform(dpr, 0, 0, dpr, 0, 0);
  return [g, w, h];
}

// one wave as points: P columns across ww, scaled by amp around y0 (sample nearest each column)
function pts(w, P, x0, ww, y0, amp, scale) {
  const n = w.length, out = new Float32Array((P + 1) * 2);
  for (let i = 0; i <= P; i++) {
    out[2 * i] = x0 + i * ww / P;
    out[2 * i + 1] = y0 - w[Math.min(n - 1, Math.floor(i * n / P))] * scale * amp;
  }
  return out;
}
function path(g, p) {
  g.beginPath();
  g.moveTo(p[0], p[1]);
  for (let i = 2; i < p.length; i += 2) g.lineTo(p[i], p[i + 1]);
}

// waves: arrays of samples; opt: { scale (1 / full scale), marks: Set of indices, lit, litPos, label }
export function drawStack(cv, waves, opt = {}) {
  const [g, W, H] = fit(cv), c = colours(), n = waves.length;
  const scale = opt.scale ?? 1, P = Math.min(160, Math.max(48, Math.round(W * 0.6 / 2)));
  g.fillStyle = c.surf; g.fillRect(0, 0, W, H);
  if (!n) return;
  const ww = W * 0.62, amp = H * 0.15, pad = 6;
  const xf = pad, xb = W - ww - pad, yf = H - amp - pad, yb = amp + pad + 14;
  const at = (j) => (n > 1 ? j / (n - 1) : 0);              // stack position -> 0 .. 1, front to back
  const thin = n > 64 ? 0.6 : 1;
  for (let j = n - 1; j >= 0; j--) {
    const x0 = xf + (xb - xf) * at(j), y0 = yf - (yf - yb) * at(j), p = pts(waves[j], P, x0, ww, y0, amp, scale);
    path(g, p);                                            // under the curve: hides the waves behind
    g.lineTo(x0 + ww, y0 + amp + 1); g.lineTo(x0, y0 + amp + 1); g.closePath();
    g.fillStyle = c.surf; g.fill();
    path(g, p);
    const kept = opt.marks && opt.marks.has(j);
    g.strokeStyle = kept ? c.theme : c.dim;
    g.globalAlpha = kept ? 0.95 : (n > 64 ? 0.35 : 0.55);
    g.lineWidth = kept ? 1.3 : thin;
    g.stroke();
    g.globalAlpha = 1;
  }
  if (opt.lit) {
    const t = n > 1 ? opt.litPos / (n - 1) : 0;
    const x0 = xf + (xb - xf) * t, y0 = yf - (yf - yb) * t;
    path(g, pts(opt.lit, P, x0, ww, y0, amp, scale));
    g.strokeStyle = c.accent; g.lineWidth = 2.2; g.stroke();
  }
  if (opt.label) {
    g.fillStyle = c.dim; g.font = '11px ui-monospace, monospace'; g.textBaseline = 'top';
    g.fillText(opt.label, pad, pad);
  }
  if (opt.right) {
    g.fillStyle = c.text; g.font = '11px ui-monospace, monospace'; g.textBaseline = 'top'; g.textAlign = 'right';
    g.fillText(opt.right, W - pad, pad);
    g.textAlign = 'left';
  }
}

const FLOOR = -60;                                         // dB at the strip's bottom
// err: Float64Array a frame (dB; -Infinity kept, NaN not covered); opt: { kept: Set, pos }
export function drawStrip(cv, err, opt = {}) {
  const [g, W, H] = fit(cv), c = colours(), n = err.length;
  g.fillStyle = c.surf; g.fillRect(0, 0, W, H);
  if (!n) return;
  const cw = W / n;
  for (let f = 0; f < n; f++) {
    const x = f * cw;
    if (opt.kept && opt.kept.has(f)) {
      g.fillStyle = c.theme; g.fillRect(x, 0, Math.max(1, cw - (cw > 3 ? 1 : 0)), H);
      continue;
    }
    const e = err[f];
    if (!Number.isFinite(e)) continue;
    const v = Math.max(0, Math.min(1, (e - FLOOR) / -FLOOR)), h = Math.max(1, v * (H - 2));
    g.fillStyle = e > -20 ? c.warn : e > -40 ? c.accent : c.dim;
    g.globalAlpha = 0.8;
    g.fillRect(x, H - h, Math.max(1, cw - (cw > 3 ? 1 : 0)), h);
    g.globalAlpha = 1;
  }
  if (opt.pos != null && n > 1) {
    const x = (opt.pos + 0.5) * cw;
    g.strokeStyle = c.text; g.lineWidth = 1.5;
    g.beginPath(); g.moveTo(x, 0); g.lineTo(x, H); g.stroke();
  }
}
export function stripFrame(cv, clientX, n) {
  const r = cv.getBoundingClientRect();
  return Math.max(0, Math.min(n - 1, Math.floor((clientX - r.left) / Math.max(1, r.width) * n)));
}
