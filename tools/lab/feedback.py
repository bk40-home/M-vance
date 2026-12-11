# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab step 2 (R3a, Kris 10 Dec: "need to train on whats good or bad"): Kris's ratings, kept locally, and what
is learned from them.

  store       .lab/feedback.db, table rating: one row per rated result (run, index), a re-rating replaces it. Each
              row keeps the description, the controls (and the words they came from), the patch, its measured
              attributes (percentiles), its CLAP audio embedding (when known), the rating (+1 / -1) and any nudges.
  nudges      NUDGES: "brighter", "darker", "more movement", ... Each says which attribute Kris wanted more or less of.
              tune_words() moves every word of that description that sets the attribute by NUDGE_STEP that way, and
              saves it as his own word (vocab V2, .lab/words.json): his nudges teach what his words mean.
  preference  Preference: an L2 logistic model of "Kris likes this" from
                - the 8 measured attributes,
                - how far each lands from its slider target (0 where no slider was set),
                - the CLAP audio embedding through a 16-component PCA of the library's (fitted once, no labels).
              It is fitted on every rating; reported with its leave-one-out accuracy against always guessing the
              commoner answer, and used to rerank only when it beats that guess by MIN_LIFT (else "still learning").
              Rerank: score + PREF_W x (2 p - 1), p = the chance Kris likes it.
"""
from __future__ import annotations

import json
import sqlite3
import time
from pathlib import Path
from typing import Dict, List, Optional, Sequence

import numpy as np

ATTRS = ("brightness", "attack", "decay", "sustain", "release", "movement", "wobble", "width")   # (controls.ATTRS)
NUDGES = {"brighter": ("brightness", +1), "darker": ("brightness", -1), "more movement": ("movement", +1),
          "less movement": ("movement", -1), "longer": ("release", +1), "shorter": ("release", -1),
          "wider": ("width", +1), "narrower": ("width", -1), "softer attack": ("attack", +1),
          "harder attack": ("attack", -1)}
NUDGE_STEP = 0.05           # how far one nudge moves a word's target (percentile)
MIN_RATINGS = 12            # the preference model is fitted from this many ratings ...
MIN_EACH = 3                # ... with at least this many of each answer
MIN_LIFT = 0.05             # it reranks only when its leave-one-out accuracy beats the plain guess by this
PREF_W = 0.25               # how much it moves a score (scores are ~0.5..1.2)
LAM = 1.0                   # L2 strength (features standardised; few ratings: keep it simple)
PCA_K = 16

SCHEMA = """CREATE TABLE IF NOT EXISTS rating (
    run TEXT, idx INTEGER, ts TEXT, mode TEXT, text TEXT, controls TEXT, name TEXT, patch TEXT, attrs TEXT,
    clap BLOB, rating INTEGER, nudges TEXT, PRIMARY KEY (run, idx))"""


# --------------------------------------------------------------------------------------------- store
def connect(path: Path) -> sqlite3.Connection:
    path.parent.mkdir(parents=True, exist_ok=True)
    db = sqlite3.connect(path)
    db.execute(SCHEMA)
    return db


def record(db: sqlite3.Connection, run: str, idx: int, result: dict, controls: Optional[dict], mode: str,
           rating: int, nudges: Sequence[str], clap: Optional[np.ndarray]) -> None:
    """Keep (or replace) the rating of result idx of run. rating 0 with no nudges removes it."""
    if rating == 0 and not nudges:
        db.execute("DELETE FROM rating WHERE run = ? AND idx = ?", (run, idx))
    else:
        db.execute("INSERT OR REPLACE INTO rating VALUES (?,?,?,?,?,?,?,?,?,?,?,?)", (
            run, idx, time.strftime("%Y-%m-%d %H:%M:%S"), mode, (controls or {}).get("text", ""),
            json.dumps(controls or {}), result.get("name", ""), result.get("patch", ""),
            json.dumps(result.get("attributes") or {}),
            None if clap is None else np.asarray(clap, dtype=np.float32).tobytes(), int(rating),
            json.dumps([n for n in nudges if n in NUDGES])))
    db.commit()


def ratings(db: sqlite3.Connection) -> List[dict]:
    out = []
    for run, idx, ts, mode, text, ctl, name, patch, attrs, clap, rating, nudges in db.execute(
            "SELECT run, idx, ts, mode, text, controls, name, patch, attrs, clap, rating, nudges FROM rating"):
        out.append({"run": run, "idx": idx, "ts": ts, "mode": mode, "text": text, "controls": json.loads(ctl or "{}"),
                    "name": name, "patch": patch, "attributes": json.loads(attrs or "{}"),
                    "clap": None if clap is None else np.frombuffer(clap, dtype=np.float32),
                    "rating": rating, "nudges": json.loads(nudges or "[]")})
    return out


# --------------------------------------------------------------------------------------------- nudges -> words
def tune_words(user: Dict[str, dict], controls: dict, nudges: Sequence[str]) -> List[str]:
    """Move each word of the description that sets a nudged attribute NUDGE_STEP that way; the word is saved as
    Kris's own (a built-in one is copied first). Returns what changed, for the page ("lush: width 85 -> 90")."""
    changed = []
    for nd in nudges:
        if nd not in NUDGES:
            continue
        a, sign = NUDGES[nd]
        for w in controls.get("words", []):
            sets = w.get("sets") or {}
            phrase = str(w.get("phrase", ""))
            if a not in sets or phrase.startswith("no "):
                continue
            cur = user.get(phrase) or {"category": sets.get("category"),
                                       "sliders": {k: v for k, v in sets.items() if k in ATTRS},
                                       "switches": {k: v for k, v in sets.items()
                                                    if k not in ATTRS and k != "category"}}
            old = float(cur["sliders"].get(a, sets[a]))
            new = round(min(max(old + sign * NUDGE_STEP, 0.0), 1.0), 3)
            if new != old:
                cur["sliders"][a] = new
                user[phrase] = cur
                w["sets"][a] = new                      # (a second nudge in the same call moves on from here)
                changed.append(f"{phrase}: {a} {round(old * 100)} -> {round(new * 100)}")
    return changed


