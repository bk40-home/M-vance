# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab C1: checks for probe.py on synthetic data (no corpus, no CLAP needed).

    python tools/lab/test_probe.py

  1 auc / threshold_for agree with hand-worked cases
  2 a tag that depends on one feature is learned (honest AUC > 0.9); a random tag stays near chance (< 0.75)
  3 nested CV picks the feature set that holds the signal over one that doesn't
  4 the softmax probe recovers three separable categories (top-1 > 80 %)
  5 pca_fit / pca_apply: whitened (unit variance), NaN filled with the column mean
"""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import probe as P  # noqa: E402

fails = 0


def check(ok: bool, what: str) -> None:
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


# 1
check(P.auc(np.array([0.1, 0.4, 0.35, 0.8]), np.array([0, 0, 1, 1])) == 0.75, "auc: 3 of 4 pairs ordered")
check(P.auc(np.array([1.0, 1.0]), np.array([0, 1])) == 0.5, "auc: a tie counts half")
check(P.auc(np.array([1.0, 2.0]), np.array([1, 1])) is None, "auc: one class only -> None")
s = np.array([0.9, 0.8, 0.7, 0.6, 0.5, 0.4])
t = np.array([1, 1, 1, 0, 1, 0])
check(P.threshold_for(s, t, 0.8) == 0.5, "threshold: lowest score keeping precision >= 80 %")
check(P.threshold_for(s, t, 1.01) is None, "threshold: unreachable -> None")

# 2, 3
rng = np.random.default_rng(1)
n = 200
signal = rng.normal(size=(n, 10))
noise = rng.normal(size=(n, 10))
Y = np.stack([(signal[:, 0] + 0.3 * rng.normal(size=n) > 0.5), rng.random(n) < 0.3], axis=1).astype(float)
X = {"noise": noise, "signal": signal}
Pn = P.nested_binary(X, Y)
a_sig, a_rnd = P.auc(Pn[:, 0], Y[:, 0]), P.auc(Pn[:, 1], Y[:, 1])
check(a_sig > 0.9, f"nested: learnable tag, honest AUC {a_sig:.2f} > 0.90")
check(a_rnd < 0.75, f"nested: random tag, honest AUC {a_rnd:.2f} < 0.75")
pick = P.pick_binary(P.oof_binary(X, Y, np.arange(n), 5, 0), Y)
check(pick[0][0] == "signal", f"pick: the learnable tag uses the signal features ({pick[0][0]})")

# 4
centres = rng.normal(scale=3, size=(3, 8))
y = rng.integers(0, 3, size=150)
Xc = centres[y] + rng.normal(size=(150, 8))
Pc = P.nested_softmax({"x": Xc}, y, 3)
acc = float((Pc.argmax(axis=1) == y).mean())
check(acc > 0.8, f"softmax: top-1 {100 * acc:.0f} % > 80 %")

# 5
x = rng.normal(size=(300, 6)) * np.array([1, 2, 3, 4, 5, 6])
x[0, 2] = np.nan
p = P.pca_fit(x, 4)
z = P.pca_apply(x, p)
check(np.allclose(z.std(axis=0), 1.0, atol=0.02), "pca: components whitened")
check(not np.isnan(z).any(), "pca: NaN filled")

print("all passed" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
