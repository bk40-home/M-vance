# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G3-0: the training set for the learned generator. Every unique sound as a row of parameter tokens, with
the CLAP audio embedding of its own render as the condition, split by family.

    python tools/lab/g3data.py [--lab .lab]            # -> .lab/g3/dataset.npz and .lab/g3/dataset.md

Decisions (Kris 2026-12-09): L1b no augmentation (the unique sounds only), L2a split by family 90 / 10, L3a the
one-byte parameters only. numpy only, and the engine's parameter table (the M-vance host build), so it runs anywhere
the database is; no CLAP needed (embed.py already stored every sound's audio embedding).

Rows: every sound that is neither INIT nor broken, not silent at note 60, and has a CLAP embedding (5,885).
Tokens: one per one-byte parameter (TOKEN_PARAMS: about 72, enums and switches included; the name and the 80
  two-byte morph / velocity offsets are not tokens: generated patches get them from INIT, at rest). A token is
  value - min, clipped to the parameter's range (the firmware clamps out-of-range bytes the same way). Dead
  parameters (dead.mask: unheard in this patch) take their rest value, so the model is not taught noise it cannot
  hear.
Condition: the 512-number CLAP audio embedding (unit length), from takes.db.
Split: whole families (WP5) go to test, chosen at random (fixed seed) until TEST_SHARE of the sounds are there; a
  sound in no family is a family of its own. A patch-level split would put tweaked copies of test patches in
  training (proposal section 5, Evaluation).

dataset.npz: tok (N x P uint8), cond (N x 512 float32), test (N bool), family (N int), sha (N str), name (N str),
  params (JSON: key, offset, min, max, kind, group, size per token), meta (JSON).
"""
from __future__ import annotations

import argparse
import json
import sqlite3
import sys
from pathlib import Path
from typing import Dict, List

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import dead as D  # noqa: E402
import jp_corpus as J  # noqa: E402

SEED = 9122026
TEST_SHARE = 0.10
NAME_END = 16


def token_params(params: List[dict]) -> List[dict]:
    """L3a: the one-byte parameters past the name, in patch order."""
    return sorted((p for p in params if p.get("size", 1) == 1 and p["offset"] >= NAME_END),
                  key=lambda p: p["offset"])


def masked_patch(data: bytes, init: bytes) -> bytes:
    """The playable 248 bytes with every dead parameter at its rest value (dead.mask covers 16..238 and 243..245)."""
    full = bytearray(J.playable(data, init))
    m = D.mask(data)[0]
    pos = list(range(D.NAME_END, D.SOUND_END)) + list(D.EXTRA)
    for i, v in zip(pos, m):
        if i < len(full):
            full[i] = v
    return bytes(full)


def tokens(patch: bytes, tp: List[dict]) -> np.ndarray:
    return np.array([min(max(patch[p["offset"]], p["min"]), p["max"]) - p["min"] for p in tp], dtype=np.uint8)


def split(families: np.ndarray, share: float, seed: int) -> np.ndarray:
    """Whole families to test until `share` of the rows are there."""
    ids, counts = np.unique(families, return_counts=True)
    order = np.random.default_rng(seed).permutation(len(ids))
    test_ids, n = set(), 0
    for i in order:
        if n >= share * len(families):
            break
        if counts[i] > 0.02 * len(families):            # (a giant family, INIT's tweaks: keep it in training)
            continue
        test_ids.add(ids[i])
        n += counts[i]
    return np.array([f in test_ids for f in families])


def build(lab: sqlite3.Connection, tk: sqlite3.Connection, params: List[dict], init: bytes) -> Dict[str, np.ndarray]:
    tp = token_params(params)
    model = next((m for (m,) in tk.execute("SELECT DISTINCT model FROM clap") if m.startswith("laion")), None)
    if model is None:
        sys.exit("g3data: no CLAP embeddings in takes.db; run embed.py first")
    clap = {s: np.frombuffer(v, dtype=np.float32) for s, v in
            tk.execute("SELECT sha_sound, vec FROM clap WHERE model = ?", (model,))}
    fam = {}
    if lab.execute("SELECT 1 FROM sqlite_master WHERE name = 'family'").fetchone():
        fam = {s: f for s, f in lab.execute("SELECT sha_sound, family FROM family")}
    silent = {s for (s,) in tk.execute("SELECT sha_sound FROM take WHERE note = 60 AND silent")}   # (CLAP of silence)
    rows = [(s, n or "", d) for s, n, d in lab.execute(
        "SELECT s.sha_sound, s.name, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
        " WHERE NOT s.is_init AND NOT s.broken ORDER BY s.sha_sound") if s in clap and s not in silent]
    tok = np.stack([tokens(masked_patch(bytes(d), init), tp) for _, _, d in rows])
    cond = np.stack([clap[s] for s, _, _ in rows]).astype(np.float32)
    family = np.array([fam.get(s, -1 - i) for i, (s, _, _) in enumerate(rows)])
    test = split(family, TEST_SHARE, SEED)
    keep = ("key", "offset", "min", "max", "kind", "group", "size")
    return {"tok": tok, "cond": cond, "test": test, "family": family,
            "sha": np.array([s for s, _, _ in rows]), "name": np.array([n for _, n, _ in rows]),
            "params": np.array(json.dumps([{k: p.get(k, 1) for k in keep} for p in tp])),
            "meta": np.array(json.dumps({"clap_model": model, "seed": SEED, "test_share": TEST_SHARE}))}


def report(ds: Dict[str, np.ndarray]) -> str:
    tp = json.loads(str(ds["params"]))
    tok, test = ds["tok"], ds["test"]
    n_fam = len(np.unique(ds["family"]))
    n_test_fam = len(np.unique(ds["family"][test]))
    # the baseline G3-1 must beat: each parameter guessed from its own training histogram (cross-entropy, nats)
    ce = []
    for j, p in enumerate(tp):
        h = np.bincount(tok[~test, j], minlength=p["max"] - p["min"] + 1) + 1.0
        h /= h.sum()
        ce.append(float(-np.log(h[tok[test, j]]).mean()))
    varied = sum(1 for j in range(tok.shape[1]) if len(np.unique(tok[:, j])) > 1)
    L = ["# Patch Lab G3-0: the training set\n",
         f"- {len(tok)} sounds, {tok.shape[1]} tokens each ({varied} of them vary across the corpus)",
         f"- train {int((~test).sum())}, test {int(test.sum())} ({100 * test.mean():.1f} %), "
         f"{n_test_fam} of {n_fam} families in test",
         f"- condition: CLAP audio embedding, {ds['cond'].shape[1]} numbers",
         f"- baseline to beat (each parameter from its own histogram): {np.mean(ce):.3f} nats per token on test", "",
         "| Token | Offset | Range | Kind | Group | Distinct values | Baseline nats |", "|---|---|---|---|---|---|---|"]
    for j, p in enumerate(tp):
        L.append(f"| {p['key']} | {p['offset']} | {p['min']}..{p['max']} | {p['kind']} | {p['group']} | "
                 f"{len(np.unique(tok[:, j]))} | {ce[j]:.2f} |")
    return "\n".join(L) + "\n"


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lab", type=Path, default=Path(".lab"))
    a = ap.parse_args()
    from engine_mvance import MvanceEngine, load_init_patch
    e = MvanceEngine()
    params = e.params()
    init = bytes(load_init_patch())
    lab = sqlite3.connect(f"file:{a.lab / 'lab.db'}?mode=ro", uri=True)
    tk = sqlite3.connect(f"file:{a.lab / 'takes.db'}?mode=ro", uri=True)
    ds = build(lab, tk, params, init)
    out = a.lab / "g3"
    out.mkdir(parents=True, exist_ok=True)
    np.savez_compressed(out / "dataset.npz", **ds)
    text = report(ds)
    (out / "dataset.md").write_text(text, encoding="utf-8")
    print("\n".join(text.splitlines()[:6]))
    print(f"g3data: {out / 'dataset.npz'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