# --------------------------------------------------------------------------------------------- preference
class ClapPCA:
    """The library's CLAP audio embeddings reduced to PCA_K whitened components (no labels: just their spread)."""

    def __init__(self, vecs: np.ndarray, k: int = PCA_K) -> None:
        self.mean = vecs.mean(axis=0)
        _, sv, vt = np.linalg.svd(vecs - self.mean, full_matrices=False)
        self.comp = vt[:k] / (sv[:k, None] / np.sqrt(len(vecs)))

    def __call__(self, v: Optional[np.ndarray]) -> np.ndarray:
        return np.zeros(len(self.comp)) if v is None else (np.asarray(v, dtype=np.float64) - self.mean) @ self.comp.T


def features(attrs: Dict[str, float], targets: Dict[str, Optional[float]], clap: Optional[np.ndarray],
             pca: Optional[ClapPCA]) -> np.ndarray:
    a = np.array([float(attrs.get(k, 0.5)) for k in ATTRS])
    t = np.array([0.0 if targets.get(k) is None else abs(a[i] - float(targets[k])) for i, k in enumerate(ATTRS)])
    c = pca(clap) if pca is not None else np.zeros(0)
    return np.concatenate([a, t, c])


def _fit(X: np.ndarray, y: np.ndarray, lam: float = LAM):
    """L2 logistic regression, standardised features, balanced classes (Newton steps: tiny problems)."""
    mu, sd = X.mean(axis=0), X.std(axis=0) + 1e-6
    Z = np.column_stack([np.ones(len(X)), (X - mu) / sd])
    pos = y.mean()
    wts = np.where(y > 0, 0.5 / max(pos, 1e-6), 0.5 / max(1 - pos, 1e-6))
    w = np.zeros(Z.shape[1])
    reg = np.full(Z.shape[1], lam)
    reg[0] = 0.0                                        # (the intercept is not shrunk)
    for _ in range(25):
        p = 1.0 / (1.0 + np.exp(-Z @ w))
        g = Z.T @ (wts * (p - y)) / len(y) + reg * w / len(y)
        H = (Z * (wts * p * (1 - p))[:, None]).T @ Z / len(y) + np.diag(reg) / len(y)
        step = np.linalg.solve(H + 1e-9 * np.eye(len(w)), g)
        w -= step
        if np.abs(step).max() < 1e-6:
            break
    return mu, sd, w


