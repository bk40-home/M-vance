# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G3-1: train the learned generator (g3model.PatchModel) on the G3-0 set (g3data.py).

    ~/venvs/patchlab/bin/python tools/lab/g3train.py                 # about 1-3 h on a laptop CPU; Ctrl+C keeps the best so far
    ~/venvs/patchlab/bin/python tools/lab/g3train.py --epochs 5      # a quick check that it runs

Writes .lab/models/g3.pt (the model with the best test loss with every token hidden - generation from the condition
alone, which is what G3 does; the first run, 9 Dec, kept the best half-hidden one instead: epoch 130, all-hidden 1.707
against 1.694 at epochs 55-65 - plus config and the token table) and .lab/g3/train.md (the
curve and the checks below). Local only, with the rest of .lab (decision 8a: weights trained on third-party banks are
not published). Runs on the CPU (L5a), on every core.

Each step (decision L4a, train on noisy embeddings):
  mask      a random share of each row's tokens is hidden (g3model.mask_ratio of a uniform draw: from a few to all)
  noise     the condition is the sound's own CLAP audio embedding, moved toward a random direction (a random amount,
            up to NOISE_MAX) and made unit length again: a CLAP *text* embedding sits near, not on, the audio
            embeddings of the sounds it describes, so the model learns to read a condition that is only roughly right
  drop      DROP_COND of rows get the NULL condition instead (for classifier-free guidance at sampling)
  loss      cross-entropy on the hidden tokens only

