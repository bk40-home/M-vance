// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// The oscillator views in the panel's OSC 1 and OSC 2 sections (Kris 19 Dec 2026, "A": the firmware's own picture).
// The firmware draws each oscillator on its OSC page (mv_kui.c, the kit's panel band: kit rows 24..127, mv_kit.h
// KIT_Y_PANEL / KIT_H_PANEL): every wave, the wavetable waterfall, the warp. This shows that band of the page's tile
// (sim/mv_tiles.c wsim_tile, as pages.js draws the tiles), recoloured to the JT panel's screen: each pixel's distance
// from the page's ground becomes the cyan of the display, so any screen theme comes out the same.
// Linked, the sim mirrors the FM-1's sound, so the view shows the FM-1's oscillators.
//
//   mountOscView(M, canvas, { title: 'OSC 1' })   the first page with that title (its 1/n)
// Redraws only when the page's key changes (wsim_page_key: an edit of what it shows), checked REFRESH_MS apart.

const TILE_W = 240, Y0 = 24, H = 104;            // the kit's panel band (mv_kit.h KIT_Y_PANEL, KIT_H_PANEL)
const REFRESH_MS = 70;
const GLASS = [5, 8, 12], INK = [57, 208, 230];   // the JT screen: --lcd-glass, --lcd-trace (jt/css/tokens.css)

export function mountOscView(M, canvas, { title }) {
  const api = {
    npages: M.cwrap('wsim_npages', 'number', []),
    title: M.cwrap('wsim_page_title', 'string', ['number']),
    sub: M.cwrap('wsim_page_sub', 'number', ['number']),
    key: M.cwrap('wsim_page_key', 'number', ['number']),
    tile: M.cwrap('wsim_tile', 'number', ['number']),
  };
  let page = -1;
  for (let i = 0, n = api.npages(); i < n; i++) if (api.title(i) === title && (api.sub(i) & 255) === 0) { page = i; break; }
  if (page < 0) { console.warn(`osc-view: no page "${title}"`); return null; }
  canvas.width = TILE_W; canvas.height = H;
  const ctx = canvas.getContext('2d'), img = ctx.createImageData(TILE_W, H);
  let key = null;

  // -> false when the app has not drawn yet (one flat colour): tried again next tick
  function paint() {
    const ptr = api.tile(page);
    if (!ptr) return false;
    const px = M.HEAPU16.subarray((ptr >> 1) + Y0 * TILE_W, (ptr >> 1) + (Y0 + H) * TILE_W);   // (fresh: memory grows)
    const rgb = (v) => [((v >> 11) & 31) * 255 / 31, ((v >> 5) & 63) * 255 / 63, (v & 31) * 255 / 31];
    const g = rgb(px[px.length - 1]);            // the page's ground (the band's last pixel: plot margin)
    let flat = true;
    const d = img.data;
    for (let k = 0, o = 0; k < px.length; k++, o += 4) {
      const c = rgb(px[k]);
      const a = Math.min(1, Math.max(Math.abs(c[0] - g[0]), Math.abs(c[1] - g[1]), Math.abs(c[2] - g[2])) / 200);
      if (a > 0) flat = false;
      const t = Math.pow(a, 0.8);
      d[o] = GLASS[0] + (INK[0] - GLASS[0]) * t;
      d[o + 1] = GLASS[1] + (INK[1] - GLASS[1]) * t;
      d[o + 2] = GLASS[2] + (INK[2] - GLASS[2]) * t;
      d[o + 3] = 255;
    }
    if (flat) return false;
    ctx.putImageData(img, 0, 0);
    return true;
  }
  function tick() {
    if (document.hidden) return;
    const k = api.key(page);
    if (k !== key) key = paint() ? k : null;
  }
  tick();
  const timer = setInterval(tick, REFRESH_MS);
  return { tick, stop: () => clearInterval(timer), page };
}
