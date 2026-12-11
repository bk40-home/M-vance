# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G3: checks for g3data.py, g3model.py and g3train.py on synthetic data (PyTorch needed for 2-4).

    ~/venvs/patchlab/bin/python tools/lab/test_g3.py            # 1-4 (a few minutes on a laptop)
    ~/venvs/patchlab/bin/python tools/lab/test_g3.py .lab       # and 5: the real dataset.npz is well formed

  1 g3data.split: whole families only; about TEST_SHARE of rows; giant families stay in training
  2 the model: logits for out-of-range values are -inf; a masked token's input cannot leak its value
  3 training learns: on a synthetic set whose tokens follow the condition, a short run beats the histogram baseline
    and the condition helps (the three checks g3train reports)
  4 sample: every token in range; pinned tokens kept; with a strong condition, samples follow it
  5 (with .lab) dataset.npz: shapes agree, tokens within each parameter's range, condition unit length, test 5-15 %
"""
from __future__ import annotations

import json
import sys
import tempfile
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import g3data as GD  # noqa: E402

fails = 0


def check(ok: bool, what: str) -> None:
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


# 1 split
rng = np.random.default_rng(0)
fam = np.concatenate([np.repeat(np.arange(300), rng.integers(1, 8, 300)), np.full(400, 999)])   # 999: a giant
t = GD.split(fam, 0.10, 1)
whole = all(len(set(t[fam == f])) == 1 for f in np.unique(fam))
check(whole and 0.08 < t.mean() < 0.14 and not t[fam == 999].any(),
      f"split: whole families, {100 * t.mean():.1f} % test, the giant family in training")

try:
    import torch
except ImportError:
    print("(no PyTorch: checks 2-4 skipped; run with the venv's python)")
    torch = None

if torch is not None:
    import g3model as M
    import g3train as TR
    torch.manual_seed(0)

    # 2 model
    sizes = [4, 2, 128, 7]
    m = M.PatchModel(sizes, cond_dim=8, d=32, layers=2, heads=2, ff=64)
    tok = torch.tensor([[3, 1, 100, 6], [0, 0, 0, 0]])
    lg = m(tok, torch.zeros_like(tok, dtype=torch.bool), torch.randn(2, 8))
    check(torch.isinf(lg[0, 0, 4:]).all() and torch.isinf(lg[0, 1, 2:]).all() and not torch.isinf(lg[0, 2]).any(),
          "model: out-of-range values are -inf")
    mask = torch.ones_like(tok, dtype=torch.bool)
    m.eval()
    a = m(tok, mask, None)
    b = m(torch.zeros_like(tok), mask, None)
    check(torch.allclose(a, b), "model: a hidden token's value does not reach the output")

    # 3 training on a synthetic set: token j = which quarter of (cond . w_j) it falls in, some noise
    N, P, C = 1600, 10, 16
    cond = rng.standard_normal((N, C)).astype(np.float32)
    cond /= np.linalg.norm(cond, axis=1, keepdims=True)
    W = rng.standard_normal((C, P))
    z = cond @ W
    tokv = np.stack([np.digitize(z[:, j], np.quantile(z[:, j], [0.25, 0.5, 0.75])) for j in range(P)], 1)
    flip = rng.random(tokv.shape) < 0.1
    tokv = np.where(flip, rng.integers(0, 4, tokv.shape), tokv).astype(np.uint8)
    famv = np.arange(N) // 4
    with tempfile.TemporaryDirectory() as tmp:
        ds = Path(tmp) / "ds.npz"
        params = [{"key": f"P{j}", "offset": 16 + j, "min": 0, "max": 3, "kind": "cont", "group": "G1", "size": 1}
                  for j in range(P)]
        np.savez(ds, tok=tokv, cond=cond, test=GD.split(famv, 0.1, 2), family=famv, sha=np.arange(N).astype(str),
                 name=np.array([""] * N), params=np.array(json.dumps(params)), meta=np.array("{}"))
        old = (TR.EVAL_EVERY, TR.NOISE_MAX, TR.BATCH, TR.WARMUP)
        TR.EVAL_EVERY, TR.NOISE_MAX, TR.BATCH, TR.WARMUP = 10, 0.3, 64, 50
        res = TR.train(ds, Path(tmp) / "g3.pt", Path(tmp) / "train.md", 40, log=lambda s: None)
        TR.EVAL_EVERY, TR.NOISE_MAX, TR.BATCH, TR.WARMUP = old
        last = res["last"]
        check(last["half_cond"] < res["baseline"] - 0.2, f"train: half hidden {last['half_cond']:.3f} well below "
              f"baseline {res['baseline']:.3f}")
        check(last["half_cond"] < last["half_null"] - 0.1, f"train: the condition helps ({last['half_cond']:.3f} vs "
              f"NULL {last['half_null']:.3f})")
        check(last["full_cond"] < res["baseline"] - 0.2, f"train: all hidden {last['full_cond']:.3f} below baseline")
        ck = torch.load(Path(tmp) / "g3.pt", weights_only=False)
        mm = M.PatchModel(**ck["config"])
        mm.load_state_dict(ck["state"])

        # 4 sample
        g = torch.Generator().manual_seed(0)
        s = M.sample(mm, torch.tensor(cond[0]), 64, generator=g)
        check(bool((s >= 0).all() and (s < 4).all()), "sample: every token in range")
        fixed = torch.full((P,), -1, dtype=torch.long)
        fixed[2], fixed[7] = 3, 0
        s2 = M.sample(mm, torch.tensor(cond[0]), 16, fixed=fixed, generator=g)
        check(bool((s2[:, 2] == 3).all() and (s2[:, 7] == 0).all()), "sample: pinned tokens kept")
        agree = float((s == torch.tensor(tokv[0].astype(np.int64))).float().mean())
        rand = float((M.sample(mm, None, 64, generator=g) == torch.tensor(tokv[0].astype(np.int64))).float().mean())
        check(agree > rand + 0.15, f"sample: follows its condition ({100 * agree:.0f} % of tokens match the sound's "
              f"own, {100 * rand:.0f} % unconditioned)")

# 5 the real dataset
if len(sys.argv) > 1:
    z = np.load(Path(sys.argv[1]) / "g3/dataset.npz")
    params = json.loads(str(z["params"]))
    tok, cond, test = z["tok"], z["cond"], z["test"]
    ok = tok.shape == (len(cond), len(params)) and len(test) == len(tok)
    rng_ok = all(int(tok[:, j].max()) <= p["max"] - p["min"] for j, p in enumerate(params))
    unit = np.allclose(np.linalg.norm(cond, axis=1), 1.0, atol=1e-3)
    check(ok and rng_ok and unit and 0.05 < test.mean() < 0.15,
          f"dataset: {tok.shape[0]} sounds x {tok.shape[1]} tokens, in range, unit conditions, "
          f"{100 * test.mean():.1f} % test")

print("all passed" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
