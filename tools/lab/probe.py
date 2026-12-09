# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab C1: tags and categories learned from Kris's labels (a "probe" per tag on top of what we already have).

    python tools/lab/probe.py [--labels .lab/g0-labels.json]            # cross-validate, write the report
    python tools/lab/probe.py --write                                    # ... then fit on all labels, tag the corpus

Why: zero-shot CLAP (text against audio) scored near chance on most synth words (G0: bright 0.60, evolving 0.45).
Its audio embedding still holds the information; a small trained layer on top usually finds it. The probe is that
layer: an L2-regularised logistic regression per tag (softmax for the category), trained on the 200 labelled sounds.

Features, three blocks, each reduced to K_PCA whitened components by a PCA fitted on the WHOLE corpus (unlabelled, so
no label leaks; it only decides which directions exist):
  clap   CLAP audio embedding, note 60 (embed.py; 512)
  wp3    WP3 descriptor vectors, notes 36 / 60 / 84 side by side (describe.py; 3 x 459; a silent take is filled with
         the corpus mean)
  bytes  the D2-masked sound bytes / 127 (dead.mask; dead parameters can't mislead), plus one-hot OSC1 wave,
         OSC2 wave, filter type and MULTI-FX family (the structure families.py groups by)
Feature sets tried: clap, wp3, bytes, clap+wp3, all.

Honest scoring (nested cross-validation): 5 outer folds; inside each, 4 inner folds choose the feature set and the
L2 strength per tag; the outer fold's sounds are then predicted by a model that never saw them. The AUC and the
thresholds come from those outer predictions only. Tags with fewer than MIN_YES "yes" (or "no") labels are skipped:
there is nothing to learn from 2 examples.

Decision per tag: the probe's threshold is the lowest score at which its own precision (outer predictions) is still
at least TARGET_PRECISION (or the tag's own target in PRECISION_FOR); the tag is then "rules OR probe >= threshold". A tag is adopted only if its probe AUC is at
least MIN_AUC, such a threshold exists, and "rules OR probe" recalls at least MIN_GAIN more than the rules alone
(where the rules already find everything - the byte tags - a probe could only add false alarms). (The threshold is chosen on the same outer predictions it is scored on,
so its precision / recall are slightly optimistic; the AUC is not.)

Outputs (local, third-party data):
  .lab/reports/probe.md            the comparison: rules, zero-shot CLAP (softmax and raw cosine), probe
  .lab/reports/probe-tags.json     adopted tags: {"axis:tag": {"threshold", "features", "lam", "auc"}}
  with --write:
  .lab/models/probe.npz            PCA + model weights: scores any new render (the generator's check later)
  lab.db tag rows, source "probe"  score = probability, every sound, adopted tags and every category
"""
from __future__ import annotations

import argparse
import json
import sqlite3
import sys
from pathlib import Path
from typing import Dict, List, Optional, Sequence, Tuple

import numpy as np
from scipy.optimize import minimize
from scipy.special import expit, log_softmax
from scipy.stats import rankdata

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import dead as D  # noqa: E402
import tags as T  # noqa: E402

SEED = 9122026
K_PCA = 48                                  # components kept per feature block
LAMBDAS = (0.003, 0.01, 0.03, 0.1, 0.3)     # L2 strength (features are whitened, loss is a mean)
OUTER, INNER = 5, 4                         # cross-validation folds
MIN_YES = 8                                 # a tag needs this many "yes" and "no" labels to be learned
MIN_AUC = 0.70                              # ... and this honest AUC to be adopted
MIN_GAIN = 0.05                             # ... and "rules OR probe" must find this much more than the rules alone
TARGET_PRECISION = 0.90                     # the probe's threshold keeps its precision at least this
PRECISION_FOR: Dict[str, float] = {}       # per-tag exceptions {"axis:tag": target}. C2a (2026-12-09) tried 85 % for
                                            # plucky and hollow: neither got there (plucky tops out near 80 %, mostly
                                            # re-finding what the rules find; hollow has 11 labels), so none is set
FEATURE_SETS: Dict[str, Tuple[str, ...]] = {
    "clap": ("clap",), "wp3": ("wp3",), "bytes": ("bytes",), "clap+wp3": ("clap", "wp3"),
    "all": ("clap", "wp3", "bytes"),
}
NOTES = (36, 60, 84)
FILTER_TYPE = 39                            # byte offset (families.structure uses it too)
MFX_FAMILY = (0, 0, 0, 0, 1, 1, 1, 2, 2, 2, 2, 2, 2)   # MULTI-FX TYPE -> chorus / flanger / phaser (families.py)


# --------------------------------------------------------------------------------------------- features
def byte_features(data: bytes) -> np.ndarray:
    """Masked sound bytes / 127, then the categorical parameters one-hot (fixed widths so every sound lines up)."""
    m = np.frombuffer(D.mask(data)[0], dtype=np.uint8).astype(np.float32)
    at = lambda i: int(m[i - D.NAME_END])                                   # noqa: E731  masked byte i (i < 239)
    mfx = at(D.MFX_TYPE)
    fam = MFX_FAMILY[mfx] + 1 if at(D.MFX_LEVEL) and mfx < len(MFX_FAMILY) else 0
    hot = []
    for v, width in ((at(D.OSC1_WAVE), 16), (at(D.OSC2_WAVE), 16), (at(FILTER_TYPE), 8), (fam, 4)):
        h = np.zeros(width, np.float32)
        h[min(v, width - 1)] = 1.0
        hot.append(h)
    return np.concatenate([m / 127.0] + hot)


def load_blocks(lab: sqlite3.Connection, tk: sqlite3.Connection) -> Tuple[List[str], Dict[str, np.ndarray], str]:
    """Every playable sound (not INIT, not broken) -> raw feature blocks, rows in sha order."""
    shas = [s for (s,) in lab.execute("SELECT sha_sound FROM sound WHERE NOT is_init AND NOT broken"
                                      " ORDER BY sha_sound")]
    row = {s: i for i, s in enumerate(shas)}
    models = [m for (m,) in tk.execute("SELECT DISTINCT model FROM clap")]
    if not models:
        sys.exit("probe: no CLAP embeddings in takes.db; run embed.py first")
    model = next((m for m in models if m.startswith("laion-clap")), models[0])
    clap = np.full((len(shas), 0), np.nan, np.float32)
    for s, v in tk.execute("SELECT sha_sound, vec FROM clap WHERE model = ?", (model,)):
        if s in row:
            x = np.frombuffer(v, dtype=np.float32)
            if clap.shape[1] == 0:
                clap = np.full((len(shas), len(x)), np.nan, np.float32)
            clap[row[s]] = x
    wp3: Optional[np.ndarray] = None
    for s, note, vec in tk.execute("SELECT sha_sound, note, vec FROM take"):
        if s not in row or note not in NOTES or vec is None:
            continue
        x = np.frombuffer(vec, dtype=np.float32)
        if wp3 is None:
            wp3 = np.full((len(shas), len(NOTES) * len(x)), np.nan, np.float32)
        k = NOTES.index(note)
        wp3[row[s], k * len(x):(k + 1) * len(x)] = x
    data = {s: d for s, d in lab.execute("SELECT s.sha_sound, p.data FROM sound s JOIN patch p"
                                         " ON p.id = s.rep_patch_id")}
    byt = np.stack([byte_features(data[s]) for s in shas])
    missing = int(np.isnan(clap).all(axis=1).sum())
    if missing:
        sys.exit(f"probe: {missing} sounds have no CLAP embedding; run embed.py (it adds only the missing ones)")
    return shas, {"clap": clap, "wp3": wp3, "bytes": byt}, model


def pca_fit(x: np.ndarray, k: int) -> Dict[str, np.ndarray]:
    """Standardise each column (NaN -> column mean), then the top k principal directions, scaled to unit variance."""
    mean = np.nanmean(x, axis=0)
    x = np.where(np.isnan(x), mean, x)
    std = x.std(axis=0)
    std[std < 1e-9] = 1.0
    z = (x - mean) / std
    _, sv, vt = np.linalg.svd(z, full_matrices=False)
    k = min(k, len(sv))
    scale = sv[:k] / np.sqrt(len(z))                                        # std of each component
    return {"mean": mean.astype(np.float32), "std": std.astype(np.float32),
            "comp": (vt[:k] / scale[:, None]).astype(np.float32),
            "explained": float((sv[:k] ** 2).sum() / (sv ** 2).sum())}


def pca_apply(x: np.ndarray, p: Dict[str, np.ndarray]) -> np.ndarray:
    x = np.where(np.isnan(x), p["mean"], x)
    return ((x - p["mean"]) / p["std"]) @ p["comp"].T


# --------------------------------------------------------------------------------------------- models
def fit_binary(X: np.ndarray, Y: np.ndarray, lam: float) -> Tuple[np.ndarray, np.ndarray]:
    """Independent L2 logistic regressions, one per column of Y (0/1), each with its classes weighted to balance.
    One L-BFGS run over all columns at once (they don't interact). -> W (p x T), b (T)."""
    n, p = X.shape
    t = Y.shape[1]
    pos = Y.sum(axis=0)
    w = np.where(Y > 0, n / (2.0 * np.maximum(pos, 1)), n / (2.0 * np.maximum(n - pos, 1)))
    sgn = 2.0 * Y - 1.0

    def f(theta: np.ndarray):
        W, b = theta[:p * t].reshape(p, t), theta[p * t:]
        m = -sgn * (X @ W + b)                                              # loss is log(1 + e^m)
        loss = (w * np.logaddexp(0.0, m)).sum() / n + 0.5 * lam * (W * W).sum()
        g = -sgn * w * expit(m) / n                                         # d loss / d score
        return loss, np.concatenate([(X.T @ g + lam * W).ravel(), g.sum(axis=0)])

    r = minimize(f, np.zeros(p * t + t), jac=True, method="L-BFGS-B", options={"maxiter": 500})
    return r.x[:p * t].reshape(p, t), r.x[p * t:]


def fit_softmax(X: np.ndarray, y: np.ndarray, n_class: int, lam: float) -> Tuple[np.ndarray, np.ndarray]:
    """L2 multinomial logistic regression, classes 0..n_class-1. -> W (p x C), b (C)."""
    n, p = X.shape
    Y = np.eye(n_class)[y]

    def f(theta: np.ndarray):
        W, b = theta[:p * n_class].reshape(p, n_class), theta[p * n_class:]
        ls = log_softmax(X @ W + b, axis=1)
        g = (np.exp(ls) - Y) / n
        loss = -(Y * ls).sum() / n + 0.5 * lam * (W * W).sum() + 0.5 * 1e-4 * (b * b).sum()
        return loss, np.concatenate([(X.T @ g + lam * W).ravel(), g.sum(axis=0) + 1e-4 * b])

    r = minimize(f, np.zeros(p * n_class + n_class), jac=True, method="L-BFGS-B", options={"maxiter": 500})
    return r.x[:p * n_class].reshape(p, n_class), r.x[p * n_class:]


# --------------------------------------------------------------------------------------------- scoring helpers
def auc(score: np.ndarray, truth: np.ndarray) -> Optional[float]:
    """Area under the ROC curve (rank form, ties count half). None if one class is missing."""
    truth = truth.astype(bool)
    n1, n0 = int(truth.sum()), int((~truth).sum())
    if not n1 or not n0:
        return None
    r = rankdata(score)
    return float((r[truth].sum() - n1 * (n1 + 1) / 2) / (n1 * n0))


def threshold_for(score: np.ndarray, truth: np.ndarray, target: float) -> Optional[float]:
    """The lowest threshold whose precision (score >= threshold) is at least target, with at least 3 hits."""
    truth = truth.astype(bool)
    best = None
    for th in np.unique(score)[::-1]:                                       # high to low: recall only grows
        hit = score >= th
        if hit.sum() >= 3 and truth[hit].mean() >= target:
            best = float(th)
    return best


def prec_rec(pred: np.ndarray, truth: np.ndarray) -> Tuple[Optional[float], Optional[float]]:
    pred, truth = pred.astype(bool), truth.astype(bool)
    p = float(truth[pred].mean()) if pred.any() else None
    r = float(pred[truth].mean()) if truth.any() else None
    return p, r


def kfold(n: int, k: int, seed: int) -> List[np.ndarray]:
    idx = np.random.default_rng(seed).permutation(n)
    return [idx[i::k] for i in range(k)]


# --------------------------------------------------------------------------------------------- cross-validation
Key = Tuple[str, float]                     # (feature set, lam)


def oof_binary(X: Dict[str, np.ndarray], Y: np.ndarray, rows: np.ndarray, k: int, seed: int
               ) -> Dict[Key, np.ndarray]:
    """Out-of-fold probabilities over `rows` for every (feature set, lam): {key: len(rows) x T}."""
    out = {(fs, lam): np.zeros((len(rows), Y.shape[1])) for fs in X for lam in LAMBDAS}
    for te in kfold(len(rows), k, seed):
        tr = np.setdiff1d(np.arange(len(rows)), te)
        for fs, x in X.items():
            for lam in LAMBDAS:
                W, b = fit_binary(x[rows[tr]], Y[rows[tr]], lam)
                out[(fs, lam)][te] = expit(x[rows[te]] @ W + b)
    return out


def pick_binary(oof: Dict[Key, np.ndarray], Y: np.ndarray) -> List[Key]:
    """Per column, the key whose out-of-fold AUC is best (ties: the first, i.e. fewer features, weaker lam)."""
    keys = list(oof)
    best = []
    for j in range(Y.shape[1]):
        a = [auc(oof[key][:, j], Y[:, j]) or 0.0 for key in keys]
        best.append(keys[int(np.argmax(a))])
    return best


def nested_binary(X: Dict[str, np.ndarray], Y: np.ndarray) -> np.ndarray:
    """Honest outer-fold probabilities (n x T): each outer fold predicted by models chosen and fitted without it."""
    n = len(Y)
    P = np.zeros(Y.shape)
    for i, te in enumerate(kfold(n, OUTER, SEED)):
        tr = np.setdiff1d(np.arange(n), te)
        choice = pick_binary(oof_binary(X, Y, tr, INNER, SEED + 1 + i), Y[tr])
        for key in set(choice):
            cols = [j for j, c in enumerate(choice) if c == key]
            W, b = fit_binary(X[key[0]][tr], Y[tr][:, cols], key[1])
            P[np.ix_(te, cols)] = expit(X[key[0]][te] @ W + b)
    return P


def oof_softmax(X: Dict[str, np.ndarray], y: np.ndarray, n_class: int, rows: np.ndarray, k: int, seed: int
                ) -> Dict[Key, np.ndarray]:
    out = {(fs, lam): np.zeros((len(rows), n_class)) for fs in X for lam in LAMBDAS}
    for te in kfold(len(rows), k, seed):
        tr = np.setdiff1d(np.arange(len(rows)), te)
        for fs, x in X.items():
            for lam in LAMBDAS:
                W, b = fit_softmax(x[rows[tr]], y[rows[tr]], n_class, lam)
                out[(fs, lam)][te] = np.exp(log_softmax(x[rows[te]] @ W + b, axis=1))
    return out


def pick_softmax(oof: Dict[Key, np.ndarray], y: np.ndarray) -> Key:
    """The key with the best out-of-fold log-likelihood (smoother than accuracy on 150 sounds)."""
    ll = {key: float(np.log(np.clip(P[np.arange(len(y)), y], 1e-9, 1)).mean()) for key, P in oof.items()}
    return max(ll, key=ll.get)


def nested_softmax(X: Dict[str, np.ndarray], y: np.ndarray, n_class: int) -> np.ndarray:
    n = len(y)
    P = np.zeros((n, n_class))
    for i, te in enumerate(kfold(n, OUTER, SEED)):
        tr = np.setdiff1d(np.arange(n), te)
        fs, lam = pick_softmax(oof_softmax(X, y, n_class, tr, INNER, SEED + 1 + i), y[tr])
        W, b = fit_softmax(X[fs][tr], y[tr], n_class, lam)
        P[te] = np.exp(log_softmax(X[fs][te] @ W + b, axis=1))
    return P


# --------------------------------------------------------------------------------------------- the run
def existing_tags(lab: sqlite3.Connection, shas: Sequence[str]) -> Dict[str, Dict[str, Dict[str, float]]]:
    """{sha: {source: {"axis:tag": score}}} for the labelled sounds (name, rules, clap)."""
    want = set(shas)
    out: Dict[str, Dict[str, Dict[str, float]]] = {s: {"name": {}, "rules": {}, "clap": {}} for s in shas}
    for s, ax, t, src, sc in lab.execute("SELECT sha_sound, axis, tag, source, score FROM tag"):
        if s in want and src in out[s]:
            out[s][src][f"{ax}:{t}"] = sc
    return out


def clap_cosine(tk: sqlite3.Connection, model: str, clap_raw: np.ndarray) -> Dict[str, np.ndarray]:
    """Raw cosine of each sound's CLAP audio vector with each tag's text vector (zero-shot without the softmax)."""
    out = {}
    for ax, t, v in tk.execute("SELECT axis, tag, vec FROM clap_text WHERE model = ?", (model,)):
        out[f"{ax}:{t}"] = clap_raw @ np.frombuffer(v, dtype=np.float32)
    return out


def pct(x: Optional[float]) -> str:
    return "-" if x is None else f"{100 * x:.0f} %"


def num(x: Optional[float]) -> str:
    return "-" if x is None else f"{x:.2f}"


def run(lab: sqlite3.Connection, tk: sqlite3.Connection, labels: Dict[str, dict], reports: Path,
        models: Optional[Path], write: bool, log=print) -> str:
    shas, raw, model = load_blocks(lab, tk)
    log(f"probe: {len(shas)} sounds; PCA per block ...")
    pcas = {b: pca_fit(x, K_PCA) for b, x in raw.items()}
    blocks = {b: pca_apply(raw[b], pcas[b]) for b in raw}
    feats = {fs: np.hstack([blocks[b] for b in parts]) for fs, parts in FEATURE_SETS.items()}
    row = {s: i for i, s in enumerate(shas)}
    lab_s = [s for s in sorted(labels) if s in row]
    li = np.array([row[s] for s in lab_s])
    Xl = {fs: x[li] for fs, x in feats.items()}
    have = existing_tags(lab, lab_s)
    cos = clap_cosine(tk, model, raw["clap"][li])

    # ---- tags
    keys = [f"{ax}:{t}" for ax, ts in T.VOCAB.items() if ax != "category" for t in ts]
    truth = np.array([[k in labels[s].get("tags", []) for k in keys] for s in lab_s], dtype=float)
    yes = truth.sum(axis=0)
    learn = [j for j in range(len(keys)) if MIN_YES <= yes[j] <= len(lab_s) - MIN_YES]
    log(f"probe: tags - nested CV on {len(learn)} of {len(keys)} tags ({len(lab_s)} sounds) ...")
    Yl = truth[:, learn]
    P = nested_binary(Xl, Yl)
    diag = oof_binary(Xl, Yl, np.arange(len(lab_s)), OUTER, SEED)          # per feature set, not nested
    final_choice = pick_binary(diag, Yl)                                    # what the final model will use

    L = ["# Patch Lab C1: probes trained on Kris's labels\n",
         f"{len(lab_s)} labelled sounds; {len(shas)} in the corpus. Features: CLAP ({model.split(':')[-1]}), WP3 "
         f"descriptors (notes {', '.join(map(str, NOTES))}), masked bytes; each reduced to {K_PCA} PCA components "
         "(variance kept: " + ", ".join(f"{b} {100 * p['explained']:.0f} %" for b, p in pcas.items()) + ").",
         f"Scores are nested {OUTER}x{INNER}-fold cross-validation: no sound is scored by a model that saw it.\n",
         "## Tags\n",
         "AUC: 0.5 is chance, 1.0 perfect. P / R: precision / recall against Kris. Probe threshold: lowest score with "
         f"probe precision >= {100 * TARGET_PRECISION:.0f} %"
         + "".join(f", {k} {100 * v:.0f} %" for k, v in PRECISION_FOR.items()) + f". Adopted: honest AUC >= {MIN_AUC}, a threshold "
         f"exists, and rules OR probe finds at least {100 * MIN_GAIN:.0f} points more than the rules.\n",
         "| Tag | yes | rules P / R | CLAP zero-shot AUC (softmax / cosine) | probe AUC | probe P / R | "
         "rules OR probe P / R | features | adopted |",
         "|---|---|---|---|---|---|---|---|---|"]
    adopted: Dict[str, dict] = {}
    for j, k in enumerate(keys):
        tr = truth[:, j]
        ruled = np.array([k in have[s]["rules"] or k in have[s]["name"] for s in lab_s])
        rp, rr = prec_rec(ruled, tr)
        zs = np.array([have[s]["clap"].get(k, np.nan) for s in lab_s])
        z_auc = auc(zs, tr) if not np.isnan(zs).any() else None
        c_auc = auc(cos[k], tr) if k in cos else None
        cells = [k, f"{int(yes[j])}", f"{pct(rp)} / {pct(rr)}", f"{num(z_auc)} / {num(c_auc)}"]
        if j in learn:
            jj = learn.index(j)
            a = auc(P[:, jj], tr)
            th = threshold_for(P[:, jj], tr, PRECISION_FOR.get(k, TARGET_PRECISION))
            pp, pr = prec_rec(P[:, jj] >= th, tr) if th is not None else (None, None)
            cp, cr = prec_rec(ruled | (P[:, jj] >= th), tr) if th is not None else (rp, rr)
            fs, lam = final_choice[jj]
            ok = a is not None and a >= MIN_AUC and th is not None and cr is not None and \
                cr - (rr or 0.0) >= MIN_GAIN
            if ok:
                adopted[k] = {"threshold": th, "features": fs, "lam": lam, "auc": round(a, 3),
                              "precision": pp, "recall": pr, "rules_or_probe": [cp, cr]}
            cells += [num(a), f"{pct(pp)} / {pct(pr)}", f"{pct(cp)} / {pct(cr)}", fs, "yes" if ok else "no"]
        else:
            cells += ["-", "-", "-", "-", f"no ({int(yes[j])} yes: too few)"]
        L.append("| " + " | ".join(cells) + " |")

    L += ["", "### Diagnostic: AUC per feature set (best lam; 5-fold, not nested, so a little optimistic)\n",
          "| Tag | " + " | ".join(FEATURE_SETS) + " |", "|---|" + "---|" * len(FEATURE_SETS)]
    for jj, j in enumerate(learn):
        a = [max(auc(diag[(fs, lam)][:, jj], Yl[:, jj]) or 0 for lam in LAMBDAS) for fs in FEATURE_SETS]
        L.append(f"| {keys[j]} | " + " | ".join(f"{x:.2f}" for x in a) + " |")

    # ---- category
    cats = list(T.VOCAB["category"])
    cl = [s for s in lab_s if labels[s].get("category") in cats]
    ci = np.array([lab_s.index(s) for s in cl])
    yc = np.array([cats.index(labels[s]["category"]) for s in cl])
    log(f"probe: category - nested CV on {len(cl)} sounds ...")
    Xc = {fs: x[ci] for fs, x in Xl.items()}
    Pc = nested_softmax(Xc, yc, len(cats))
    unnamed = np.array([not any(k.startswith("category:") for k in have[s]["name"]) for s in cl])

    def topk(Pm: np.ndarray, sel: np.ndarray, k: int) -> str:
        if not sel.any():
            return "-"
        hit = (np.argsort(-Pm[sel], axis=1)[:, :k] == yc[sel][:, None]).any(axis=1)
        return f"{int(hit.sum())} / {int(sel.sum())} ({100 * hit.mean():.0f} %)"

    Zc = np.array([[have[s]["clap"].get(f"category:{c}", 0.0) for c in cats] for s in cl])
    alls = np.ones(len(cl), bool)
    named_right = sum(1 for s in cl if f"category:{labels[s]['category']}" in have[s]["name"])
    L += ["", "## Category\n", f"{len(cl)} sounds with a category ({int(unnamed.sum())} whose name gives none).\n",
          "| Source | top 1, all | top 3, all | top 1, unnamed | top 3, unnamed |", "|---|---|---|---|---|",
          f"| name | {named_right} / {int((~unnamed).sum())} named | - | - | - |",
          f"| CLAP zero-shot | {topk(Zc, alls, 1)} | {topk(Zc, alls, 3)} | {topk(Zc, unnamed, 1)} | "
          f"{topk(Zc, unnamed, 3)} |",
          f"| probe | {topk(Pc, alls, 1)} | {topk(Pc, alls, 3)} | {topk(Pc, unnamed, 1)} | {topk(Pc, unnamed, 3)} |"]
    cdiag = oof_softmax(Xc, yc, len(cats), np.arange(len(cl)), OUTER, SEED)
    cat_choice = pick_softmax(cdiag, yc)
    L.append(f"\nFinal category model: features {cat_choice[0]}, lam {cat_choice[1]}. Use: name first; the probe "
             "where the name gives nothing.")
    counts = np.bincount(yc, minlength=len(cats))
    L.append("Labelled per category: " + ", ".join(f"{c} {n}" for c, n in zip(cats, counts)) + ".")

    reports.mkdir(parents=True, exist_ok=True)
    (reports / "probe.md").write_text("\n".join(L) + "\n", encoding="utf-8")
    (reports / "probe-tags.json").write_text(json.dumps(adopted, indent=1), encoding="utf-8")

    if write:
        log("probe: fitting on all labels, tagging the corpus ...")
        save: Dict[str, np.ndarray] = {}
        for b, p in pcas.items():
            for f in ("mean", "std", "comp"):
                save[f"pca_{b}_{f}"] = p[f]
        rows = []
        for k, info in adopted.items():
            jj = learn.index(keys.index(k))
            W, b = fit_binary(Xl[info["features"]], Yl[:, [jj]], info["lam"])
            save[f"tag_{k}_W"], save[f"tag_{k}_b"] = W[:, 0], b
            sc = expit(feats[info["features"]] @ W[:, 0] + b[0])
            ax, t = k.split(":", 1)
            rows += [(s, ax, t, "probe", float(v)) for s, v in zip(shas, sc)]
        W, b = fit_softmax(Xc[cat_choice[0]], yc, len(cats), cat_choice[1])
        save["cat_W"], save["cat_b"] = W, b
        Pall = np.exp(log_softmax(feats[cat_choice[0]] @ W + b, axis=1))
        rows += [(s, "category", c, "probe", float(Pall[i, ci_])) for i, s in enumerate(shas)
                 for ci_, c in enumerate(cats)]
        meta = {"tags": {k: {"features": v["features"], "threshold": v["threshold"]} for k, v in adopted.items()},
                "category": {"features": cat_choice[0], "classes": cats}, "feature_sets": FEATURE_SETS,
                "clap_model": model, "notes": NOTES, "k_pca": K_PCA}
        save["meta"] = np.array(json.dumps(meta))
        if models:
            models.mkdir(parents=True, exist_ok=True)
            np.savez_compressed(models / "probe.npz", **save)
        lab.execute("CREATE TABLE IF NOT EXISTS tag (sha_sound TEXT, axis TEXT, tag TEXT, source TEXT, score REAL)")
        lab.execute("DELETE FROM tag WHERE source = 'probe'")
        lab.executemany("INSERT INTO tag VALUES (?,?,?,?,?)", rows)
        lab.commit()
        log(f"probe: {len(rows)} probe tag rows written ({len(adopted)} tags + {len(cats)} categories)")
    return "\n".join(L)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    ap.add_argument("--labels", type=Path, default=Path(".lab/g0-labels.json"))
    ap.add_argument("--reports", type=Path, default=Path(".lab/reports"))
    ap.add_argument("--models", type=Path, default=Path(".lab/models"))
    ap.add_argument("--write", action="store_true", help="fit on all labels; write probe.npz and the tag rows")
    args = ap.parse_args()
    labels = json.loads(args.labels.read_text(encoding="utf-8"))
    tk = sqlite3.connect(f"file:{args.takes}?mode=ro", uri=True)
    print(run(sqlite3.connect(args.db), tk, labels, args.reports, args.models, args.write))
    return 0


if __name__ == "__main__":
    sys.exit(main())
