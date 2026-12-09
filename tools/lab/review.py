# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab WP6: the Gate 1 review. Banks the web library opens, and a page to listen and give a verdict.

    python tools/lab/review.py [--db .lab/lab.db] [--out .lab/review] [--families 10] [--no-audio]

Run store.py and families.py first. Writes, all under .lab/review/ (git-ignored: third-party sounds):

  banks/d2-groups.syx       every D2 group (different bytes, same sound when played), members side by side
  banks/family-NN.syx       the N largest families, one bank each, in tree order (root first, each tweak after
                            the patch it came from)
  unique/unique-NNN.syx     the clean-bank export (decision 3a): every unique sound once (its best copy), 64 a
                            bank. Families come first, in tree order, then the sounds on their own, grouped by
                            structure. unique/index.csv says which sound is in which bank and slot.
  audio/<sound>.mp3         each review sound at note 60, velocity 100, held 1.5 s, then 1.5 s of release
  review.html               the page: the groups and families, a play button per sound, the bank and slot to find
                            it in the web library, and a verdict per group / family. Verdicts are kept in the
                            browser and can be downloaded as JSON (gate1-verdicts.json) to send back

Every bank is written in the performance form tools/make_bank.py writes (jp_patch.perf_syx): one program a slot,
the sound as its UPPER and LOWER patch, SINGLE. Open it in the web library (docs/library.html, Open...) to see the
names and audition on the FM-1. JP-8000 patches are completed as the firmware completes them (jp_corpus.playable).

Read-only on lab.db.
"""
from __future__ import annotations

import argparse
import csv
import html
import sqlite3
import subprocess
import sys
import wave
from collections import defaultdict
from pathlib import Path
from typing import Dict, List, Optional, Tuple

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import dead as D  # noqa: E402
import families as FM  # noqa: E402
import jp_corpus as J  # noqa: E402
import jp_patch  # noqa: E402
from engine_mvance import MvanceEngine, load_init_patch  # noqa: E402

BANK = jp_patch.NPERF_SLOTS     # programs a bank holds (64)
NOTE, VEL = 60, 100             # the review take
GATE_MS, RELEASE_MS = 1500, 1500
MP3_KBPS = 128                  # kbit/s: the review audio


def tree_order(rows: List[tuple]) -> List[tuple]:
    """Family rows (sha, parent, depth, n_diff, diff, ...) in tree order: depth first from the root, children by hash.
    A family rooted at INIT (no row of its own) starts with INIT's tweaks."""
    kids: Dict[Optional[str], List[tuple]] = defaultdict(list)
    for r in rows:
        kids[r[1]].append(r)
    out: List[tuple] = []

    def walk(r):
        out.append(r)
        for c in sorted(kids.get(r[0], []), key=lambda x: x[0]):
            walk(c)
    for root in kids[None] or sorted(kids.get(FM.INIT_KEY, []), key=lambda x: x[0]):
        walk(root)
    return out


def write_bank(path: Path, patches: List[bytes]) -> None:
    """Up to 64 sounds as one bank of programs, slot 0 first."""
    assert len(patches) <= BANK
    path.parent.mkdir(parents=True, exist_ok=True)
    jp_patch.write_syx(path, b"".join(jp_patch.perf_syx(p, slot) for slot, p in enumerate(patches)))


