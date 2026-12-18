// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// The sound editor's Bank generator tab (Kris 14 Dec 2026: patch-lab/bank-generator-in-sim-proposal-2026-12-14.md,
// G1 = the sound editor, G2c, G3a): a 64-slot bank of NEW patches bred from source banks (bank/generate.js), each
// heard here in the editor's sound (the sim; linked, the FM-1) and kept by ear, then downloaded as a bank .syx or
// sent to the FM-1.
//
//   sources   the supplied set (bank/supplied.bin: Kris's chosen banks, encrypted, every name replaced) and the
//             user's own banks (Add your banks...: .syx / .mid, kept in this browser). Tick off the supplied set to
//             breed from your own only
//   a slot    its source (marked "original": another designer's patch) and the new candidates bred from it.
//             Click a candidate: it becomes the editor's sound (turn the tiles, play the keys) and the slot keeps it
//             (click again: not kept). Its play button also plays the slot's phrase. "edit" keeps the editor's
//             sound as it is now (tweaked by hand) in the slot. new: more breeds; source: another source; the lock
//             keeps the slot out of Generate; the arrow moves it up
//   the bank  each slot's kept candidate, else its first new one. A slot still giving an original is counted on the
//             badge: such a bank is for your own use
//
// mountGen(el, {open(sound, label), status(msg, bad), notes(st, d1, d2), editSound() -> sound | null,
//               sendBank(pairs) -> Promise (the editor's FM-1 write), canSend() -> bool, base: 'bank/', stamp})
// The state (slots, candidates) and the user's own sources are kept in localStorage.
import { parseBankFile, soundOf, nameOf, makeBankSyx } from './bank/bank-model.js?v=20261218191325';
import { GROUPS, GROUP_ORDER, PHRASES, SLOTS, prepare, loadSupplied, newState, fillSlot, chosen, withName, isNew }
  from './bank/generate.js?v=20261218191325';

