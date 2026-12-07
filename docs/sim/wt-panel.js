// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// The editor's Wavetables panel (Kris 7 Dec 2026: wavetables/wt-pack-proposal-2026-12-04.md, stage A2): audition a
// folder of WAVs in the simulator's own engine, pick frames, keep the ones you like, export them as a bank list.
//
//   open      Open folder (Chrome / Edge: a whole tree, e.g. tools/wt/local/ESW) or Open files. Nothing is uploaded:
//             the browser reads the files you choose, when you click one
//   audition  click a file (or move with the arrow keys in the list): its frames become the sim's AUDITION bank
//             (firmware mv_osc.h mv_wt_aud_*, here wsim_wt_*). While it is on, every WT oscillator plays it, whatever
//             its TABLE: set OSC1 WAVE to WT ("OSC1 to WT") and turn SCAN (OSC1 CTRL1) on the tiles. Stop audition:
//             the TABLEs play again. The patch is not changed by auditioning
//   frames    the pick, in tools/gen_wt.py's `@` syntax: "even 8", "all", "0-255/32", "0,7,12" (max 32 waves). The
//             default: a single cycle twice; up to 32 frames all; more, 8 evenly spaced (esw_all.txt's rule)
//   keep      tick Keep: the file and its pick go on the Kept list (kept in this browser). Export wt.txt: the list as
//             gen_wt.py's bank list, paths relative to the folder ABOVE the one opened (open tools/wt/local/ESW, save
//             the list in tools/wt/local/)
//
// The waves are built here exactly as gen_wt.py builds them (read_wav, pick, levels: harmonics by DFT, the 7 levels
// band-limited and peak-normalised together, rounded half to even as numpy), so what plays here is what a factory
// build of the exported list plays. tests: sim/wt-panel-test.mjs (against gen_wt.py's output).

// ---- the bank layout (firmware/gen/mv_wt.h; gen_wt.py LENS / HARM) ----
export const LENS = [256, 128, 64, 32, 32, 32, 32];
export const HARM = [127, 63, 31, 15, 8, 4, 2];
export const SPF = LENS.reduce((a, b) => a + b, 0);       // 576 samples a wave
export const MAX_WAVES = 32;

// ---- WAV: gen_wt.py read_wav. -> { frames: [Float64Array], flen } (first channel, full scale 1.0) ----
export function readWav(buf) {
  const d = new DataView(buf instanceof ArrayBuffer ? buf : buf.buffer, buf.byteOffset || 0, buf.byteLength);
  const tag4 = (o) => String.fromCharCode(d.getUint8(o), d.getUint8(o + 1), d.getUint8(o + 2), d.getUint8(o + 3));
  if (d.byteLength < 12 || tag4(0) !== 'RIFF' || tag4(8) !== 'WAVE') throw new Error('not a RIFF WAVE file');
  let fmt = null, data = null, flen = 0;
  for (let i = 12; i + 8 <= d.byteLength;) {
    const id = tag4(i), n = d.getUint32(i + 4, true), b = i + 8;
    if (id === 'fmt ') {
      fmt = { tag: d.getUint16(b, true), ch: d.getUint16(b + 2, true), bits: d.getUint16(b + 14, true) };
      if (fmt.tag === 0xFFFE && n >= 26) fmt.tag = d.getUint16(b + 24, true);   // EXTENSIBLE: the sub-format's tag
    } else if (id === 'data') {
      data = { off: b, len: Math.min(n, d.byteLength - b) };
    } else if (id === 'clm ') {                            // Serum: "<!>2048 ..." = samples a frame
      let s = '';
      for (let k = 0; k < Math.min(n, 16); k++) s += String.fromCharCode(d.getUint8(b + k));
      const m = /^<!>(\d+)/.exec(s);
      flen = m ? parseInt(m[1], 10) : 0;
    }
    i = b + n + (n & 1);
  }
  if (!fmt || !data) throw new Error('no fmt or data chunk');
  const { tag, ch, bits } = fmt, bps = bits >> 3;
  let rd;
  if (tag === 1 && bits === 16) rd = (o) => d.getInt16(o, true) / 32768;
  else if (tag === 1 && bits === 24) rd = (o) => { const v = d.getUint8(o) | d.getUint8(o + 1) << 8 | d.getUint8(o + 2) << 16; return (v >= 0x800000 ? v - 0x1000000 : v) / 8388608; };
  else if (tag === 1 && bits === 32) rd = (o) => d.getInt32(o, true) / 2147483648;
  else if (tag === 3 && bits === 32) rd = (o) => d.getFloat32(o, true);
  else if (tag === 3 && bits === 64) rd = (o) => d.getFloat64(o, true);
  else throw new Error(`format tag ${tag}, ${bits}-bit: 16/24/32-bit PCM or 32/64-bit float only`);
  const total = Math.floor(data.len / (bps * ch));         // whole frames of all channels
  if (flen <= 0) flen = total;                             // a single cycle: the whole file
  if (flen < 2 || total < flen) throw new Error(`${total} samples, frames of ${flen}`);
  const nf = Math.floor(total / flen), frames = [];
  for (let f = 0; f < nf; f++) {
    const x = new Float64Array(flen);
    for (let i = 0; i < flen; i++) x[i] = rd(data.off + ((f * flen + i) * ch) * bps);
    frames.push(x);
  }
  return { frames, flen };
}

