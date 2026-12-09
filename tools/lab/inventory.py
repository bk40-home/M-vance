# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab, phase 0: inventory a folder of JP-8000 / JP-8080 sound sets.

    python tools/lab/inventory.py <sound-set folder> [--out .lab/inventory]

Reads every file (archives opened in memory, see jp_corpus.py) and writes, into --out:
  files.csv     one row per file or archive member: form, message counts, patches, performances, problems
  patches.csv   one row per patch found, performance layers included, with its two identity hashes
  perfs.csv     one row per performance: name, key mode, upper / lower patch names and hashes
  report.md     the summary: counts, problems, exact duplicates, and which copies of each set are redundant

Read-only: nothing under the sound-set folder is changed, moved or deleted.

Identity (proposal 2026-12-09 WP2, tiers D0 / D1 only; D2 needs the dead-parameter rules of WP2):
  D0  sha_all    every byte that arrived, the name included
  D1  sha_sound  bytes 16..238: the sound, without the name, on the 239 bytes JP-8000 and JP-8080 share
  D1p sha_panel  bytes 16..73: the panel only (morph / velocity bytes 74..238 left out)
INIT sounds (jp_corpus.is_init: within 3 panel bytes of the INIT, whatever the name) are counted on their own
and left out of the unique counts.
"""
from __future__ import annotations

import argparse
import csv
from collections import Counter, defaultdict
from pathlib import Path
from typing import Dict, List, Set

import sys

import jp_corpus as J

sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "match"))
from engine_mvance import load_params  # noqa: E402  (M-vance's parameter ranges: firmware/gen/mv_params.h)

KEY_MODE = {0: "SINGLE", 1: "DUAL", 2: "SPLIT"}    # performance common byte 0x10 (as mid2bank.c reads it)
MIN_SHARED = 0.95           # fraction: a file whose sounds are this much found elsewhere is "covered"


def group_of(source: str) -> str:
    """The source set a file belongs to: its first folder under the root (archive members included)."""
    parts = Path(source.split("!")[0]).parts
    if len(parts) > 2 and parts[1] == "_unsorted":
        return "/".join(parts[1:3]) if len(parts) > 3 else "_unsorted"
    return parts[1] if len(parts) > 2 else parts[0]


def all_patches(reps: List[J.FileReport]):
    """Every patch occurrence: (report, patch, performance slot or None)."""
    for r in reps:
        for p in r.patches:
            yield r, p, None
        for pf in r.perfs:
            for p in (pf.upper, pf.lower):
                if p is not None:
                    yield r, p, pf.slot


def write_csvs(reps: List[J.FileReport], out: Path, params: list) -> None:
    with open(out / "files.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["source", "group", "form", "bytes", "messages", "jp_dt1", "bad_sum", "bad_frame", "other",
                    "unused_addr", "patches", "perfs", "models", "note"])
        for r in reps:
            models = sorted({p.model for _, p, _ in all_patches([r])})
            w.writerow([r.source, group_of(r.source), r.form, r.size, r.messages, r.jp_dt1, r.bad_sum, r.bad_frame,
                        r.other, r.unused_addr, len(r.patches), len(r.perfs), "+".join(models), r.note])
    with open(out / "patches.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["source", "group", "kind", "slot", "perf_slot", "name", "model", "bytes", "holes", "flags",
                    "out_of_range", "sha_all", "sha_sound", "sha_panel"])
        for r, p, ps in all_patches(reps):
            w.writerow([r.source, group_of(r.source), p.kind, p.slot, "" if ps is None else ps, p.name, p.model,
                        len(p.data), p.holes, p.flags, " ".join(map(str, J.out_of_range(p, params))),
                        p.sha_all(), p.sha_sound(), p.sha_panel()])
    with open(out / "perfs.csv", "w", newline="", encoding="utf-8") as f:
        w = csv.writer(f)
        w.writerow(["source", "group", "slot", "name", "key_mode", "upper", "upper_sha", "lower", "lower_sha", "flags"])
        for r in reps:
            for pf in r.perfs:
                km = pf.common[0x10] if r.form != "winjplib-pfm" and len(pf.common) > 0x10 else None
                w.writerow([r.source, group_of(r.source), pf.slot, pf.name, KEY_MODE.get(km, "" if km is None else km),
                            pf.upper.name if pf.upper else "", pf.upper.sha_sound() if pf.upper else "",
                            pf.lower.name if pf.lower else "", pf.lower.sha_sound() if pf.lower else "", pf.flags])


def report(reps: List[J.FileReport], root: Path, params: list) -> str:
    occ = list(all_patches(reps))
    by_file: Dict[str, Set[str]] = defaultdict(set)
    files_of: Dict[str, Set[str]] = defaultdict(set)
    groups_of: Dict[str, Set[str]] = defaultdict(set)
    inits = 0
    ref = J.init_reference([p for _, p, _ in occ])
    for r, p, _ in occ:
        if p.model == "partial":
            continue
        if J.is_init(p, ref):
            inits += 1
            continue
        s = p.sha_sound()
        by_file[r.source].add(s)
        files_of[s].add(r.source)
        groups_of[s].add(group_of(r.source))
    real = [p for _, p, _ in occ if p.model != "partial" and not J.is_init(p, ref)]
    d0 = {p.sha_all() for p in real}
    d1 = set(files_of)
    d1p = {p.sha_panel() for p in real}
    perfs = [pf for r in reps for pf in r.perfs]
    L: List[str] = []
    a = L.append
    a(f"# Patch Lab phase 0: inventory of `{root.name}`\n")
    a("Generated by `tools/lab/inventory.py`. Read-only: nothing in the folder was changed.\n")
    a("## Totals\n")
    forms = Counter(r.form for r in reps)
    a("| | Count |\n|---|---|")
    a(f"| Files and archive members read | {len(reps)} |")
    for k, v in sorted(forms.items()):
        a(f"| — {k} | {v} |")
    a(f"| Patch occurrences (single patches + performance layers) | {len(occ)} |")
    a(f"| — single patches | {sum(len(r.patches) for r in reps)} |")
    a(f"| — performances (2 layers each) | {len(perfs)} |")
    a(f"| — of those, INIT sounds (left out below) | {inits} |")
    a(f"| — of those, partial (under 239 bytes, left out below) | {sum(1 for _, p, _ in occ if p.model == 'partial')} |")
    a(f"| Unique D0 (same bytes and name) | {len(d0)} |")
    a(f"| **Unique D1 (same sound bytes, name ignored)** | **{len(d1)}** |")
    a(f"| Unique D1p (same panel bytes; morph / velocity ignored) | {len(d1p)} |")
    models = Counter(p.model for _, p, _ in occ)
    a(f"| Models (by length) | {', '.join(f'{k} {v}' for k, v in sorted(models.items()))} |\n")

    a("## Problems found\n")
    a("| File | Problem |\n|---|---|")
    for r in reps:
        probs = []
        if r.note:
            probs.append(r.note)
        if r.bad_sum:
            probs.append(f"{r.bad_sum} wrong checksums (kept, flagged bad-sum)")
        if r.bad_frame:
            probs.append(f"{r.bad_frame} broken messages (dropped)")
        if r.other:
            probs.append(f"{r.other} messages not JP DT1 (dropped)")
        if r.unused_addr and r.unused_addr != len(r.perfs):
            probs.append(f"{r.unused_addr} messages outside the patch / performance areas")
        holes = sum(p.holes for _, p, _ in all_patches([r]))
        if holes:
            probs.append(f"{holes} patch bytes never written")
        if r.tail_moved:
            probs.append(f"{r.tail_moved} JP-8080 tails addressed to byte 128, put back at 242 (flagged tail-moved)")
        oor = sum(1 for _, p, _ in all_patches([r]) if J.out_of_range(p, params))
        if oor:
            probs.append(f"{oor} patches with values out of range")
        if probs and r.form != "skipped":
            a(f"| `{r.source}` | {'; '.join(probs)} |")
    a("")

    a("## Source sets: how much of each is found elsewhere\n")
    a("A source set is a top folder (an archive folder, `_Freeware`, `_unreleased`, `_unsorted`, `_unsorted/Trance`).")
    a("*Only here* counts the D1 sounds that no other set has.\n")
    a("| Source set | Files | Sounds (D1) | Only here |\n|---|---|---|---|")
    gs: Dict[str, Set[str]] = defaultdict(set)
    gf: Dict[str, Set[str]] = defaultdict(set)
    for src, ss in by_file.items():
        gs[group_of(src)] |= ss
        gf[group_of(src)].add(src)
    for g in sorted(gs):
        only = sum(1 for s in gs[g] if groups_of[s] == {g})
        a(f"| `{g}` | {len(gf[g])} | {len(gs[g])} | {only} |")
    a("")

    a("## Files whose sounds are all found in another file\n")
    a(f"A file is listed when at least {MIN_SHARED:.0%} of its sounds are in one other file. "
      "These are the redundant copies. **Nothing is deleted: Kris decides.**\n")
    a("| File | Covered by | Shared |\n|---|---|---|")
    srcs = sorted(by_file, key=lambda s: (-len(by_file[s]), s))
    for s in srcs:
        mine = by_file[s]
        if not mine:
            continue
        best, bn = "", 0
        cand = Counter(o for h in mine for o in files_of[h] if o != s)
        for o, n in cand.most_common(1):
            best, bn = o, n
        if bn >= MIN_SHARED * len(mine):
            a(f"| `{s}` | `{best}` | {bn}/{len(mine)} |")
    a("")

    flagged = [p for p in real if p.flags.find("bad-sum") >= 0]
    clean = {p.sha_sound() for p in real if "bad-sum" not in p.flags}
    if flagged:
        a("## Wrong-checksum copies\n")
        a(f"{len(flagged)} patch occurrences came from messages with a wrong checksum. "
          f"{sum(1 for p in flagged if p.sha_sound() in clean)} of them also exist with a good checksum elsewhere; "
          f"{len({p.sha_sound() for p in flagged} - clean)} sounds exist only in wrong-checksum copies.\n")

    dup = Counter(len(v) for v in files_of.values())
    a("## How often each sound appears\n")
    a("| Files holding the same sound | Sounds |\n|---|---|")
    for k in sorted(dup):
        a(f"| {k} | {dup[k]} |")
    a("")
    return "\n".join(L)


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("root", type=Path, help="the sound-set folder (read only)")
    ap.add_argument("--out", type=Path, default=Path(".lab/inventory"), help="output folder (git-ignored)")
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    params = load_params()
    reps = J.read_tree(args.root)
    write_csvs(reps, args.out, params)
    md = report(reps, args.root, params)
    (args.out / "report.md").write_text(md, encoding="utf-8")
    print(f"inventory: {len(reps)} files, report in {args.out / 'report.md'}")


if __name__ == "__main__":
    main()
