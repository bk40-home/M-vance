# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G3: the learned generator's model and its sampler (PyTorch). Training is g3train.py.

The model reads a patch as a row of parameter tokens (g3data.py: about 72, one per one-byte parameter), some of
them masked, plus one condition vector (a CLAP embedding), and predicts every masked token. That one skill gives all
of the proposal's uses (section 5, G3):
  generate      mask every token, condition on the CLAP text embedding of a description
  vary          mask a group of an existing patch (e.g. filter and envelopes) and resample it
  lock          pin some tokens, fill the rest
Masked-parameter modelling with a random mask ratio (MaskGIT, Chang et al. 2022), sampled by iterative unmasking.

  tokens  each position has its own value range (size_p = max - min + 1, at most 128); the embedding table holds
          every (position, value) pair plus one MASK per position, so the same value means different things at
          different positions without a per-position network
  cond    a Linear from the 512 CLAP numbers to one extra token in front; a learned NULL vector replaces it for
          unconditional prediction (classifier-free guidance at sampling, Ho and Salimans 2022)
  output  one Linear to MAX_V logits; values outside a position's range are set to -inf, so a sample is always a
          legal value
Size (L5a, "about 2 M, CPU"): d 192, 4 layers, 4 heads, feed-forward 576: 3.4 M weights with 72 tokens, 1.8 M of
them the token table (72 positions x 129 values x 192). A training step (batch 128) took 1.1 s on a 2-core cloud
machine; d 256 / 6 layers took 2.5 s for little expected gain on 5,300 sounds.
"""
from __future__ import annotations

import math
from typing import List, Optional

import torch
import torch.nn as nn
import torch.nn.functional as F

MAX_V = 128                 # the widest parameter range (7-bit bytes)


class PatchModel(nn.Module):
    def __init__(self, sizes: List[int], cond_dim: int = 512, d: int = 192, layers: int = 4, heads: int = 4,
                 ff: int = 576, dropout: float = 0.1) -> None:
        super().__init__()
        self.sizes = list(sizes)
        self.P = len(sizes)
        self.config = dict(sizes=self.sizes, cond_dim=cond_dim, d=d, layers=layers, heads=heads, ff=ff,
                           dropout=dropout)
        offs = [0]
        for s in sizes:
            offs.append(offs[-1] + s + 1)                   # values 0..s-1, then this position's MASK
        self.register_buffer("offset", torch.tensor(offs[:-1], dtype=torch.long), persistent=False)
        self.register_buffer("size", torch.tensor(sizes, dtype=torch.long), persistent=False)
        self.register_buffer("valid", torch.arange(MAX_V)[None, :] < torch.tensor(sizes)[:, None], persistent=False)
        self.tok = nn.Embedding(offs[-1], d)
        self.pos = nn.Parameter(torch.zeros(self.P + 1, d))
        self.cond = nn.Linear(cond_dim, d)
        self.null = nn.Parameter(torch.zeros(d))
        layer = nn.TransformerEncoderLayer(d, heads, ff, dropout, batch_first=True, norm_first=True,
                                           activation="gelu")
        self.enc = nn.TransformerEncoder(layer, layers, enable_nested_tensor=False)
        self.norm = nn.LayerNorm(d)
        self.head = nn.Linear(d, MAX_V)
        nn.init.normal_(self.pos, std=0.02)
        nn.init.normal_(self.null, std=0.02)

    def forward(self, tok: torch.Tensor, mask: torch.Tensor, cond: Optional[torch.Tensor],
                drop: Optional[torch.Tensor] = None) -> torch.Tensor:
        """tok (B, P) long values; mask (B, P) bool, True = hidden; cond (B, cond_dim) or None (all NULL);
        drop (B,) bool: these rows use NULL instead of their cond. -> logits (B, P, MAX_V), illegal values -inf."""
        B = tok.shape[0]
        ids = torch.where(mask, self.offset + self.size, self.offset + tok.clamp(min=0))
        x = self.tok(ids)
        if cond is None:
            c = self.null.expand(B, -1)
        else:
            c = self.cond(cond)
            if drop is not None:
                c = torch.where(drop[:, None], self.null.expand(B, -1), c)
        h = torch.cat([c[:, None, :], x], dim=1) + self.pos
        h = self.norm(self.enc(h))[:, 1:]
        logits = self.head(h)
        return logits.masked_fill(~self.valid, float("-inf"))


def mask_ratio(u: torch.Tensor) -> torch.Tensor:
    """MaskGIT's cosine schedule: u in [0, 1) -> the share of tokens hidden (more often many than few)."""
    return torch.cos(u * math.pi / 2)