def write_mp3(path: Path, audio: np.ndarray) -> None:
    """float32 (frames, 2) at 44.1 kHz -> MP3 through ffmpeg (a 16-bit WAV in between, removed after)."""
    wav = path.with_suffix(".wav")
    pcm = (np.clip(audio, -1.0, 1.0) * 32767.0).astype("<i2")
    with wave.open(str(wav), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(44100)
        w.writeframes(pcm.tobytes())
    subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(wav), "-codec:a", "libmp3lame",
                    "-b:a", f"{MP3_KBPS}k", str(path)], check=True)
    wav.unlink()


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--out", type=Path, default=Path(".lab/review"))
    ap.add_argument("--families", type=int, default=10, help="the largest N families go into the review")
    ap.add_argument("--no-audio", action="store_true", help="skip the renders (the page then has no players)")
    args = ap.parse_args()
    lab = sqlite3.connect(args.db)
    init = bytes(load_init_patch())
    info = {s: dict(name=n or "(no name)", copies=c, path=p, data=d) for s, n, c, p, d in lab.execute(
        "SELECT s.sha_sound, s.name, s.copies, f.path, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
        " JOIN file f ON f.id = p.file_id")}
    play = {s: J.playable(v["data"], init) for s, v in info.items()}
    out: Path = args.out
    out.mkdir(parents=True, exist_ok=True)
    where: Dict[str, List[str]] = defaultdict(list)      # sound -> "bank file, slot n" (1-based, as the library)

    # D2 groups
    groups = [[s for (s,) in lab.execute("SELECT sha_sound FROM sound WHERE sha_dead = ? ORDER BY copies DESC,"
                                         " sha_sound", (h,))]
              for (h,) in lab.execute("SELECT sha_dead FROM sound WHERE NOT is_init AND NOT broken GROUP BY sha_dead"
                                      " HAVING COUNT(*) > 1 ORDER BY COUNT(*) DESC, sha_dead")]
    flat = [s for g in groups for s in g]
    for b in range(0, len(flat), BANK):
        name = "d2-groups.syx" if len(flat) <= BANK else f"d2-groups-{b // BANK + 1}.syx"
        write_bank(out / "banks" / name, [play[s] for s in flat[b:b + BANK]])
        for k, s in enumerate(flat[b:b + BANK]):
            where[s].append(f"banks/{name}, slot {k + 1}")

    # families
    fams = lab.execute("SELECT family FROM family GROUP BY family HAVING COUNT(*) > 1"
                       " ORDER BY COUNT(*) DESC, family LIMIT ?", (args.families,)).fetchall()
    fam_rows: List[Tuple[int, List[tuple]]] = []
    for n, (f,) in enumerate(fams, 1):
        rows = tree_order(lab.execute("SELECT sha_sound, parent, depth, n_diff, diff, factory, audio FROM family"
                                      " WHERE family = ?", (f,)).fetchall())
        fam_rows.append((f, rows))
        name = f"family-{n:02d}.syx"
        write_bank(out / "banks" / name, [play[r[0]] for r in rows[:BANK]])
        for k, r in enumerate(rows[:BANK]):
            where[r[0]].append(f"banks/{name}, slot {k + 1}")

    # the clean-bank export: every unique sound once
    order: List[str] = []
    for (f,) in lab.execute("SELECT family FROM family GROUP BY family HAVING COUNT(*) > 1 ORDER BY COUNT(*) DESC,"
                            " family"):
        order += [r[0] for r in tree_order(lab.execute(
            "SELECT sha_sound, parent, depth, n_diff, diff FROM family WHERE family = ?", (f,)).fetchall())]
    alone = [s for (s,) in lab.execute("SELECT sha_sound FROM family WHERE family IN (SELECT family FROM family"
                                       " GROUP BY family HAVING COUNT(*) = 1)")]
    alone.sort(key=lambda s: (FM.structure(D.mask(info[s]["data"])[0]), info[s]["name"], s))
    order += alone
    fam_of = {s: f for s, f in lab.execute("SELECT sha_sound, family FROM family")}
    (out / "unique").mkdir(parents=True, exist_ok=True)
    with open(out / "unique" / "index.csv", "w", newline="", encoding="utf-8") as fcsv:
        w = csv.writer(fcsv)
        w.writerow(["bank", "slot", "sha_sound", "name", "family", "copies", "best_copy"])
        for b in range(0, len(order), BANK):
            name = f"unique-{b // BANK + 1:03d}.syx"
            write_bank(out / "unique" / name, [play[s] for s in order[b:b + BANK]])
            for k, s in enumerate(order[b:b + BANK]):
                w.writerow([name, k + 1, s, info[s]["name"], fam_of.get(s, ""), info[s]["copies"], info[s]["path"]])

    # audio
    review = sorted(set(flat) | {r[0] for _, rows in fam_rows for r in rows})
    if not args.no_audio:
        e = MvanceEngine()
        (out / "audio").mkdir(exist_ok=True)
        for s in review:
            mp3 = out / "audio" / f"{s}.mp3"
            if not mp3.exists():
                write_mp3(mp3, e.render(play[s], NOTE, VEL, GATE_MS, MvanceEngine.NOTE_ON_MS + GATE_MS + RELEASE_MS))
    (out / "review.html").write_text(page(groups, fam_rows, info, where, not args.no_audio, lab), encoding="utf-8")
    print(f"review: {len(groups)} D2 groups, {len(fam_rows)} families, {len(review)} sounds to hear; "
          f"{(len(order) + BANK - 1) // BANK} unique banks ({len(order)} sounds); open {out / 'review.html'}")
    return 0