const STATE_KEY = 'mvance-gen-state', SRC_KEY = 'mvance-gen-sources', SUPPLIED_KEY = 'mvance-gen-supplied';
const MAX_OWN = 2000;                      // patches of your own kept in this browser (localStorage is a few MB)
const esc = (s) => String(s).replace(/[&<>"]/g, (c) => ({ '&': '&amp;', '<': '&lt;', '>': '&gt;', '"': '&quot;' }[c]));
const b64 = (u) => btoa(String.fromCharCode(...u));
const unb64 = (s) => Uint8Array.from(atob(s), (c) => c.charCodeAt(0));
const load = (k, d) => { try { return JSON.parse(localStorage.getItem(k)) ?? d; } catch { return d; } };
const save = (k, v) => { try { localStorage.setItem(k, JSON.stringify(v)); return true; } catch { return false; } };

export function mountGen(el, o) {
  let supplied = [], own = load(SRC_KEY, []).map((x) => ({ ...x, up: unb64(x.up) }));
  let useSupplied = load(SUPPLIED_KEY, true);
  let pool = [], state = restore(), timers = [];

  el.innerHTML = `
    <div class="gbar">
      <label class="tog" title="Kris's chosen banks, shipped with these pages (their names are replaced)">
        <input type="checkbox" data-g="supplied"> Supplied set <span data-g="nsup"></span></label>
      <label class="btn" title="a .syx or .mid bank of your own (several at once); kept in this browser">Add your banks&hellip;
        <input type="file" data-g="file" accept=".syx,.mid,.midi" multiple hidden></label>
      <span data-g="nown" class="lbl"></span>
      <button data-g="clear" title="forget your own banks (the supplied set stays)">Clear yours</button>
      <span class="spacer"></span>
      <button data-g="generate" class="primary" title="a new bank: every unlocked slot gets a source and new patches">Generate bank</button>
      <button data-g="fill" title="only the slots with nothing in them">Fill empty</button>
      <button data-g="syx" title="the bank (each slot's kept candidate) as a .syx: the library opens it">Download bank .syx</button>
      <button data-g="send" title="write all 64 programs to the connected FM-1">Send bank to FM-1</button>
    </div>
    <p class="help" data-g="note"></p>
    <div data-g="slots" class="gslots"></div>`;
  const q = (k) => el.querySelector(`[data-g="${k}"]`);
  q('supplied').checked = useSupplied;

  // ---- sources
  function rebuild() {
    pool = prepare([...(useSupplied ? supplied : []), ...own]);
    q('nsup').textContent = supplied.length ? `(${supplied.length})` : '(loading)';
    q('nown').textContent = own.length ? `yours: ${own.length} patches` : 'yours: none';
    q('clear').disabled = !own.length;
    draw();
  }
  loadSupplied(o.base + 'supplied.bin' + (o.stamp || ''))
    .then((s) => { supplied = s; rebuild(); })
    .catch((e) => { q('nsup').textContent = '(not available)'; o.status(e.message, true); rebuild(); });
  q('supplied').addEventListener('change', () => { useSupplied = q('supplied').checked; save(SUPPLIED_KEY, useSupplied); rebuild(); });
  q('file').addEventListener('change', async () => {
    const said = [];
    for (const f of q('file').files) {
      const items = parseBankFile(new Uint8Array(await f.arrayBuffer())).filter((i) => i.kind === 'P' || i.kind === 'U');
      const bank = f.name.replace(/\.[^.]+$/, '');
      for (const it of items) {
        own.push({ name: it.name, bank, up: Uint8Array.from(it.up) });
        if (it.kind === 'P' && it.lo) own.push({ name: nameOf(it.lo), bank, up: Uint8Array.from(it.lo) });
      }
      said.push(`${f.name}: ${items.length}`);
    }
    own = own.slice(-MAX_OWN);
    if (!save(SRC_KEY, own.map((x) => ({ ...x, up: b64(x.up) })))) o.status('your banks are used now but could not be kept in this browser (storage full)', true);
    q('file').value = '';
    o.status(`Added ${said.join(', ')} (duplicates are used once).`, 'ok');
    rebuild();
  });
  q('clear').addEventListener('click', () => {
    if (!confirm('Forget your own banks? (the supplied set and the bank made so far stay)')) return;
    own = []; save(SRC_KEY, []); rebuild();
  });

  // ---- the state, kept in this browser
  function restore() {
    const s = load(STATE_KEY, null);
    if (!s || !Array.isArray(s.slots) || s.slots.length !== SLOTS) return newState();
    for (const sl of s.slots) {
      if (sl.source) sl.source.up = unb64(sl.source.up);
      for (const c of sl.cands) c.up = unb64(c.up);
    }
    return s;
  }
  function keepState() {
    const out = { seed: state.seed, slots: state.slots.map((sl) => ({ ...sl,
      source: sl.source && { name: sl.source.name, kind: sl.source.kind, family: sl.source.family, bank: sl.source.bank, up: b64(sl.source.up) },
      cands: sl.cands.map((c) => ({ ...c, up: b64(c.up) })) })) };
    if (!save(STATE_KEY, out)) o.status('the bank could not be kept in this browser (storage full): download it', true);
  }

  // ---- generating
  function fill(indices, newSource) {
    if (!pool.length) { o.status('No sources: tick the supplied set or add your own banks.', true); return; }
    let ok = 0, none = 0;
    for (const i of indices) (fillSlot(state, i, pool, { newSource }) ? ok++ : none++);
    keepState(); draw();
    o.status(`${ok} slot${ok === 1 ? '' : 's'} filled` + (none ? `; ${none} had no unused source of their kind left` : '')
             + '. Click a candidate to hear it and keep it.', none ? true : 'ok');
  }
  q('generate').addEventListener('click', () => {
    const any = state.slots.some((s) => s.cands.length && !s.lock);
    if (any && !confirm('Start a new bank? Every unlocked slot gets a new source and new patches.')) return;
    const kept = state.slots;
    state = newState(undefined, kept.map((s) => s.kind));
    state.slots.forEach((s, i) => { if (kept[i].lock) state.slots[i] = kept[i]; });
    fill(state.slots.map((s, i) => i).filter((i) => !state.slots[i].lock), true);
  });
  q('fill').addEventListener('click', () => fill(state.slots.map((s, i) => i).filter((i) => !state.slots[i].cands.length), false));

  // ---- the bank out
  function bankItems() {
    return state.slots.map((s) => {
      const c = chosen(s);
      if (!c) return null;
      const name = s.name || c.name;
      return { kind: 'U', name, up: withName(c.up, name) };
    });
  }
  q('syx').addEventListener('click', () => {
    const items = bankItems(), empty = items.findIndex((x) => !x);
    if (empty >= 0) { o.status(`Slot ${empty + 1} is empty: Fill empty first.`, true); return; }
    const a = document.createElement('a');
    a.href = URL.createObjectURL(new Blob([makeBankSyx(items)], { type: 'application/octet-stream' }));
    a.download = 'jt80x0-generated-bank.syx'; a.click();
    setTimeout(() => URL.revokeObjectURL(a.href), 1000);
    o.status('Downloaded jt80x0-generated-bank.syx: open it in the Library, or send it to the FM-1 from here.', 'ok');
  });
  q('send').addEventListener('click', async () => {
    const items = bankItems(), empty = items.findIndex((x) => !x);
    if (empty >= 0) { o.status(`Slot ${empty + 1} is empty: Fill empty first.`, true); return; }
    if (!o.canSend()) { o.status('Connect the FM-1 first (the button at the top).', true); return; }
    if (!confirm('Write all 64 programs to the FM-1? What is on it now is replaced.')) return;
    try { await o.sendBank(items.map((it, i) => [it, i])); o.status('Sent: the FM-1 saves the bank a moment after.', 'ok'); }
    catch (e) { o.status(e.message, true); }
  });

  // ---- listening
  function stop() { timers.forEach(clearTimeout); timers = []; o.notes(0xb0, 123, 0); }
  function hear(i, k, phrase) {
    const s = state.slots[i], c = s.cands[k];
    stop();
    o.open(soundOf({ kind: 'U', name: c.name, up: c.up }), `slot ${i + 1}, ${c.new ? 'new' : 'original'}: ${c.name}`);
    if (!phrase) return;
    for (const [ms, n, v, len] of PHRASES[s.kind] || []) {
      timers.push(setTimeout(() => o.notes(0x90, n, v), ms));
      timers.push(setTimeout(() => o.notes(0x80, n, 0), ms + len));
    }
  }

  // ---- the slots
  function draw() {
    const box = q('slots');
    if (box.contains(document.activeElement) && document.activeElement.tagName === 'INPUT') return;
    const items = bankItems(), filled = items.filter(Boolean).length;
    const orig = state.slots.filter((s) => { const c = chosen(s); return c && !c.new; }).length;
    q('note').innerHTML = `${filled} of 64 filled &middot; ${state.slots.filter((s) => s.keep != null).length} chosen by you &middot; `
      + (filled && !orig ? '<b class="gnew">every slot new: shareable</b>'
         : orig ? `<b class="gorig">${orig} original${orig === 1 ? '' : 's'}: for your own use</b>` : 'press Generate bank')
      + ` &middot; sources: ${pool.length}. Click a candidate to hear it in the editor (turn the tiles, play the keys) and keep it; `
      + '&#9654; also plays the phrase.';
    let html = '', last = null;
    state.slots.forEach((s, i) => {
      if (s.kind !== last) { html += `<h4>${esc(GROUPS[s.kind])}</h4>`; last = s.kind; }
      const c0 = chosen(s);
      html += `<div class="gslot${s.lock ? ' locked' : ''}" data-i="${i}">
        <span class="gno">${String(i + 1).padStart(2, '0')}</span>
        <input type="text" class="gname" maxlength="16" value="${esc(s.name || '')}" placeholder="${esc(c0 ? c0.name : '(empty)')}" title="the name in the bank">
        <select class="gkind" title="what kind of sound">${GROUP_ORDER.map((g) => `<option value="${g}"${g === s.kind ? ' selected' : ''}>${esc(GROUPS[g])}</option>`).join('')}</select>
        <span class="gcands">${s.cands.map((c, k) => `<span class="gc${s.keep === k ? ' kept' : ''}${c.new ? '' : ' orig'}" data-k="${k}"
            title="${esc(c.new ? (c.took ? `bred from ${c.from[0]} and ${c.from[1]}: ${c.took.join(', ')} from the second` : 'your edit') : 'the original: ' + c.from[0])}">
            <button class="gplay" data-k="${k}" title="hear it with the phrase">&#9654;</button>${esc(c.name)}</span>`).join('') || '<span class="lbl">empty</span>'}</span>
        <span class="gact">
          <button class="gedit" title="keep the editor's sound as it is now (your tweaks) in this slot">edit</button>
          <button class="gnewb" title="more new patches from the same source">new</button>
          <button class="gsrc" title="another source for this slot">source</button>
          <button class="gup"${i ? '' : ' disabled'} title="move up">&uarr;</button>
          <button class="glock${s.lock ? ' on' : ''}" title="lock: Generate leaves this slot alone">&#128274;</button></span></div>`;
    });
    box.innerHTML = html;
  }
  q('slots').addEventListener('click', (e) => {
    const row = e.target.closest('.gslot');
    if (!row) return;
    const i = +row.dataset.i, s = state.slots[i];
    const b = e.target.closest('button');
    if (b && b.classList.contains('gplay')) { hear(i, +b.dataset.k, true); return; }
    const chip = e.target.closest('.gc');
    if (chip) { const k = +chip.dataset.k; s.keep = s.keep === k ? null : k; hear(i, k, false); keepState(); draw(); return; }
    if (!b) return;
    if (b.classList.contains('glock')) s.lock = !s.lock;
    else if (b.classList.contains('gup')) [state.slots[i - 1], state.slots[i]] = [state.slots[i], state.slots[i - 1]];
    else if (b.classList.contains('gnewb') || b.classList.contains('gsrc')) {
      if (!pool.length) { o.status('No sources yet.', true); return; }
      if (!fillSlot(state, i, pool, { newSource: b.classList.contains('gsrc') })) o.status(`No unused ${GROUPS[s.kind]} source left.`, true);
    } else if (b.classList.contains('gedit')) {
      const snd = o.editSound();
      if (!snd) return;
      const up = Uint8Array.from(snd.up), others = s.cands.map((c) => c.up);
      s.cands.push({ name: nameOf(up).trim() || `${s.kind} edit`, up, new: isNew(up, pool, others), from: ['edit'] });
      s.keep = s.cands.length - 1;
      o.status(`Slot ${i + 1} keeps the editor's sound` + (s.cands[s.keep].new ? '.' : ': it is within 6 settings of a source, so it counts as an original.'), 'ok');
    }
    keepState(); draw();
  });
  q('slots').addEventListener('change', (e) => {
    const row = e.target.closest('.gslot');
    if (!row) return;
    const s = state.slots[+row.dataset.i];
    if (e.target.classList.contains('gname')) s.name = e.target.value.replace(/[^\x20-\x7d]/g, '').slice(0, 16);
    if (e.target.classList.contains('gkind') && e.target.value !== s.kind) {
      Object.assign(s, { kind: e.target.value, source: null, family: null, cands: [], keep: null });
      if (pool.length) fillSlot(state, +row.dataset.i, pool, { newSource: true });
    }
    keepState(); draw();
  });
  q('slots').addEventListener('keydown', (e) => { if (e.key === 'Enter' && e.target.classList.contains('gname')) e.target.blur(); });
  draw();
  return { redraw: draw, stop };
}