@torch.no_grad()
def sample(model: PatchModel, cond: Optional[torch.Tensor], n: int, steps: int = 8, guidance: float = 2.0,
           temperature: float = 1.0, fixed: Optional[torch.Tensor] = None, generator: Optional[torch.Generator] = None,
           allow: Optional[torch.Tensor] = None, avoid: Optional[torch.Tensor] = None) -> torch.Tensor:
    """n patches as token rows (n, P), by iterative unmasking: at each of `steps` steps, sample every hidden token,
    keep the most confident share (cosine schedule), hide the rest again.
    cond (cond_dim,) or None; guidance: classifier-free guidance weight (0 = unconditional only, 1 = conditional
    only, above 1 = pushed further toward the condition); fixed (P,) or (n, P) long with -1 where free: pinned
    tokens (lock / vary; (n, P): each row its own pins - F2 Variations hides a different share of the source in each
    candidate); allow (P, MAX_V) bool: the values each position may take (switches: "mono on", "no delay"), on top of
    each position's own range. A position with nothing allowed keeps its own range.
    avoid (n, P) long, -1 where none: a value each row's position must not take (F2 Variations: a hidden setting
    must come back different from the source's, or the model, sure of the original, mostly puts it back). Ignored
    where it would leave nothing legal."""
    model.eval()
    P = model.P
    legal = model.valid if allow is None else model.valid & allow
    legal = torch.where(legal.any(dim=1, keepdim=True), legal, model.valid)
    if avoid is not None:                                   # (n, P, MAX_V): per row from here on
        ban = F.one_hot(avoid.clamp(min=0), MAX_V).bool() & (avoid >= 0)[..., None]
        per_row = legal[None] & ~ban
        legal = torch.where(per_row.any(dim=-1, keepdim=True), per_row, legal[None].expand_as(per_row))
    tok = torch.zeros(n, P, dtype=torch.long)
    hidden = torch.ones(n, P, dtype=torch.bool)
    if fixed is not None:
        fx = fixed if fixed.dim() == 2 else fixed[None, :].expand(n, -1)
        pin = fx >= 0
        tok = torch.where(pin, fx, tok)
        hidden = ~pin
    c = None if cond is None else cond[None, :].expand(n, -1)
    free0 = hidden.sum(dim=1).clamp(min=1)
    for k in range(steps):
        lc = model(tok, hidden, c)
        if c is None or guidance == 1.0:
            logits = lc
        else:
            ln = model(tok, hidden, None)
            logits = ln + guidance * (lc - ln)
        logits = logits.masked_fill(~legal, float("-inf")) / max(temperature, 1e-4)
        prob = F.softmax(logits, dim=-1)
        draw = torch.multinomial(prob.view(-1, MAX_V), 1, generator=generator).view(n, P)
        conf = torch.gather(prob, -1, draw[..., None])[..., 0]
        conf = torch.where(hidden, conf, torch.full_like(conf, float("inf")))      # (fixed / kept: never re-hidden)
        keep_hidden = (free0.float() * mask_ratio(torch.tensor((k + 1) / steps))).floor().long()
        tok = torch.where(hidden, draw, tok)
        if k == steps - 1:
            break
        order = conf.argsort(dim=1)                                                 # least confident first
        rank = torch.empty_like(order)
        rank.scatter_(1, order, torch.arange(P).expand(n, -1))
        hidden = rank < keep_hidden[:, None]
    return tok