// ---- the `@` pick: gen_wt.py pick() ----
export function pick(spec, nf) {
  const out = [];
  for (const raw of String(spec).split(',')) {
    const it = raw.trim();
    let m = /^even\s+(\d+)$/.exec(it);
    if (m) {
      const k = parseInt(m[1], 10);
      if (!(k >= 1 && k <= nf)) throw new Error(`even ${k}: the file has ${nf} frames`);
      if (k === 1) out.push(0); else for (let j = 0; j < k; j++) out.push(roundHalfEven(j * (nf - 1) / (k - 1)));
      continue;
    }
    if (it === 'all') { for (let j = 0; j < nf; j++) out.push(j); continue; }
    m = /^(\d+)(?:\s*-\s*(\d+))?(?:\s*\/\s*(\d+))?$/.exec(it);
    if (!m) throw new Error(`can't read frame pick "${it}"`);
    const a = parseInt(m[1], 10), b = m[2] ? parseInt(m[2], 10) : a, s = m[3] ? parseInt(m[3], 10) : 1;
    if (b < a || s < 1) throw new Error(`"${it}": range runs backwards or step < 1`);
    for (let j = a; j <= b; j += s) out.push(j);
  }
  for (const f of out) if (!(f >= 0 && f < nf)) throw new Error(`frame ${f}: the file has ${nf} (0..${nf - 1})`);
  return out;
}
// the default pick (as tools/wt/local/esw_all.txt): a single cycle twice (a bank needs 2), all up to 32, else 8 spread
export const defaultPick = (nf) => (nf === 1 ? '0,0' : nf <= MAX_WAVES ? 'all' : 'even 8');

// numpy's round (Python's round too): halves to the even neighbour
function roundHalfEven(v) {
  const f = Math.floor(v), r = v - f;
  if (r > 0.5) return f + 1;
  if (r < 0.5) return f;
  return f % 2 === 0 ? f : f + 1;
}

// ---- one wave's 7 levels: gen_wt.py levels(). x: one cycle (any length) -> Int16Array(SPF) ----
const trig = new Map();                                    // n -> {c, s}: cos / sin of 2 pi i / n
function table(n) {
  let t = trig.get(n);
  if (!t) {
    t = { c: new Float64Array(n), s: new Float64Array(n) };
    for (let i = 0; i < n; i++) { t.c[i] = Math.cos(2 * Math.PI * i / n); t.s[i] = Math.sin(2 * Math.PI * i / n); }
    trig.set(n, t);
  }
  return t;
}
export function levels(x) {
  const N = x.length, half = N >> 1, top = Math.min(Math.max(...HARM), half);
  const T = table(N), C = new Float64Array(top + 1), S = new Float64Array(top + 1);
  for (let j = 1; j <= top; j++) {                         // harmonic j: X_j = (C_j - i S_j) / N
    let c = 0, s = 0;
    for (let m = 0, p = 0; m < N; m++, p += j) { if (p >= N) p -= N; c += x[m] * T.c[p]; s += x[m] * T.s[p]; }
    C[j] = c; S[j] = s;
  }
  const lv = [];
  let peak = 0;
  LENS.forEach((n, li) => {                                // DC out, harmonics 1..k, as irfft(Y * n, n)
    const k = Math.min(HARM[li], half, (n >> 1) - 1), t = table(n), y = new Float64Array(n);
    for (let i = 0; i < n; i++) {
      let v = 0;
      for (let j = 1, p = i; j <= k; j++, p += i) { if (p >= n) p %= n; v += C[j] * t.c[p] + S[j] * t.s[p]; }
      y[i] = 2 * v / N;
      if (Math.abs(y[i]) > peak) peak = Math.abs(y[i]);
    }
    lv.push(y);
  });
  const out = new Int16Array(SPF);
  if (peak === 0) return out;                              // (silence: gen_wt.py would divide by 0; here it plays 0)
  let o = 0;
  for (const y of lv) for (let i = 0; i < y.length; i++) out[o++] = roundHalfEven(y[i] / peak * 32767);
  return out;
}