# --------------------------------------------------------------------------------------------- the page
CSS = """
:root { --bg: #f7f5f1; --ink: #1d1b18; --dim: #6b655c; --line: #ddd6cb; --acc: #c25a00; --ok: #2f7d32; --no: #b3261e; }
@media (prefers-color-scheme: dark) {
  :root { --bg: #171512; --ink: #ece7df; --dim: #a39b8f; --line: #3a352e; --acc: #ff9a3c; --ok: #7cc47f; --no: #f28b82; } }
* { box-sizing: border-box; }
body { margin: 0; background: var(--bg); color: var(--ink); font: 15px/1.45 system-ui, sans-serif; }
header { padding: 20px 24px 8px; border-bottom: 1px solid var(--line); }
h1 { font-size: 20px; margin: 0 0 4px; } h2 { font-size: 17px; margin: 28px 0 8px; }
main { padding: 0 24px 60px; max-width: 1100px; }
.note { color: var(--dim); font-size: 13px; }
.card { border: 1px solid var(--line); border-radius: 8px; padding: 12px 14px; margin: 12px 0; }
.card h3 { font-size: 15px; margin: 0 0 8px; display: flex; gap: 10px; align-items: baseline; flex-wrap: wrap; }
.row { display: grid; grid-template-columns: auto 1fr; gap: 2px 10px; align-items: start; padding: 4px 0;
       border-top: 1px dashed var(--line); }
.row:first-of-type { border-top: 0; }
.name { font-weight: 600; } .meta { color: var(--dim); font-size: 12px; } .diff { font-family: ui-monospace, monospace;
  font-size: 12px; color: var(--acc); word-break: break-word; }
button.play { width: 34px; height: 30px; border-radius: 6px; border: 1px solid var(--line); background: transparent;
  color: var(--ink); cursor: pointer; font-size: 14px; }
button.play.on { background: var(--acc); color: #fff; border-color: var(--acc); }
.verdict { display: flex; gap: 6px; flex-wrap: wrap; align-items: center; margin-top: 8px; }
.verdict button { border: 1px solid var(--line); background: transparent; color: var(--ink); border-radius: 14px;
  padding: 3px 12px; cursor: pointer; font-size: 13px; }
.verdict button.sel.yes { background: var(--ok); border-color: var(--ok); color: #fff; }
.verdict button.sel.part { background: var(--acc); border-color: var(--acc); color: #fff; }
.verdict button.sel.no { background: var(--no); border-color: var(--no); color: #fff; }
.verdict input { flex: 1; min-width: 180px; padding: 4px 8px; border: 1px solid var(--line); border-radius: 6px;
  background: transparent; color: var(--ink); }
.badge { font-size: 11px; border-radius: 8px; padding: 1px 7px; margin-left: 4px; border: 1px solid var(--line);
  color: var(--dim); }
.badge.fac { color: var(--acc); border-color: var(--acc); }
.badge.weak { color: #fff; background: var(--no); border-color: var(--no); }
.bar { position: sticky; top: 0; background: var(--bg); padding: 8px 24px; border-bottom: 1px solid var(--line);
  display: flex; gap: 12px; align-items: center; z-index: 2; }
.bar button { border: 1px solid var(--acc); background: var(--acc); color: #fff; border-radius: 6px; padding: 5px 12px;
  cursor: pointer; }
"""