Checks, on the test families (never trained on), each against a baseline the model must beat:
  1 masked tokens, half hidden: cross-entropy (nats per token), with the condition, and with NULL
    - against the histogram baseline (each parameter from its training histogram; g3data's report)
    - with the condition must be lower than with NULL: the model uses what CLAP says
  2 every token hidden (pure generation from the condition): cross-entropy, against the histogram baseline
"""
from __future__ import annotations

import argparse
import json
import math
import os
import sys
import time
from pathlib import Path

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

EPOCHS = 300
BATCH = 128
LR = 3e-4
WEIGHT_DECAY = 0.05
WARMUP = 300                # steps
NOISE_MAX = 1.2             # norm of the random push added to the (unit) condition: cosine to the original down to ~0.6
DROP_COND = 0.1
PATIENCE = 30               # epochs without a better test loss (all tokens hidden) before stopping
EVAL_EVERY = 5              # epochs
SEED = 9122026


def histogram_ce(tok_tr: np.ndarray, tok_te: np.ndarray, sizes) -> float:
    ce = []
    for j, s in enumerate(sizes):
        h = np.bincount(tok_tr[:, j], minlength=s) + 1.0
        h /= h.sum()
        ce.append(-np.log(h[tok_te[:, j]]))
    return float(np.mean(ce))


def noisy(cond, gen):
    import torch
    eps = torch.randn(cond.shape, generator=gen)
    eps = eps / eps.norm(dim=1, keepdim=True)
    amt = torch.rand(cond.shape[0], 1, generator=gen) * NOISE_MAX
    c = cond + amt * eps
    return c / c.norm(dim=1, keepdim=True)


def evaluate(model, tok, cond, ratio: float, use_cond: bool, gen) -> float:
    """Mean cross-entropy on hidden tokens, `ratio` of them hidden (1.0: all)."""
    import torch
    import torch.nn.functional as F
    model.eval()
    tot, n = 0.0, 0
    with torch.no_grad():
        for i in range(0, len(tok), 512):
            t, c = tok[i:i + 512], cond[i:i + 512]
            m = torch.rand(t.shape, generator=gen) < ratio if ratio < 1.0 else torch.ones_like(t, dtype=torch.bool)
            lg = model(t, m, c if use_cond else None)
            ce = F.cross_entropy(lg[m], t[m], reduction="sum")
            tot, n = tot + float(ce), n + int(m.sum())
    return tot / max(n, 1)


def train(ds_path: Path, out: Path, report: Path, epochs: int, log=print) -> dict:
    import torch
    import torch.nn.functional as F
    import g3model as M
    torch.manual_seed(SEED)
    torch.set_num_threads(os.cpu_count() or 1)
    z = np.load(ds_path)
    params = json.loads(str(z["params"]))
    sizes = [p["max"] - p["min"] + 1 for p in params]
    test = z["test"]
    tok = torch.tensor(z["tok"].astype(np.int64))
    cond = torch.tensor(z["cond"])
    tr, te = torch.tensor(~test), torch.tensor(test)
    tok_tr, cond_tr, tok_te, cond_te = tok[tr], cond[tr], tok[te], cond[te]
    base = histogram_ce(z["tok"][~test], z["tok"][test], sizes)
    model = M.PatchModel(sizes, cond_dim=cond.shape[1])
    n_w = sum(p.numel() for p in model.parameters())
    log(f"g3train: {len(tok_tr)} train / {len(tok_te)} test sounds, {len(sizes)} tokens, {n_w / 1e6:.2f} M weights, "
        f"{torch.get_num_threads()} threads; histogram baseline {base:.3f} nats/token")
    opt = torch.optim.AdamW(model.parameters(), lr=LR, weight_decay=WEIGHT_DECAY)
    steps_per = math.ceil(len(tok_tr) / BATCH)
    total = epochs * steps_per
    sched = torch.optim.lr_scheduler.LambdaLR(
        opt, lambda s: min(1.0, (s + 1) / WARMUP) * 0.5 * (1 + math.cos(math.pi * min(s, total) / total)))
    gen = torch.Generator().manual_seed(SEED)
    egen = torch.Generator()
    best, best_ep, curve = float("inf"), 0, []
    t0 = time.time()
    try:
        for ep in range(1, epochs + 1):
            model.train()
            perm = torch.randperm(len(tok_tr), generator=gen)
            run = 0.0
            for i in range(0, len(perm), BATCH):
                idx = perm[i:i + BATCH]
                t, c = tok_tr[idx], noisy(cond_tr[idx], gen)
                r = M.mask_ratio(torch.rand(len(idx), 1, generator=gen))
                m = torch.rand(t.shape, generator=gen) < r
                m[m.sum(dim=1) == 0, 0] = True                            # (at least one hidden token a row)
                drop = torch.rand(len(idx), generator=gen) < DROP_COND
                lg = model(t, m, c, drop)
                loss = F.cross_entropy(lg[m], t[m])
                opt.zero_grad()
                loss.backward()
                torch.nn.utils.clip_grad_norm_(model.parameters(), 1.0)
                opt.step()
                sched.step()
                run += loss.item()
            if ep % EVAL_EVERY == 0 or ep == epochs:
                egen.manual_seed(SEED)
                half_c = evaluate(model, tok_te, cond_te, 0.5, True, egen)
                egen.manual_seed(SEED)
                half_n = evaluate(model, tok_te, cond_te, 0.5, False, egen)
                full_c = evaluate(model, tok_te, cond_te, 1.0, True, egen)
                curve.append({"epoch": ep, "train": run / steps_per, "half_cond": half_c, "half_null": half_n,
                              "full_cond": full_c, "minutes": (time.time() - t0) / 60})
                mark = ""
                if full_c < best:                                  # kept by generation from CLAP alone
                    best, best_ep, mark = full_c, ep, " *"
                    out.parent.mkdir(parents=True, exist_ok=True)
                    torch.save({"state": model.state_dict(), "config": model.config, "params": params,
                                "epoch": ep, "test_half_cond": half_c, "test_full_cond": full_c}, out)
                log(f"  epoch {ep:4d}  train {run / steps_per:.3f}  test: half {half_c:.3f} (null {half_n:.3f}), "
                    f"all hidden {full_c:.3f}  [{(time.time() - t0) / 60:.1f} min]{mark}")
                if ep - best_ep >= PATIENCE:
                    log(f"  no better test loss for {PATIENCE} epochs: stopping")
                    break
    except KeyboardInterrupt:
        log("  stopped by hand: the best model so far is kept")
    last = curve[-1] if curve else {}
    res = {"baseline": base, "best_epoch": best_ep, "best_full_cond": best, "last": last, "weights": n_w,
           "minutes": (time.time() - t0) / 60}
    L = ["# Patch Lab G3-1: training\n",
         f"- {len(tok_tr)} train / {len(tok_te)} test sounds (test: whole families), {len(sizes)} tokens, "
         f"{n_w / 1e6:.2f} M weights, {res['minutes']:.0f} min",
         f"- best: epoch {best_ep}, test cross-entropy with every token generated from the condition **{best:.3f}** "
         "nats/token (the model kept is the best at this: it is what generation does)",
         f"- baseline (each parameter from its training histogram): **{base:.3f}**", "",
         "Checks (from the last evaluation):",
         f"1. half hidden, with the condition {last.get('half_cond', float('nan')):.3f} < baseline {base:.3f}: "
         f"{'PASS' if last.get('half_cond', 9) < base else 'FAIL'}",
         f"2. with the condition {last.get('half_cond', float('nan')):.3f} < with NULL "
         f"{last.get('half_null', float('nan')):.3f} (the model uses CLAP): "
         f"{'PASS' if last.get('half_cond', 9) < last.get('half_null', 0) else 'FAIL'}",
         f"3. all hidden, from the condition alone {last.get('full_cond', float('nan')):.3f} < baseline {base:.3f}: "
         f"{'PASS' if last.get('full_cond', 9) < base else 'FAIL'}", "",
         "| Epoch | Train | Test half (cond) | Test half (NULL) | Test all hidden | Minutes |", "|---|---|---|---|---|---|"]
    L += [f"| {c['epoch']} | {c['train']:.3f} | {c['half_cond']:.3f} | {c['half_null']:.3f} | {c['full_cond']:.3f} | "
          f"{c['minutes']:.1f} |" for c in curve]
    report.parent.mkdir(parents=True, exist_ok=True)
    report.write_text("\n".join(L) + "\n", encoding="utf-8")
    log("\n".join(L[:9]))
    return res


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--lab", type=Path, default=Path(".lab"))
    ap.add_argument("--epochs", type=int, default=EPOCHS)
    a = ap.parse_args()
    import importlib.util
    if importlib.util.find_spec("torch") is None:
        sys.exit("g3train: needs PyTorch - run it with the Patch Lab venv: ~/venvs/patchlab/bin/python")
    ds = a.lab / "g3/dataset.npz"
    if not ds.exists():
        sys.exit(f"g3train: no {ds}; run tools/lab/g3data.py first")
    train(ds, a.lab / "models/g3.pt", a.lab / "g3/train.md", a.epochs)
    return 0


if __name__ == "__main__":
    sys.exit(main())
