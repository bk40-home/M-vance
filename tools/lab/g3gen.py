# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G3-2: create new patches from a description with the learned generator (g3model, trained by
g3train.py), then keep the best by ear (CLAP) - the proposal's generation loop (section 5).

    ~/venvs/patchlab/bin/python tools/lab/g3gen.py "dark evolving pad with slow chorus" [-n 8]

  1 sample    CANDIDATES token rows from the model, conditioned on the CLAP text embedding of the description
              (averaged over embed.TEMPLATES, as everywhere else), classifier-free guidance GUIDANCE; temperatures
              spread over TEMPERATURES for variety
  2 build     each row onto the INIT patch (the name and the two-byte morph / velocity offsets stay INIT's, at rest)
  3 filter    hard words from the description: an effect or voice tag asked for must be there, one asked absent must
              not (tags.byte_tags, the same bytes search.py filters on); a copy is dropped: fewer than MIN_DIFFER
              live parameters away from its nearest corpus patch (and from every candidate already kept)
  4 judge     render at note 60 (silent or clipped: dropped), score as G2 does: CLAP cosine + TAG_BONUS per requested
              soft tag the render has (generate.Judge)
  5 keep      the best n by score, each with its nearest corpus patch named (so "new" can be heard against it)

Output as search.py's (results.json, results.syx, audio/), mode "create", each result with "nearest": {name, file,
differ}. About 15 s for 64 candidates on a laptop CPU (render + CLAP). G2b polishing of the kept results is not done
here (it can be run on them later): first hear what the model makes on its own.
"""
from __future__ import annotations

import argparse
import json
import shutil
import sys
import time
from pathlib import Path
from typing import Callable, List, Optional, Tuple

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import controls as C  # noqa: E402
import search as S  # noqa: E402
import tags as T  # noqa: E402

CANDIDATES = 64
GUIDANCE = 2.0              # classifier-free guidance (1 = plain conditional; higher follows the description harder)
TEMPERATURES = (0.8, 1.0)   # half the candidates at each: steadier and freer
STEPS = 8                   # unmasking steps
MIN_DIFFER = 6              # live parameters a result must differ by from any corpus patch (and from each other)
ATTR_W, CLAP_W = 1.0, 0.5   # refresh (R6a): the score is mostly how close the measured attributes land to the sliders;
                            # CLAP's cosine to the text (spread ~0.1) is a lighter second opinion. No slider set: CLAP.
NOTE, VEL = 60, 100
INIT_NEAR = 12             # P3: a result fewer than this many live settings from INIT ...
INIT_PENALTY = 0.10        # ... loses this much score (the model drifts toward the ~900 near-INIT library sounds)

# F2 Variations (13 Dec 2026): new patches made from one patch (a favourite, or any result) - the "open versions"
VARY_AMOUNTS = (0.15, 0.25, 0.4, 0.6)   # share of the source's free live settings the model rewrites (the page's choice)
VARY_JITTER = 0.25         # each candidate rewrites amount x (1 +- this): a spread of near and far versions
VARY_CLAP_W, VARY_ATTR_W = 0.6, 0.4     # rank: how like the source it sounds (as Similar ranks, controls.similar_library)
# structure kept as the source has it (the waves, filter type and slope, sync, ring, voice mode): a variation of a
# mono sync lead stays a mono sync lead. X-MOD (22) is a depth: off stays off, on stays on (any depth).
VARY_KEEP = (C.OSC1_WAVE, C.OSC2_WAVE, C.FLT_TYPE, C.FLT_SLOPE, 34, 21, 71)


# --------------------------------------------------------------------------------------------- tokens <-> bytes
def to_patch(tok: np.ndarray, params: List[dict], init: bytes, name: str) -> bytes:
    """A token row onto a base patch (INIT for Create; the source for Variations, so the bytes the model does not
    cover - morph / velocity offsets, JP-8080 extras - stay the source's), named."""
    p = bytearray(init)
    for v, q in zip(tok, params):
        p[q["offset"]] = int(v) + q["min"]
    nm = name.upper().encode("ascii", "replace")[:16].ljust(16)
    p[:16] = nm
    return bytes(p)


def patch_name(text: str) -> str:
    """A 16-character name from the description's first words, e.g. "DARK EVOLVING PA"."""
    words = [w for w in "".join(c if c.isalnum() or c == " " else " " for c in text).split()
             if w.lower() not in ("a", "an", "the", "with", "and", "of")]
    return " ".join(words)[:16] or "G3"


def live_mask(tok: np.ndarray, params: List[dict], init: bytes) -> np.ndarray:
    """Which tokens are heard in this patch (dead.mask on the built patch): only those count as differences."""
    import dead as D
    p = to_patch(tok, params, init, "")
    dead = D.dead_bytes(p)[0]
    return np.array([q["offset"] not in dead for q in params])


def nearest(tok: np.ndarray, corpus: np.ndarray, live: np.ndarray) -> Tuple[int, int]:
    """(row, differing live tokens) of the corpus patch closest to tok."""
    d = ((corpus != tok[None, :]) & live[None, :]).sum(axis=1)
    i = int(np.argmin(d))
    return i, int(d[i])


def passes_hard(patch: bytes, q: "S.Query") -> bool:
    have = set(T.byte_tags(patch))
    for ax in ("effects", "voice"):
        if any((ax, t) not in have for t in q.want.get(ax, ())):
            return False
        if any((ax, t) in have for t in q.avoid.get(ax, ())):
            return False
    return True


# --------------------------------------------------------------------------------------------- the loop
class Creator:
    """G3-2 over a Searcher (its CLAP encoder and database) and a running engine; loads the model once."""

    def __init__(self, searcher: "S.Searcher", engine, model_path: Path, dataset: Path,
                 probe_npz: Optional[Path] = None) -> None:
        import torch
        import g3model as M
        from engine_mvance import load_init_patch
        ck = torch.load(model_path, map_location="cpu", weights_only=False)
        self.M, self.torch = M, torch
        self.model = M.PatchModel(**ck["config"])
        self.model.load_state_dict(ck["state"])
        self.model.eval()
        self.params = ck["params"]
        z = np.load(dataset)
        self.corpus = z["tok"].astype(np.int64)
        self.corpus_name, self.corpus_sha = z["name"], z["sha"]
        self.s, self.e, self.probe_npz = searcher, engine, probe_npz
        self.init = bytes(load_init_patch())
        self.epoch = ck.get("epoch")
        self.attrs = C.Attributes(searcher.tk)
        self.pref = None                                   # a feedback.Preference, set by the server (step 2)
        import g3data as GD
        self.init_tok = GD.tokens(self.init, self.params).astype(np.int64)   # (INIT as tokens, for P3's penalty)

    def allow_mask(self, c: "C.Controls"):
        """The switches as the sampler's `allow` (P x MAX_V); None when no switch is set."""
        lim = C.allowed(c, self.params)
        if not lim:
            return None
        torch = self.torch
        a = torch.ones(len(self.params), self.M.MAX_V, dtype=torch.bool)
        for j, q in enumerate(self.params):
            if q["offset"] in lim:
                a[j] = False
                for v in lim[q["offset"]]:
                    if 0 <= v - q["min"] < self.M.MAX_V:
                        a[j, v - q["min"]] = True
        return a

    def run(self, c: "C.Controls", n: int = 8, log: Callable = print,
            progress: Callable[[float], None] = lambda f: None, seed: Optional[int] = None
            ) -> Tuple["S.Query", List[dict]]:
        """P3: a new random seed each run (pass one to repeat a run; the seed used is in self.last_seed)."""
        import describe as W
        import generate as G
        torch = self.torch
        q = c.query()
        q.text = c.text or (c.category or "synthesizer") + " sound"     # CLAP needs some text
        judge = G.Judge(self.s, q, self.probe_npz, log)
        cond = torch.tensor(judge.text, dtype=torch.float32)
        allow = self.allow_mask(c)
        self.last_seed = int(seed) if seed is not None else int(np.random.SeedSequence().entropy % (2 ** 31))
        g = torch.Generator().manual_seed(self.last_seed)
        t0 = time.time()
        rows = []
        per = CANDIDATES // len(TEMPERATURES)
        for temp in TEMPERATURES:
            rows.append(self.M.sample(self.model, cond, per, steps=STEPS, guidance=GUIDANCE, temperature=temp,
                                      generator=g, allow=allow).numpy())
        toks = np.concatenate(rows)
        name = patch_name(q.text)
        sliders = c.set_sliders()
        log(f"{len(toks)} candidates sampled ({time.time() - t0:.1f} s)"
            + (f" with {sum(v is not None for v in c.switches.values())} switches set" if allow is not None else "")
            + "; checking and rendering ...")
        kept_toks: List[np.ndarray] = []
        cands, drop = [], {"switches": 0, "copy": 0, "duplicate": 0, "silent or clipped": 0}
        patches, metas = [], []
        for tk in toks:
            p = to_patch(tk, self.params, self.init, name)
            if not C.satisfies(p, c):                      # (cannot happen while the switches are pinned; checked)
                drop["switches"] += 1
                continue
            live = live_mask(tk, self.params, self.init)
            i, dif = nearest(tk, self.corpus, live)
            if dif < MIN_DIFFER:
                drop["copy"] += 1
                continue
            if any(((tk != k) & live).sum() < MIN_DIFFER for k in kept_toks):
                drop["duplicate"] += 1
                continue
            kept_toks.append(tk)
            patches.append(p)
            d_init = int(((tk != self.init_tok) & live).sum())
            metas.append({"nearest": {"name": str(self.corpus_name[i]), "sha": str(self.corpus_sha[i]),
                                      "differ": dif}, "from_init": d_init})
        for k in range(0, len(patches), 8):
            batch = patches[k:k + 8]
            audio = [self.e.render(p, NOTE, VEL, W.GATE_MS, W.TOTAL_MS) for p in batch]
            scored = judge.score(batch, audio)
            for p, a, m, emb, (sc, cos, got) in zip(batch, audio, metas[k:k + 8], judge.last_clap, scored):
                if sc <= G.INVALID:
                    drop["silent or clipped"] += 1
                    continue
                desc, _ = W.describe_take(a, NOTE)
                pct = self.attrs.of_desc(desc)
                mt = C.match(pct, c)
                score = cos if mt is None else ATTR_W * mt + CLAP_W * cos
                if m["from_init"] < INIT_NEAR:             # P3: near-INIT results rank lower
                    score -= INIT_PENALTY
                attrs = {a_: round(float(v), 3) for a_, v in zip(C.ATTRS, pct)}
                if self.pref is not None:                  # step 2: what Kris's ratings have taught (when it helps)
                    score += self.pref.bonus(attrs, c.sliders, emb)
                cands.append({"patch": p, "score": score, "cosine": cos, "match": mt, "matched": got,
                              "attributes": attrs, "clap": [round(float(x), 5) for x in emb], **m})
            progress(min(1.0, (k + 8) / max(len(patches), 1)))
        cands.sort(key=lambda c: -c["score"])
        seen_near, varied = set(), []                     # P3: at most one result per nearest library patch
        for c_ in cands:
            if c_["nearest"]["sha"] in seen_near:
                continue
            seen_near.add(c_["nearest"]["sha"])
            varied.append(c_)
        cands = varied
        dropped = ", ".join(f"{v} {k}" for k, v in drop.items() if v) or "none"
        log(f"{len(cands)} playable new patches (dropped: {dropped})"
            + (f"; best score {cands[0]['score']:.3f}" if cands else "")
            + (f"; sliders {', '.join(f'{k} {v:.2f}' for k, v in sliders.items())}" if sliders else ""))
        out = cands[:n]
        for k, c in enumerate(out, 1):                     # distinct names in the bank: "... 1", "... 2"
            nm = (name[:13].rstrip() + f" {k}").ljust(16)[:16].upper()
            c["patch"] = nm.encode("ascii", "replace") + c["patch"][16:]
            c["name"] = nm.rstrip()
        return q, out

    # ----------------------------------------------------------------------------------------- F2 Variations
    def vary(self, src: bytes, src_name: str, c: "C.Controls", n: int = 8, amount: float = 0.25,
             log: Callable = print, progress: Callable[[float], None] = lambda f: None,
             seed: Optional[int] = None) -> Tuple["S.Query", List[dict], dict]:
        """New patches made from `src` (248 playable bytes): each candidate hides about `amount` of the source's live
        settings (structure kept: VARY_KEEP) and the model fills them back in, conditioned on how the source sounds
        (its CLAP audio embedding: the model was trained on exactly that). The controls' switches still pin, and
        set sliders move the target ("like this, but brighter").
        Kept: at least MIN_DIFFER live settings away from the source, from every library patch and from each other
        (the "open version" rule: never a copy). Ranked by VARY_CLAP_W x CLAP cosine to the source + VARY_ATTR_W x
        attribute closeness to the target (+ the taste model's bonus).
        Returns (query, results, source: {"name", "attributes", "clap", "patch"})."""
        import describe as W
        import generate as G
        import g3data as GD
        torch = self.torch
        q = c.query()
        q.text = c.text or f"like {src_name}"
        judge = G.Judge(self.s, q, self.probe_npz, log)
        self.last_seed = int(seed) if seed is not None else int(np.random.SeedSequence().entropy % (2 ** 31))
        rng = np.random.default_rng(self.last_seed)
        g = torch.Generator().manual_seed(self.last_seed)
        # the source: how it sounds and measures (the ranking's reference and the model's condition)
        a0 = self.e.render(src, NOTE, VEL, W.GATE_MS, W.TOTAL_MS)
        sc0 = judge.score([src], [a0])[0]
        if sc0[0] <= G.INVALID:
            raise ValueError(f"{src_name} is silent or clips at note {NOTE}: nothing to vary from")
        src_emb = judge.last_clap[0]
        src_pct = self.attrs.of_desc(W.describe_take(a0, NOTE)[0])
        target = src_pct.copy()                            # the source's measurements, moved by any set slider
        for j, a_ in enumerate(C.ATTRS):
            if c.sliders.get(a_) is not None:
                target[j] = c.sliders[a_]
        # which settings may change: the source's live ones, minus the structure
        stok = GD.tokens(src, self.params).astype(np.int64)
        live = live_mask(stok, self.params, src)
        keep_off = {q_["offset"] for q_ in self.params if q_["offset"] in VARY_KEEP}
        free = np.array([j for j, q_ in enumerate(self.params) if live[j] and q_["offset"] not in keep_off])
        if len(free) <= MIN_DIFFER:
            raise ValueError(f"{src_name} has only {len(free)} settings that can change: too simple to vary")
        allow = self.allow_mask(c)
        xm = next((j for j, q_ in enumerate(self.params) if q_["offset"] == C.XMOD), None)
        if xm is not None:                                 # X-MOD: off stays off, on stays on
            if allow is None:
                allow = torch.ones(len(self.params), self.M.MAX_V, dtype=torch.bool)
            on = torch.arange(self.M.MAX_V) + self.params[xm]["min"] > 0
            allow[xm] &= on if stok[xm] + self.params[xm]["min"] > 0 else ~on
        k0 = amount * len(free)
        fixed = np.repeat(stok[None, :], CANDIDATES, axis=0)
        for row in fixed:                                  # each candidate hides its own share of the free settings
            k = int(np.clip(round(k0 * rng.uniform(1 - VARY_JITTER, 1 + VARY_JITTER)), MIN_DIFFER + 1, len(free)))
            row[rng.choice(free, size=k, replace=False)] = -1
        avoid = np.where(fixed < 0, stok[None, :], -1)    # a hidden setting comes back changed (g3model.sample)
        cond = torch.tensor(src_emb, dtype=torch.float32)
        t0 = time.time()
        per = CANDIDATES // len(TEMPERATURES)
        rows = []
        for i, temp in enumerate(TEMPERATURES):
            rows.append(self.M.sample(self.model, cond, per, steps=STEPS, guidance=GUIDANCE, temperature=temp,
                                      fixed=torch.tensor(fixed[i * per:(i + 1) * per]), generator=g,
                                      allow=allow, avoid=torch.tensor(avoid[i * per:(i + 1) * per])).numpy())
        toks = np.concatenate(rows)
        log(f"{src_name}: {len(free)} settings free to change, about {round(k0)} rewritten per candidate; "
            f"{len(toks)} candidates sampled ({time.time() - t0:.1f} s); checking and rendering ...")
        drop = {"switches": 0, "too close to the source": 0, "copy of a library patch": 0, "duplicate": 0,
                "silent or clipped": 0}
        kept_toks: List[np.ndarray] = []
        patches, metas = [], []
        for tk in toks:
            p = to_patch(tk, self.params, src, src_name)
            if not C.satisfies(p, c):
                drop["switches"] += 1
                continue
            lv = live_mask(tk, self.params, src)
            d_src = int(((tk != stok) & lv).sum())
            if d_src < MIN_DIFFER:
                drop["too close to the source"] += 1
                continue
            i, dif = nearest(tk, self.corpus, lv)
            if dif < MIN_DIFFER:
                drop["copy of a library patch"] += 1
                continue
            if any(((tk != k_) & lv).sum() < MIN_DIFFER for k_ in kept_toks):
                drop["duplicate"] += 1
                continue
            kept_toks.append(tk)
            patches.append(p)
            metas.append({"source_differ": d_src,
                          "nearest": {"name": str(self.corpus_name[i]), "sha": str(self.corpus_sha[i]), "differ": dif}})
        cands = []
        for k in range(0, len(patches), 8):
            batch = patches[k:k + 8]
            audio = [self.e.render(p, NOTE, VEL, W.GATE_MS, W.TOTAL_MS) for p in batch]
            scored = judge.score(batch, audio)
            for p, a, m, emb, (sc, _cos_text, got) in zip(batch, audio, metas[k:k + 8], judge.last_clap, scored):
                if sc <= G.INVALID:
                    drop["silent or clipped"] += 1
                    continue
                pct = self.attrs.of_desc(W.describe_take(a, NOTE)[0])
                cos = float(np.dot(emb, src_emb))
                close = 1.0 - float(np.mean(np.abs(pct - target)))
                score = VARY_CLAP_W * cos + VARY_ATTR_W * close
                attrs = {a_: round(float(v), 3) for a_, v in zip(C.ATTRS, pct)}
                if self.pref is not None:
                    score += self.pref.bonus(attrs, c.sliders, emb)
                cands.append({"patch": p, "score": score, "cosine": cos, "match": close, "matched": got,
                              "attributes": attrs, "clap": [round(float(x), 5) for x in emb], **m})
            progress(min(1.0, (k + 8) / max(len(patches), 1)))
        cands.sort(key=lambda r: -r["score"])
        dropped = ", ".join(f"{v} {k}" for k, v in drop.items() if v) or "none"
        log(f"{len(cands)} playable variations (dropped: {dropped})"
            + (f"; best {cands[0]['score']:.3f} (CLAP {cands[0]['cosine']:.3f})" if cands else ""))
        out = cands[:n]
        stem = src_name.strip()[:12].rstrip().upper() or "VARIATION"
        for k, r in enumerate(out, 1):                     # "LD SUPERSAW ~1": the source's name, marked as a version
            nm = f"{stem} ~{k}"[:16].ljust(16)
            r["patch"] = nm.encode("ascii", "replace") + r["patch"][16:]
            r["name"] = nm.rstrip()
        source = {"name": src_name, "patch": src, "attributes": {a_: round(float(v), 3) for a_, v in zip(C.ATTRS, src_pct)},
                  "clap": [round(float(x), 5) for x in src_emb]}
        return q, out, source


def write_created(q: "S.Query", res: List[dict], d: Path, engine, audio: bool = True, epoch=None,
                  controls: Optional["C.Controls"] = None, seed: Optional[int] = None, mode: str = "create",
                  source: Optional[dict] = None, amount: Optional[float] = None,
                  preview_cat: Optional[str] = None) -> dict:
    """results.syx (the results, slot 1 first), audio/, results.json (mode "create", or "vary" with the source:
    its own audio is rendered too, audio/source.*, to hear the versions against; it is not in the bank).
    preview_cat: the category whose phrase the previews play when the controls name none (Variations: the source's)."""
    import review as R
    d.mkdir(parents=True, exist_ok=True)
    R.write_bank(d / "results.syx", [c["patch"] for c in res])
    ext = ("mp3" if shutil.which("ffmpeg") else "wav") if audio and res else None
    if ext:
        (d / "audio").mkdir(exist_ok=True)
    import preview as PV
    cat = (controls.category if controls else None) or next(iter(q.want.get("category", ())), None) or preview_cat
    rows = []
    for k, c in enumerate(res, 1):
        row = {key: v for key, v in c.items() if key != "patch"}
        row["patch"] = c["patch"].hex()                    # (step 2: a rating keeps the patch itself)
        if ext:
            f = d / "audio" / f"{k}.{ext}"
            a = PV.render(engine, c["patch"], cat)          # the category's phrase (P2)
            if ext == "mp3":
                R.write_mp3(f, a)
            else:
                S.write_wav(f, a)
            row["audio"] = f"audio/{f.name}"
        rows.append(row)
    src_row = None
    if source is not None:
        src_row = {k: v for k, v in source.items() if k != "patch"}
        src_row["patch"] = source["patch"].hex()
        if ext:
            f = d / "audio" / f"source.{ext}"
            a = PV.render(engine, source["patch"], cat)
            if ext == "mp3":
                R.write_mp3(f, a)
            else:
                S.write_wav(f, a)
            src_row["audio"] = f"audio/{f.name}"
    out = {"mode": mode, "text": q.text, "read_as": q.matched, "want": {k: sorted(v) for k, v in q.want.items()},
           "avoid": {k: sorted(v) for k, v in q.avoid.items()}, "bank": "results.syx",
           "settings": {"candidates": CANDIDATES, "guidance": GUIDANCE, "temperatures": TEMPERATURES,
                        "min_differ": MIN_DIFFER, "model_epoch": epoch, "attr_w": ATTR_W, "clap_w": CLAP_W,
                        "init_near": INIT_NEAR, "init_penalty": INIT_PENALTY, "seed": seed},
           "controls": controls.to_json() if controls else None, "results": rows}
    if src_row is not None:
        out["source"] = src_row
        out["settings"].update({"amount": amount, "vary_keep": list(VARY_KEEP), "vary_clap_w": VARY_CLAP_W,
                                "vary_attr_w": VARY_ATTR_W})
    (d / "results.json").write_text(json.dumps(out, indent=1), encoding="utf-8")
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("text")
    ap.add_argument("-n", type=int, default=8)
    ap.add_argument("--lab", type=Path, default=Path(".lab"))
    ap.add_argument("--out", type=Path, default=Path(".lab/create"))
    ap.add_argument("--no-audio", action="store_true")
    a = ap.parse_args()
    from engine_mvance import MvanceEngine
    lab = a.lab
    s = S.Searcher(lab / "lab.db", lab / "takes.db", lab / "reports/probe-tags.json",
                   lab / "models/music_audioset_epoch_15_esc_90.14.pt")
    e = MvanceEngine()
    c = Creator(s, e, lab / "models/g3.pt", lab / "g3/dataset.npz", lab / "models/probe.npz")
    ctl = C.from_text(a.text)
    q, res = c.run(ctl, a.n)
    d = a.out / S.slug(a.text)
    write_created(q, res, d, e, not a.no_audio, c.epoch, ctl, c.last_seed)
    for k, r in enumerate(res, 1):
        print(f"  {k}. {r['score']:.3f}  {r['name']:16}  nearest: {r['nearest']['name']} "
              f"({r['nearest']['differ']} settings differ)")
    print(f"g3gen: {d / 'results.json'} and {d / 'results.syx'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