// a bank: the picked frames' waves, back to back
export function buildBank(frames, idx) {
  if (idx.length < 2 || idx.length > MAX_WAVES) throw new Error(`${idx.length} waves: a bank has 2 to ${MAX_WAVES}`);
  const out = new Int16Array(idx.length * SPF);
  idx.forEach((f, w) => out.set(levels(frames[f]), w * SPF));
  return out;
}

// a bank name gen_params.py takes (7 printable characters): from the file's name, without the pack's prefix
export function bankName(file, taken) {
  const stem = file.replace(/\.wav$/i, '').replace(/^.*? - /, '');
  const base = (stem.toUpperCase().replace(/[^A-Z0-9]/g, '') || 'WT').slice(0, 7);
  let nm = base;
  for (let i = 2; taken.has(nm); i++) nm = base.slice(0, 7 - String(i).length) + i;
  return nm;
}

// ---- the panel ----
const KEEP_KEY = 'mvance-wt-kept';                         // the Kept list, in this browser (light: path, pick)
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));

//   mountWt(el, { M, status, useOsc1, note })   M: the simulator (engine.M); status(msg, kind): the page's status line;
//   useOsc1(): set the edit's OSC1 WAVE to WT (the button shows only if given); note(): an extra word for the
//   auditioning line (the editor: linked, you hear the FM-1, which has no audition bank yet)
export function mountWt(el, { M, status = () => {}, useOsc1 = null, note = () => '' }) {
  el.innerHTML = `
    <div class="wt-top">
      <span class="seq-title">Wavetables</span>
      <label class="btn" title="a folder of WAVs and its subfolders (Chrome / Edge)">Open folder&hellip;<input type="file" class="wt-dir" webkitdirectory hidden></label>
      <label class="btn">Open files&hellip;<input type="file" class="wt-files" multiple accept=".wav,audio/wav" hidden></label>
      <select class="wt-cat" aria-label="folder"><option value="">all folders</option></select>
      <input type="text" class="wt-find" placeholder="find" spellcheck="false" autocomplete="off" aria-label="find a file">
      <button class="wt-off" disabled title="the TABLEs play again">Stop audition</button>
      ${useOsc1 ? '<button class="wt-osc1" title="the edit\'s OSC1 WAVE to WT (SCAN is OSC1 CTRL1)">OSC1 to WT</button>' : ''}
    </div>
    <div class="wt-state">No files open. Open a folder of WAVs (Serum tables or single cycles), then click one to hear it.</div>
    <div class="wt-cols">
      <ul class="wt-list" tabindex="0" aria-label="the WAVs: click or arrow keys to audition"></ul>
      <div class="wt-side">
        <div class="wt-cur"></div>
        <div class="wt-pickbar" hidden>
          <label>Frames <input type="text" class="wt-pick" spellcheck="false" autocomplete="off"></label>
          <button class="wt-apply">Apply</button>
          <label class="tog"><input type="checkbox" class="wt-keep"> Keep</label>
        </div>
        <div class="wt-kepthead">Kept <span class="wt-nkept">0</span>
          <button class="wt-export" disabled title="gen_wt.py's bank list: save it beside the folder you opened">Export wt.txt</button>
          <button class="wt-clear" disabled>Clear</button></div>
        <ul class="wt-kept"></ul>
      </div>
    </div>`;
  const q = (c) => el.querySelector(c);
  const st = q('.wt-state'), list = q('.wt-list');
  let files = [];                                          // {path, cat, name, file, nf?}
  let shown = [], cur = -1;                                 // indices into files (the filtered list); the one playing (shown index)
  let kept = loadKept();
  let playing = null;                                       // {path, pick, n}

  // the simulator's audition bank (a simulator built before A2 has none)
  const has = typeof M._wsim_wt_buf === 'function';
  const spf = has ? M.ccall('wsim_wt_spf', 'number', [], []) : 0;
  if (!has || spf !== SPF) {
    st.textContent = has ? `The simulator's wave layout (${spf}) is not this page's (${SPF}): rebuild (sh sim/build.sh).`
                         : 'This simulator has no audition bank: rebuild it (sh sim/build.sh) to audition wavetables.';
    st.classList.add('bad');
    for (const b of el.querySelectorAll('button,input,select')) b.disabled = true;
    return { stop() {} };
  }
  const maxW = Math.min(MAX_WAVES, M.ccall('wsim_wt_max', 'number', [], []));

  function send(bank, n) {                                 // into the sim, then on
    const ptr = M.ccall('wsim_wt_buf', 'number', [], []);
    new Int16Array(M.HEAPU16.buffer, ptr, n * SPF).set(bank);
    M.ccall('wsim_wt_set', null, ['number'], [n]);
  }
  function stop() {
    M.ccall('wsim_wt_set', null, ['number'], [0]);
    playing = null; q('.wt-off').disabled = true;
    st.textContent = 'Audition off: the WT oscillators play their TABLEs again.';
    st.classList.remove('bad');
    for (const li of list.children) li.classList.remove('on');
  }

  // ---- open ----
  function take(fileList) {
    const wav = Array.from(fileList).filter((f) => /\.wav$/i.test(f.name));
    files = wav.map((f) => {
      const path = f.webkitRelativePath || f.name, parts = path.split('/');
      return { path, name: f.name, cat: parts.length > 2 ? parts[1] : parts.length > 1 ? parts[0] : '', file: f };
    }).sort((a, b) => a.path.localeCompare(b.path));
    const cats = [...new Set(files.map((f) => f.cat).filter(Boolean))];
    const sel = q('.wt-cat');
    sel.innerHTML = '<option value="">all folders</option>' + cats.map((c) => `<option>${esc(c)}</option>`).join('');
    st.textContent = files.length ? `${files.length} WAVs${cats.length ? ` in ${cats.length} folders` : ''}. Click one (or ↑ ↓ in the list) to hear it: set OSC1 to WT and play the keys.`
                                  : 'No .wav files in that choice.';
    st.classList.toggle('bad', !files.length);
    cur = -1; filter();
  }
  q('.wt-dir').addEventListener('change', (e) => take(e.target.files));
  q('.wt-files').addEventListener('change', (e) => take(e.target.files));

  // ---- the list ----
  function filter() {
    const cat = q('.wt-cat').value, find = q('.wt-find').value.trim().toLowerCase();
    shown = files.map((f, i) => i).filter((i) => (!cat || files[i].cat === cat) && (!find || files[i].name.toLowerCase().includes(find)));
    list.innerHTML = shown.map((i, s) => {
      const f = files[i], k = kept.some((x) => x.path === f.path);
      return `<li data-s="${s}" class="${playing && playing.path === f.path ? 'on' : ''}">`
        + `<span class="wt-k">${k ? '●' : ''}</span>${esc(f.name.replace(/\.wav$/i, ''))}`
        + `<small>${f.nf ? ` ${f.nf} fr` : ''}</small></li>`;
    }).join('');
  }
  q('.wt-cat').addEventListener('change', filter);
  q('.wt-find').addEventListener('input', filter);
  list.addEventListener('click', (e) => { const li = e.target.closest('li'); if (li) choose(+li.dataset.s); });
  list.addEventListener('keydown', (e) => {                // ↑ ↓: the next file plays (the editor's note keys are letters)
    if (e.key !== 'ArrowDown' && e.key !== 'ArrowUp') return;
    e.preventDefault();
    if (!shown.length) return;
    choose(Math.max(0, Math.min(shown.length - 1, cur + (e.key === 'ArrowDown' ? 1 : -1))));
  });

  // ---- audition one file ----
  let loadSeq = 0;
  async function choose(s, spec) {
    const f = files[shown[s]];
    if (!f) return;
    cur = s;
    const my = ++loadSeq;                                   // (a newer click wins: arrow keys held down)
    try {
      if (!f.wav) f.wav = readWav(await f.file.arrayBuffer());
      if (my !== loadSeq) return;
      f.nf = f.wav.frames.length;
      const k = kept.find((x) => x.path === f.path);
      const p = spec || (k ? k.pick : defaultPick(f.nf));
      const idx = pick(p, f.nf);
      if (idx.length > maxW) throw new Error(`${idx.length} waves: at most ${maxW} (try "even ${Math.min(8, maxW)}")`);
      send(buildBank(f.wav.frames, idx), idx.length);
      playing = { path: f.path, pick: p, n: idx.length };
      q('.wt-off').disabled = false;
      st.classList.remove('bad');
      st.textContent = `Auditioning ${f.name}: ${idx.length} waves (frames ${p}). Every WT oscillator plays it, whatever its TABLE; SCAN sweeps it.${note() ? ' ' + note() : ''}`;
      status(`Wavetable: ${f.name} (${idx.length} waves) is the audition bank.`, 'ok');
    } catch (e) {
      st.textContent = `${f.name}: ${e.message}`; st.classList.add('bad');
    }
    for (const li of list.children) li.classList.toggle('on', +li.dataset.s === s && !!playing && playing.path === f.path);
    const li = list.querySelector(`li[data-s="${s}"]`);
    if (li) { li.classList.add('sel'); li.scrollIntoView({ block: 'nearest' }); for (const o of list.children) if (o !== li) o.classList.remove('sel'); }
    side(f);
  }
  function side(f) {
    const k = kept.find((x) => x.path === f.path);
    q('.wt-cur').innerHTML = `<b>${esc(f.name)}</b><br><small>${esc(f.path)}${f.wav ? ` · ${f.nf} frame${f.nf > 1 ? 's' : ''} of ${f.wav.flen}` : ''}</small>`;
    q('.wt-pickbar').hidden = !f.wav;
    q('.wt-pick').value = playing && playing.path === f.path ? playing.pick : k ? k.pick : f.wav ? defaultPick(f.nf) : '';
    q('.wt-keep').checked = !!k;
  }
  const curFile = () => files[shown[cur]];
  q('.wt-apply').addEventListener('click', () => { if (curFile()) choose(cur, q('.wt-pick').value.trim()); });
  q('.wt-pick').addEventListener('keydown', (e) => { if (e.key === 'Enter') q('.wt-apply').click(); });
  q('.wt-off').addEventListener('click', stop);
  if (useOsc1) q('.wt-osc1').addEventListener('click', () => useOsc1());

  // ---- keep / export ----
  function loadKept() { try { const v = JSON.parse(localStorage.getItem(KEEP_KEY) || '[]'); return Array.isArray(v) ? v : []; } catch { return []; } }
  function saveKept() { try { localStorage.setItem(KEEP_KEY, JSON.stringify(kept)); } catch { /* (storage off: kept for this visit) */ } }
  function keptUi() {
    q('.wt-nkept').textContent = kept.length;
    q('.wt-export').disabled = q('.wt-clear').disabled = !kept.length;
    q('.wt-kept').innerHTML = kept.map((k, i) => `<li><span>${esc(k.name)}</span> <small>${esc(k.path.split('/').pop())} @ ${esc(k.pick)}</small>`
      + ` <button data-i="${i}" title="remove">×</button></li>`).join('');
  }
  q('.wt-keep').addEventListener('change', (e) => {
    const f = curFile();
    if (!f) return;
    kept = kept.filter((x) => x.path !== f.path);
    if (e.target.checked) {
      const p = q('.wt-pick').value.trim() || defaultPick(f.nf || 1);
      kept.push({ path: f.path, pick: p, name: bankName(f.name, new Set(kept.map((x) => x.name))) });
    }
    saveKept(); keptUi(); filter();
  });
  q('.wt-kept').addEventListener('click', (e) => {
    const b = e.target.closest('button');
    if (!b) return;
    kept.splice(+b.dataset.i, 1); saveKept(); keptUi(); filter();
  });
  q('.wt-clear').addEventListener('click', () => { if (confirm(`Clear the ${kept.length} kept wavetables?`)) { kept = []; saveKept(); keptUi(); filter(); } });
  q('.wt-export').addEventListener('click', () => {
    const txt = [`# Wavetables kept in the JT-80x0 editor, ${new Date().toISOString().slice(0, 10)} (tools/gen_wt.py's bank list).`,
      '# Paths are relative to the folder ABOVE the one opened: opened tools/wt/local/ESW -> save this in tools/wt/local/.',
      '# Hear them: python3 tools/audition.py wt <this file>. Bank names: 7 characters, edit freely.', '',
      ...kept.flatMap((k) => [`[${k.name}]`, `${k.path} @ ${k.pick}`])].join('\n') + '\n';
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([txt], { type: 'text/plain' }));
    a.download = 'wt_kept.txt';
    a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  });
  keptUi();
  return { stop };
}