JS = """
const KEY = 'patchlab-gate1';
let store = {};
try { store = JSON.parse(localStorage.getItem(KEY) || '{}'); } catch (e) { store = {}; }
function save() { try { localStorage.setItem(KEY, JSON.stringify(store)); } catch (e) {} count(); }
function count() {
  const n = document.querySelectorAll('.card[data-id]').length;
  const d = Object.values(store).filter(v => v && v.v).length;
  document.getElementById('done').textContent = d + ' of ' + n + ' judged';
}
let playing = null;
document.addEventListener('click', ev => {
  const b = ev.target.closest('button');
  if (!b) return;
  if (b.classList.contains('play')) {
    const a = document.getElementById('a-' + b.dataset.s);
    if (playing && playing !== a) { playing.pause(); playing.currentTime = 0; }
    document.querySelectorAll('button.play.on').forEach(x => x.classList.remove('on'));
    if (a.paused) { a.currentTime = 0; a.play(); b.classList.add('on'); playing = a;
      a.onended = () => b.classList.remove('on'); }
    else { a.pause(); playing = null; }
  } else if (b.dataset.v) {
    const card = b.closest('.card'), id = card.dataset.id;
    store[id] = Object.assign(store[id] || {}, { v: b.dataset.v });
    card.querySelectorAll('.verdict button').forEach(x => x.classList.toggle('sel', x === b));
    save();
  } else if (b.id === 'dl') {
    const blob = new Blob([JSON.stringify(store, null, 1)], { type: 'application/json' });
    const u = URL.createObjectURL(blob), l = document.createElement('a');
    l.href = u; l.download = 'gate1-verdicts.json'; l.click(); URL.revokeObjectURL(u);
  }
});
document.addEventListener('input', ev => {
  const card = ev.target.closest('.card');
  if (!card || !ev.target.matches('.verdict input')) return;
  store[card.dataset.id] = Object.assign(store[card.dataset.id] || {}, { note: ev.target.value });
  save();
});
document.querySelectorAll('.card[data-id]').forEach(card => {
  const s = store[card.dataset.id];
  if (!s) return;
  card.querySelectorAll('.verdict button').forEach(x => x.classList.toggle('sel', x.dataset.v === s.v));
  const i = card.querySelector('.verdict input'); if (i && s.note) i.value = s.note;
});
count();
"""


