# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G0: the labelling page (Kris corrects about 200 sounds) and the score of each tag source against it.

    python tools/lab/label.py [--n 200] [--out .lab/label]          # write the page
    python tools/lab/label.py --score gate-labels.json              # score name / rules / clap against Kris

Run tags.py first (embed.py too, to see CLAP's guesses on the page; the page works without them).

The page (.lab/label/label.html, local only: third-party sounds) has one card per sound: a play button (note 60,
as WP3), its name and file, a category chooser (tags.VOCAB, plus "unsure"), and a box per other tag. The boxes
start ticked where the rules say so and the category starts at the name's (else CLAP's best) guess, so Kris only
corrects. Answers are kept in the browser; "Download labels" saves g0-labels.json to send back.

The sample: n / 2 sounds whose name gives a category (to measure how often names are right) and n / 2 whose name
doesn't (where CLAP has to do the work), drawn at random with a fixed seed, silent sounds left out.

--score writes .lab/reports/labels.md:
  category  name: accuracy where the name gives one; clap: top-1 accuracy, and top-3, over all labelled
  tags      rules: precision and recall per tag; clap: per tag, the area under the ROC curve of its score, and
            the best threshold (Youden's J) - the threshold to use when CLAP tags the whole corpus
"""
from __future__ import annotations

import argparse
import html
import json
import sqlite3
import sys
from collections import defaultdict
from pathlib import Path
from typing import Dict, List, Optional

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import jp_corpus as J  # noqa: E402
import review as R  # noqa: E402
import tags as T  # noqa: E402

SEED = 9122026


def sample(lab: sqlite3.Connection, takes: Path, n: int) -> List[str]:
    """n / 2 named-category sounds and n / 2 others, not silent, fixed seed."""
    silent = set()
    if takes.exists():
        silent = {s for (s,) in sqlite3.connect(takes).execute(
            "SELECT sha_sound FROM take WHERE note = 60 AND silent")}
    named = {s for (s,) in lab.execute("SELECT DISTINCT sha_sound FROM tag WHERE source = 'name' AND"
                                       " axis = 'category'")}
    every = [s for (s,) in lab.execute("SELECT sha_sound FROM sound WHERE NOT is_init AND NOT broken"
                                       " ORDER BY sha_sound") if s not in silent]
    a = [s for s in every if s in named]
    b = [s for s in every if s not in named]
    rng = np.random.default_rng(SEED)
    pick = list(rng.choice(a, size=min(n // 2, len(a)), replace=False)) + \
        list(rng.choice(b, size=min(n - n // 2, len(b)), replace=False))
    return sorted(pick)


def proposals(lab: sqlite3.Connection, s: str) -> Dict:
    """What the sources say about one sound: {"name": {axis: [tags]}, "rules": {...}, "clap": {axis: {tag: p}}}."""
    out: Dict = {"name": defaultdict(list), "rules": defaultdict(list), "clap": defaultdict(dict)}
    for axis, tag, src, score in lab.execute("SELECT axis, tag, source, score FROM tag WHERE sha_sound = ?", (s,)):
        if src == "clap":
            out["clap"][axis][tag] = score
        else:
            out[src][axis].append(tag)
    return out


# --------------------------------------------------------------------------------------------- the page
CSS = R.CSS + """
.tags { display: flex; flex-wrap: wrap; gap: 4px 12px; margin-top: 6px; font-size: 13px; }
.tags label { display: inline-flex; gap: 4px; align-items: center; }
.axis { color: var(--dim); font-size: 12px; min-width: 64px; }
select { font: inherit; padding: 2px 6px; background: transparent; color: var(--ink); border: 1px solid var(--line);
  border-radius: 6px; }
.guess { color: var(--dim); font-size: 12px; }
.card.done { border-color: var(--ok); }
"""

JS = """
const KEY = 'patchlab-g0-labels';
let store = {};
try { store = JSON.parse(localStorage.getItem(KEY) || '{}'); } catch (e) { store = {}; }
function read(card) {
  const r = { category: card.querySelector('select').value, tags: [] };
  card.querySelectorAll('input[type=checkbox]').forEach(c => { if (c.checked) r.tags.push(c.dataset.t); });
  return r;
}
function save(card) {
  store[card.dataset.id] = Object.assign(read(card), { done: true });
  card.classList.add('done');
  try { localStorage.setItem(KEY, JSON.stringify(store)); } catch (e) {}
  count();
}
function count() {
  const n = document.querySelectorAll('.card[data-id]').length;
  document.getElementById('done').textContent = Object.keys(store).length + ' of ' + n + ' labelled';
}
document.querySelectorAll('.card[data-id]').forEach(card => {
  const s = store[card.dataset.id];
  if (!s) return;
  card.querySelector('select').value = s.category;
  card.querySelectorAll('input[type=checkbox]').forEach(c => c.checked = s.tags.includes(c.dataset.t));
  card.classList.add('done');
});
document.addEventListener('change', ev => { const c = ev.target.closest('.card'); if (c) save(c); });
let playing = null;
document.addEventListener('click', ev => {
  const b = ev.target.closest('button');
  if (!b) return;
  if (b.classList.contains('play')) {
    const a = document.getElementById('a-' + b.dataset.s);
    if (playing && playing !== a) { playing.pause(); playing.currentTime = 0; }
    document.querySelectorAll('button.play.on').forEach(x => x.classList.remove('on'));
    if (a.paused) { a.currentTime = 0; a.play(); b.classList.add('on'); playing = a;
      a.onended = () => b.classList.remove('on'); } else { a.pause(); playing = null; }
  } else if (b.classList.contains('ok')) {
    save(b.closest('.card'));
  } else if (b.id === 'dl') {
    const blob = new Blob([JSON.stringify(store, null, 1)], { type: 'application/json' });
    const u = URL.createObjectURL(blob), l = document.createElement('a');
    l.href = u; l.download = 'g0-labels.json'; l.click(); URL.revokeObjectURL(u);
  }
});
count();
"""


def page(lab: sqlite3.Connection, pick: List[str]) -> str:
    e = html.escape
    info = {s: (n or "(no name)", Path(p).name) for s, n, p in lab.execute(
        "SELECT s.sha_sound, s.name, f.path FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
        " JOIN file f ON f.id = p.file_id")}
    L = ["<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'><meta name='viewport' "
         "content='width=device-width,initial-scale=1'><title>Patch Lab: label 200 sounds</title>"
         f"<style>{CSS}</style></head><body>",
         f"<header><h1>Patch Lab: label {len(pick)} sounds</h1><p class='note'>Play each sound. Set its category "
         "and tick every tag that fits; untick what doesn't. The guesses are already filled in, so most cards only "
         "need a check: press <b>OK</b> when a card is right as it is. Answers stay in this browser; press "
         "<b>Download labels</b> when done and send the file back.</p></header>",
         "<div class='bar'><button id='dl'>Download labels</button><span id='done' class='note'></span></div><main>"]
    for k, s in enumerate(pick, 1):
        name, file = info[s]
        pr = proposals(lab, s)
        cat_guess = (pr["name"]["category"] or [None])[0]
        clap_cat = pr["clap"].get("category", {})
        clap_best = max(clap_cat, key=clap_cat.get) if clap_cat else None
        default = cat_guess or clap_best or "unsure"
        guess = []
        if cat_guess:
            guess.append(f"name says <b>{e(cat_guess)}</b>")
        if clap_cat:
            top = sorted(clap_cat.items(), key=lambda kv: -kv[1])[:3]
            guess.append("CLAP: " + ", ".join(f"{e(t)} {p:.2f}" for t, p in top))
        opts = "".join(f"<option{' selected' if c == default else ''}>{e(c)}</option>"
                       for c in T.VOCAB["category"] + ("unsure",))
        rule = {(ax, t) for ax, ts in pr["rules"].items() for t in ts} | \
            {(ax, t) for ax, ts in pr["name"].items() if ax != "category" for t in ts}
        boxes = []
        for ax, ts in T.VOCAB.items():
            if ax == "category":
                continue
            items = "".join(f"<label><input type='checkbox' data-t='{e(ax)}:{e(t)}'"
                            f"{' checked' if (ax, t) in rule else ''}>{e(t)}</label>" for t in ts)
            boxes.append(f"<div class='tags'><span class='axis'>{e(ax)}</span>{items}</div>")
        L.append(f'<div class="card" data-id="{s}"><h3>{k}. <button class="play" data-s="{s}">&#9654;</button>'
                 f'{e(name)} <span class="note">{e(file)}</span></h3>'
                 f'<div class="tags"><span class="axis">category</span><select>{opts}</select>'
                 f'<span class="guess">{" &middot; ".join(guess)}</span></div>{"".join(boxes)}'
                 f'<div class="verdict"><button class="ok yes">OK</button></div></div>')
    L.append("</main>")
    L += [f'<audio id="a-{s}" preload="none" src="audio/{s}.mp3"></audio>' for s in pick]
    L.append(f"<script>{JS}</script></body></html>")
    return "\n".join(L)


# --------------------------------------------------------------------------------------------- scoring
def auc(scores: List[float], truth: List[bool]) -> Optional[float]:
    """Area under the ROC curve (rank form; ties count half). None if one class is missing."""
    pos = [s for s, t in zip(scores, truth) if t]
    neg = [s for s, t in zip(scores, truth) if not t]
    if not pos or not neg:
        return None
    win = sum((p > n) + 0.5 * (p == n) for p in pos for n in neg)
    return win / (len(pos) * len(neg))


def best_threshold(scores: List[float], truth: List[bool]) -> Optional[float]:
    """The score threshold that maximises Youden's J (sensitivity + specificity - 1)."""
    if not any(truth) or all(truth):
        return None
    P, N = sum(truth), len(truth) - sum(truth)
    best, at = -1.0, None
    for th in sorted(set(scores)):
        tp = sum(1 for s, t in zip(scores, truth) if t and s >= th)
        tn = sum(1 for s, t in zip(scores, truth) if not t and s < th)
        j = tp / P + tn / N - 1
        if j > best:
            best, at = j, th
    return at


def score(lab: sqlite3.Connection, labels: Dict[str, dict], out: Path) -> str:
    lab_ = {s: v for s, v in labels.items() if v.get("category") and v["category"] != "unsure"}
    pr = {s: proposals(lab, s) for s in labels}
    L = ["# Patch Lab G0: tag sources against Kris's labels\n", f"{len(labels)} sounds labelled "
         f"({len(lab_)} with a category).\n", "## Category\n", "| Source | Sounds it covers | Right |", "|---|---|---|"]
    named = [(s, pr[s]["name"]["category"][0]) for s in lab_ if pr[s]["name"]["category"]]
    right = sum(1 for s, c in named if c == lab_[s]["category"])
    L.append(f"| name | {len(named)} | {right} ({100 * right / max(1, len(named)):.0f} %) |")
    clapped = [s for s in lab_ if pr[s]["clap"].get("category")]
    if clapped:
        top1 = sum(1 for s in clapped if max(pr[s]["clap"]["category"], key=pr[s]["clap"]["category"].get)
                   == lab_[s]["category"])
        top3 = sum(1 for s in clapped if lab_[s]["category"] in
                   sorted(pr[s]["clap"]["category"], key=lambda t: -pr[s]["clap"]["category"][t])[:3])
        L.append(f"| clap (top 1) | {len(clapped)} | {top1} ({100 * top1 / len(clapped):.0f} %) |")
        L.append(f"| clap (top 3) | {len(clapped)} | {top3} ({100 * top3 / len(clapped):.0f} %) |")
    else:
        L.append("| clap | 0 | (not run yet: embed.py) |")
    L += ["", "## Tags\n", "| Tag | Kris says yes | rules precision | rules recall | clap AUC | clap threshold |",
          "|---|---|---|---|---|---|"]
    thresholds = {}
    for ax, ts in T.VOCAB.items():
        if ax == "category":
            continue
        for t in ts:
            key = f"{ax}:{t}"
            truth = {s: key in labels[s].get("tags", []) for s in labels}
            yes = sum(truth.values())
            ruled = {s for s in labels if t in pr[s]["rules"].get(ax, []) or t in pr[s]["name"].get(ax, [])}
            tp = sum(1 for s in ruled if truth[s])
            prec = f"{100 * tp / len(ruled):.0f} %" if ruled else "-"
            rec = f"{100 * tp / yes:.0f} %" if yes else "-"
            cs = [s for s in labels if t in pr[s]["clap"].get(ax, {})]
            a = auc([pr[s]["clap"][ax][t] for s in cs], [truth[s] for s in cs]) if cs else None
            th = best_threshold([pr[s]["clap"][ax][t] for s in cs], [truth[s] for s in cs]) if cs else None
            if th is not None:
                thresholds[key] = th
            L.append(f"| {key} | {yes} | {prec} | {rec} | {'-' if a is None else f'{a:.2f}'} | "
                     f"{'-' if th is None else f'{th:.3f}'} |")
    out.mkdir(parents=True, exist_ok=True)
    (out / "labels.md").write_text("\n".join(L) + "\n", encoding="utf-8")
    (out / "clap-thresholds.json").write_text(json.dumps(thresholds, indent=1), encoding="utf-8")
    return "\n".join(L)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    ap.add_argument("--out", type=Path, default=Path(".lab/label"))
    ap.add_argument("--n", type=int, default=200)
    ap.add_argument("--score", type=Path, help="Kris's g0-labels.json: score the sources against it")
    ap.add_argument("--reports", type=Path, default=Path(".lab/reports"))
    args = ap.parse_args()
    lab = sqlite3.connect(args.db)
    if args.score:
        labels = json.loads(args.score.read_text(encoding="utf-8"))
        print(score(lab, labels, args.reports))
        return 0
    pick = sample(lab, args.takes, args.n)
    out: Path = args.out
    (out / "audio").mkdir(parents=True, exist_ok=True)
    from engine_mvance import MvanceEngine
    e = MvanceEngine()
    init = bytes(e.init_patch())
    data = {s: d for s, d in lab.execute("SELECT s.sha_sound, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id")}
    for s in pick:
        mp3 = out / "audio" / f"{s}.mp3"
        if not mp3.exists():
            R.write_mp3(mp3, e.render(J.playable(data[s], init), R.NOTE, R.VEL, R.GATE_MS,
                                      MvanceEngine.NOTE_ON_MS + R.GATE_MS + R.RELEASE_MS))
    (out / "label.html").write_text(page(lab, pick), encoding="utf-8")
    print(f"label: {len(pick)} sounds; open {out / 'label.html'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