def _prob(model, X: np.ndarray) -> np.ndarray:
    mu, sd, w = model
    Z = np.column_stack([np.ones(len(X)), (X - mu) / sd])
    return 1.0 / (1.0 + np.exp(-Z @ w))


class Preference:
    """Fitted from the ratings; status() says how far it has got, score() the chance Kris likes a result."""

    def __init__(self, pca: Optional[ClapPCA] = None) -> None:
        self.pca, self.model = pca, None
        self.n, self.likes, self.acc, self.base, self.active = 0, 0, None, None, False

    def fit(self, rows: List[dict]) -> dict:
        rows = [r for r in rows if r["rating"] in (1, -1) and r["attributes"]]
        self.n, self.likes = len(rows), sum(r["rating"] > 0 for r in rows)
        self.model, self.acc, self.base, self.active = None, None, None, False
        if self.n < MIN_RATINGS or min(self.likes, self.n - self.likes) < MIN_EACH:
            return self.status()
        X = np.stack([features(r["attributes"], (r["controls"] or {}).get("sliders") or {}, r["clap"], self.pca)
                      for r in rows])
        y = np.array([1.0 if r["rating"] > 0 else 0.0 for r in rows])
        hits = 0
        for i in range(len(y)):                          # leave-one-out: each rating predicted without itself
            keep = np.arange(len(y)) != i
            if len(set(y[keep])) < 2:
                continue
            hits += int((_prob(_fit(X[keep], y[keep]), X[i:i + 1])[0] >= 0.5) == (y[i] > 0.5))
        self.acc = hits / len(y)
        self.base = max(y.mean(), 1 - y.mean())
        self.model = _fit(X, y)
        self.active = self.acc >= self.base + MIN_LIFT
        return self.status()

    def status(self) -> dict:
        need = max(0, MIN_RATINGS - self.n)
        if self.acc is None:
            msg = (f"{self.n} ratings: learning starts at {MIN_RATINGS} (at least {MIN_EACH} of each)"
                   if need or self.n else "no ratings yet")
        else:
            msg = (f"{self.n} ratings ({self.likes} liked): predicts {100 * self.acc:.0f} % of unseen ratings, "
                   f"guessing gets {100 * self.base:.0f} %" + ("; reranking on" if self.active
                                                               else "; not yet better than guessing, so not used"))
        return {"n": int(self.n), "likes": int(self.likes),                       # (plain types: this goes out as JSON)
                "accuracy": None if self.acc is None else float(self.acc),
                "baseline": None if self.base is None else float(self.base), "active": bool(self.active),
                "message": msg}

    def score(self, attrs: Dict[str, float], targets: Dict[str, Optional[float]],
              clap: Optional[np.ndarray]) -> Optional[float]:
        """The chance Kris likes it, or None while the model is not in use."""
        if not self.active or self.model is None:
            return None
        return float(_prob(self.model, features(attrs, targets, clap, self.pca)[None, :])[0])

    def bonus(self, attrs, targets, clap) -> float:
        p = self.score(attrs, targets, clap)
        return 0.0 if p is None else PREF_W * (2.0 * p - 1.0)