def page(groups, fam_rows, info, where, audio: bool, lab) -> str:
    e = html.escape
    sounds = sorted(set(s for g in groups for s in g) | {r[0] for _, rows in fam_rows for r in rows})

    def player(s):
        return f'<button class="play" data-s="{s}" title="play">&#9654;</button>' if audio else "<span></span>"

    def line(s, extra="", indent=0, badges=""):
        i = info[s]
        loc = "; ".join(where.get(s, []))
        return (f'<div class="row" style="padding-left:{indent * 18}px">{player(s)}<div><span class="name">'
                f'{e(i["name"])}</span>{badges} <span class="meta">{i["copies"]}&times; &middot; '
                f'{e(Path(i["path"]).name)} &middot; {e(loc)}</span>{extra}</div></div>')

    def badges(fac, au):
        b = ' <span class="badge fac">factory</span>' if fac else ""
        if au is not None:
            weak = au >= FM.WEAK_LINK
            b += (f' <span class="badge {"weak" if weak else "link"}" title="audio distance to its parent (WP3); '
                  f'{FM.WEAK_LINK} or more: as far apart as many unrelated sounds">link {au:.2f}'
                  f'{" weak" if weak else ""}</span>')
        return b

    def verdict(yes, part, no):
        return ('<div class="verdict">'
                f'<button data-v="yes" class="yes">{yes}</button><button data-v="part" class="part">{part}</button>'
                f'<button data-v="no" class="no">{no}</button><input placeholder="note (optional)"></div>')
    tiers = dict(lab.execute("SELECT key, value FROM meta"))
    n_sounds = lab.execute("SELECT COUNT(*) FROM family").fetchone()[0]
    L = ["<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'><meta name='viewport' "
         "content='width=device-width,initial-scale=1'><title>Patch Lab: Gate 1 review</title>"
         f"<style>{CSS}</style></head><body>",
         "<header><h1>Patch Lab: Gate 1 review</h1><p class='note'>Listen, then judge each card. Your verdicts are "
         "kept in this browser; press <b>Download verdicts</b> when done and send the file back. The bank and slot "
         "beside each sound open in the web library (docs/library.html, Open&hellip;) to audition on the FM-1. "
         f"Corpus: {n_sounds} unique sounds (INIT copies and broken patches left out) from {e(tiers.get('files', '?'))} "
         "files.</p>"
         "</header>",
         "<div class='bar'><button id='dl'>Download verdicts</button><span id='done' class='note'></span></div><main>",
         f"<h2>Same sound, different bytes ({len(groups)} groups)</h2>",
         "<p class='note'>Each group differs only in bytes the patch cannot use (dead.py). They should sound the "
         "same. Orange text: the bytes that differ from the first.</p>"]
    for gi, g in enumerate(groups, 1):
        first = info[g[0]]["data"]
        L.append(f'<div class="card" data-id="d2-{gi}"><h3>Group {gi}</h3>')
        for k, s in enumerate(g):
            d = info[s]["data"]
            diff = [i for i in range(16, min(len(first), len(d))) if first[i] != d[i]]
            L.append(line(s, f'<div class="diff">bytes {diff}</div>' if k else ""))
        L.append(verdict("same sound", "nearly", "different") + "</div>")
    L += [f"<h2>Families ({len(fam_rows)} largest)</h2>",
          "<p class='note'>A family is one patch and the tweaks made from it (same structure, at most 8 live "
          "parameters changed). Indented: a tweak of the line above it. Orange: what changed from its parent. "
          "<i>factory</i>: a sound in a file .lab/factory.txt names, chosen as root first. <i>link</i>: how far it "
          "sounds from its parent; <i>weak</i> links sound as far apart as many unrelated patches. A family of "
          "sounds made from INIT starts at INIT.</p>"]
    for n, (f, rows) in enumerate(fam_rows, 1):
        L.append(f'<div class="card" data-id="family-{f}"><h3>Family {n} <span class="note">'
                 f'{len(rows)} sounds &middot; banks/family-{n:02d}.syx</span></h3>')
        if rows and rows[0][1] == FM.INIT_KEY:
            L.append('<div class="row"><span></span><div><span class="name">INIT</span> <span class="meta">the INIT '
                     'patch: the sounds below were each made from it</span></div></div>')
        for s, par, dep, nd, diff, fac, au in rows:
            L.append(line(s, f'<div class="diff">{e(diff)}</div>' if diff else "", dep, badges(fac, au)))
        L.append(verdict("one family", "partly", "not related") + "</div>")
    L.append("</main>")
    if audio:
        L += [f'<audio id="a-{s}" preload="none" src="audio/{s}.mp3"></audio>' for s in sounds]
    L.append(f"<script>{JS}</script></body></html>")
    return "\n".join(L)


if __name__ == "__main__":
    sys.exit(main())
