# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G2: search by synthesis. Start from the best G1 results and move their bytes until CLAP hears the
description better, staying close to where each started.

    ~/venvs/patchlab/bin/python tools/lab/generate.py "dark evolving pad with slow chorus"
    ~/venvs/patchlab/bin/python tools/lab/generate.py "fat mono bass with glide" --seeds 4 --steps 150

Needs the CLAP model (WSL venv, as embed.py) and the `cma` package (once: ~/venvs/patchlab/bin/pip install cma).
The approach is CTAG's (ICML 2024: text to sound through a synth's parameters, no training), with sound-match's
CMA-ES and the M-vance host engine. Decisions J1-J4, Kris 2026-12-09, all (a):

  J1 objective   maximise  cosine(CLAP text, CLAP audio of the render) + search.TAG_BONUS per requested soft tag the
                 render has (rules on the render's WP3 description; adopted probes that need only CLAP or the bytes)
                 - STAY x the mean distance moved (each byte's move as a fraction of its range). A silent or clipped
                 render scores INVALID. Soft tags are measured only when the description asks for some.
  J2 what moves  continuous, one-byte parameters only, outside the LEVEL and fixed groups: waves, filter type
                 and effect types stay as the start has them, so the description's hard words still hold. A switch
                 byte for a hard tag (effect levels, portamento, mono) that starts at 0 stays 0 (it was not asked
                 for, or was asked to be absent); one the description asks for cannot fall to 0.
  G2b (K1c, Kris 2026-12-09, after G2's first results were "awful": every start had 24-30 parameters nudged,
                 pitch among them, for CLAP gains of 0.03-0.05, inside CLAP's noise):
                 - pitch never moves (PITCH_LOCK)
                 - only the parameters the description's words point to move, at most MAX_KNOBS (WORD_KNOBS; no
                   such words: filter and tone), and each parameter changed costs PER_CHANGE
                 - a result is kept only if it beats its start by MIN_GAIN and its CLAP cosine holds at CHECK_NOTES
                   too; otherwise the start is returned, marked "no better version"
  J3 budget      the top SEEDS G1 results (one per family), STEPS renders each, CMA-ES population POP, start step
                 SIGMA (small: a result should be a version of its start, not a new sound). Repeatable (fixed seed).
  J4 output      each result paired with its start: both rendered, the parameters it changed, a bank laid out start,
                 result, start, result (slot 1 first). A start CMA could not improve is reported as such.

Risk, stated: an optimiser can find renders CLAP scores highly that sound worse. The guards are the small step,
the stay-close penalty, the validity check, and Gate 2's blind listening (G2 ships only if it beats G1).
"""
from __future__ import annotations

import argparse
import json
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Dict, List, Optional, Sequence, Tuple

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import dead as D  # noqa: E402
import search as S  # noqa: E402
import tags as T  # noqa: E402

SEEDS = 4                   # starts (the top G1 results)
STEPS = 150                 # renders per start (each one rendered and heard by CLAP: about 0.18 s on a laptop CPU)
POP = 8                     # CMA-ES population
SIGMA = 0.10                # CMA-ES start step, as a fraction of each parameter's range
STAY = 0.3                  # penalty per unit of mean move (0.1 of every range moved costs 0.03, about one tag bonus)
PER_CHANGE = 0.005          # G2b: penalty per parameter changed at all (so one firm move beats six nudges)
MAX_KNOBS = 6               # G2b: at most this many parameters move, the ones the description's words point to
MIN_GAIN = 0.02             # G2b: a result must beat its start by this much (score, penalties included) ...
CHECK_NOTES = (48, 72)      # ... and its CLAP cosine must not fall at these notes too (a gain at note 60 only is
TOP = 3                     #     noise); the best TOP candidates are checked in turn, the first to pass is kept
INVALID = -1.0              # the score of a silent or clipped render (below any real cosine plus bonus)
CLIP = 0.999                # peak at or above: clipped
SILENT = 1e-5               # peak below: silent (describe.SILENT_PEAK)
NOTE, VEL = 60, 100         # the take, as WP3 and embed.py
NAME_MARK = " G2"           # appended to a result's name (16 characters in all)
# G2b: pitch never moves (G2's results were retuned: OSC2_RANGE 25->31 is six semitones)
PITCH_LOCK = {"OSC2_RANGE", "OSC2_FINE", "OSC_LFO1", "PENV_DEPTH", "PENV_A", "PENV_D"}
# G2b: which parameters each word may move, most telling first. Words with no entry, or no words, move FILTER_TONE.
FILTER_TONE = ("CUTOFF", "TONE_TREBLE", "RESO", "FENV_DEPTH", "TONE_BASS")
WORD_KNOBS: Dict[Tuple[str, str], Tuple[str, ...]] = {
    ("timbre", "bright"): ("CUTOFF", "TONE_TREBLE", "FENV_DEPTH", "RESO"),
    ("timbre", "dark"): ("CUTOFF", "TONE_TREBLE", "FENV_DEPTH", "RESO"),
    ("timbre", "warm"): ("CUTOFF", "TONE_TREBLE", "TONE_BASS", "RESO"),
    ("timbre", "harsh"): ("RESO", "CUTOFF", "TONE_TREBLE", "XMOD"),
    ("timbre", "hollow"): ("OSC1_C1", "OSC2_C1", "CUTOFF"),
    ("timbre", "thin"): ("TONE_BASS", "CUTOFF", "BALANCE"),
    ("timbre", "fat"): ("OSC1_C1", "UNISON_DET", "TONE_BASS", "OSC1_C2", "BALANCE"),
    ("motion", "static"): ("FLT_LFO1", "AMP_LFO1", "FENV_DEPTH"),
    ("motion", "evolving"): ("FENV_A", "FENV_DEPTH", "FENV_D", "LFO1_RATE", "FLT_LFO1"),
    ("motion", "wobble"): ("FLT_LFO1", "LFO1_RATE", "AMP_LFO1", "LFO1_FADE"),
    ("motion", "sweep"): ("FENV_DEPTH", "FENV_A", "FENV_D", "CUTOFF"),
    ("envelope", "plucky"): ("AENV_D", "AENV_S", "FENV_D", "AENV_R"),
    ("envelope", "slow attack"): ("AENV_A", "FENV_A"),
    ("envelope", "sustained"): ("AENV_S", "AENV_D", "AENV_R"),
    ("effects", "chorus"): ("MFX_LEVEL",), ("effects", "flanger"): ("MFX_LEVEL",),
    ("effects", "phaser"): ("MFX_LEVEL",), ("effects", "delay"): ("DLY_LEVEL", "DLY_TIME", "DLY_FBK"),
    ("voice", "supersaw"): ("OSC1_C1", "OSC1_C2"), ("voice", "unison"): ("UNISON_DET",),
}
# hard tags held by one byte: (axis, tag) -> patch offset (tags.byte_tags reads the same bytes)
HARD_BYTE = {("effects", "chorus"): D.MFX_LEVEL, ("effects", "flanger"): D.MFX_LEVEL,
             ("effects", "phaser"): D.MFX_LEVEL, ("effects", "delay"): D.DLY_LEVEL,
             ("voice", "glide"): 69, ("voice", "mono"): 71, ("voice", "unison"): 243}


# --------------------------------------------------------------------------------------------- what CLAP and the tags say
class Judge:
    """Scores renders against one query (J1). Holds the text vector and, only if the query asks for soft tags, what
    measuring them needs (the corpus quantiles for the rules, the adopted probes)."""

    def __init__(self, searcher: "S.Searcher", q: "S.Query", probe_npz: Optional[Path], log: Callable = print):
        import embed as E
        self.E, self.enc, self.q = E, searcher.enc, q
        self.text = E.unit(E.unit(self.enc.text([t.format(q.text) for t in E.TEMPLATES])).mean(axis=0))
        self.soft = q.soft()
        self.quant: Dict[str, float] = {}
        self.probes: Dict[str, tuple] = {}
        if not self.soft:
            return
        row = searcher.lab.execute("SELECT value FROM tag_meta WHERE key = 'quantiles'").fetchone()
        self.quant = json.loads(row[0]) if row else {}
        if probe_npz and probe_npz.exists():
            self._load_probes(probe_npz, log)

    def _load_probes(self, path: Path, log: Callable) -> None:
        """The adopted probes this query asks about, if their features can be had from one render (clap, bytes)."""
        import probe as P
        z = np.load(path)
        meta = json.loads(str(z["meta"]))
        for ax, t in self.soft:
            k = f"{ax}:{t}"
            info = meta["tags"].get(k)
            if not info:
                continue
            blocks = meta["feature_sets"][info["features"]]
            if "wp3" in blocks:                             # needs three notes rendered: too dear inside the loop
                log(f"  ({k}: its probe needs three notes per render, so the rules alone judge it here)")
                continue
            pcas = {b: {f: z[f"pca_{b}_{f}"] for f in ("mean", "std", "comp")} for b in blocks}
            self.probes[k] = (blocks, pcas, z[f"tag_{k}_W"], float(z[f"tag_{k}_b"][0]), info["threshold"], P)

    def score(self, patches: Sequence[bytes], audio: Sequence[np.ndarray]) -> List[Tuple[float, float, List[str]]]:
        """-> (score without the stay penalty, cosine, soft tags matched) per render; INVALID when silent or clipped."""
        out: List[Optional[tuple]] = [None] * len(audio)
        self.last_clap: List[Optional[np.ndarray]] = [None] * len(audio)   # (each render's embedding: step 2 keeps it)
        ok = []
        for i, a in enumerate(audio):
            peak = float(np.max(np.abs(a)))
            if peak < SILENT or peak >= CLIP:
                out[i] = (INVALID, INVALID, [])
            else:
                ok.append(i)
        if ok:
            x = [self.E.to_clap_rate(audio[i]) for i in ok]
            n = max(len(v) for v in x)
            emb = self.E.unit(self.enc.audio(np.stack([np.pad(v, (0, n - len(v))) for v in x])))
            for i, e in zip(ok, emb):
                self.last_clap[i] = e
                cos = float(e @ self.text)
                got = self.tags(patches[i], audio[i], e) if self.soft else []
                out[i] = (cos + S.TAG_BONUS * len(got), cos, got)
        return out                                          # type: ignore[return-value]

    def cosines(self, audio: Sequence[np.ndarray]) -> List[float]:
        """CLAP cosine only (the G2b re-check at other notes); INVALID for a silent or clipped render."""
        out = []
        for a in audio:
            peak = float(np.max(np.abs(a)))
            if peak < SILENT or peak >= CLIP:
                out.append(INVALID)
            else:
                v = self.E.to_clap_rate(a)
                out.append(float(self.E.unit(self.enc.audio(v[None, :]))[0] @ self.text))
        return out

    def tags(self, patch: bytes, audio: np.ndarray, clap: np.ndarray) -> List[str]:
        """The requested soft tags this render has: the rules on its description, or an adopted probe."""
        import describe as W
        desc, vec = W.describe_take(audio, NOTE)
        have = set()
        if vec is not None and self.quant:
            have = {f"{a}:{t}" for a, t in T.sound_tags(desc, T.centroid_of(vec.tobytes()), self.quant, patch)}
        for k, (blocks, pcas, w, b, th, P) in self.probes.items():
            if k in have:
                continue
            raw = {"clap": clap[None, :], "bytes": P.byte_features(patch)[None, :]}
            x = np.hstack([P.pca_apply(raw[bl], pcas[bl]) for bl in blocks])
            if float(1.0 / (1.0 + np.exp(-(x @ w + b)[0]))) >= th:
                have.add(k)
        return [f"{a}:{t}" for a, t in self.soft if f"{a}:{t}" in have]


# --------------------------------------------------------------------------------------------- what may move
@dataclass
class Knob:
    key: str
    offset: int
    lo: int                 # lowest value allowed here (1 for a hard tag's byte the query asks for)
    hi: int


def chosen(q: "S.Query") -> List[str]:
    """G2b: the parameter keys the description's words point to, at most MAX_KNOBS: each word's first choice, then
    each word's second, and so on (so no one word takes every place). No such words: FILTER_TONE."""
    lists = [WORD_KNOBS[(ax, t)] for ax in sorted(q.want) for t in sorted(q.want[ax]) if (ax, t) in WORD_KNOBS]
    out: List[str] = []
    for i in range(max((len(x) for x in lists), default=0)):
        for x in lists:
            if i < len(x) and x[i] not in out and len(out) < MAX_KNOBS:
                out.append(x[i])
    return out or list(FILTER_TONE)


def knobs(params: List[dict], start: bytes, q: "S.Query") -> List[Knob]:
    """J2 + G2b: the bytes CMA may move for this start: the words' parameters (chosen), if continuous, one byte, not
    pitch, not LEVEL / fixed, and not a hard-tag byte that is off. Dead bytes are allowed here: a word may need a
    sibling to come alive (an LFO rate once its depth moves), and an unheard change only costs its penalty."""
    from engine import KIND_CONT, GROUP_FIXED
    want_keys = chosen(q)
    wanted = {HARD_BYTE[(ax, t)] for ax, ts in q.want.items() for t in ts if (ax, t) in HARD_BYTE}
    held = set(HARD_BYTE.values())
    by_key = {p["key"]: p for p in params}
    out = []
    for key in want_keys:
        p = by_key.get(key)
        if p is None:
            continue
        off = p["offset"]
        if p["kind"] != KIND_CONT or p.get("size", 1) != 1 or p["group"] in (GROUP_FIXED, "LEVEL") \
                or key in PITCH_LOCK or off >= len(start):
            continue
        lo = p["min"]
        if off in held:
            if start[off] == 0:
                continue                                    # not asked for (or asked absent): stays off
            if off in wanted:
                lo = max(lo, 1)                             # asked for: cannot be switched off
        if p["max"] > lo:
            out.append(Knob(p["key"], off, lo, p["max"]))
    return out


def to_patch(start: bytes, ks: List[Knob], x: np.ndarray) -> bytes:
    p = bytearray(start)
    for k, v in zip(ks, x):
        p[k.offset] = int(round(k.lo + min(max(float(v), 0.0), 1.0) * (k.hi - k.lo)))
    return bytes(p)


def renamed(patch: bytes) -> bytes:
    """The result's name: the start's, shortened to make room for NAME_MARK."""
    name = patch[:16].decode("ascii", "replace").rstrip()
    new = (name[:16 - len(NAME_MARK)].rstrip() + NAME_MARK).ljust(16)[:16]
    return new.encode("ascii", "replace") + patch[16:]


# --------------------------------------------------------------------------------------------- the search
class Generator:
    """G2 over a Searcher (G1) and a running engine. One thread, like the Searcher."""

    def __init__(self, searcher: "S.Searcher", engine, probe_npz: Optional[Path] = None) -> None:
        self.s, self.e, self.probe_npz = searcher, engine, probe_npz
        self.params = engine.params()
        from engine_mvance import load_init_patch
        self.init = bytes(load_init_patch())

    def render(self, patches: Sequence[bytes], note: int = NOTE) -> List[np.ndarray]:
        import describe as W
        return [self.e.render(p, note, VEL, W.GATE_MS, W.TOTAL_MS) for p in patches]

    def cma_steps(self, cma, start: bytes, ks: List[Knob], x0: np.ndarray, judge: "Judge", steps: int, seed: int):
        """CMA-ES over the knobs (penalties included in what it minimises); yields (xs, patches, scores) per
        generation. One knob: a sweep of its range instead (CMA needs two or more)."""
        if len(ks) == 1:
            k = ks[0]
            vals = np.linspace(0, 1, min(steps, k.hi - k.lo + 1))
            for i in range(0, len(vals), POP):
                xs = [np.array([v]) for v in vals[i:i + POP]]
                ps = [to_patch(start, ks, xx) for xx in xs]
                yield xs, ps, judge.score(ps, self.render(ps))
            return
        es = cma.CMAEvolutionStrategy(x0, SIGMA, {"popsize": POP, "bounds": [0, 1], "seed": seed, "verbose": -9})
        done = 1
        while done < steps and not es.stop():
            xs = es.ask()
            ps = [to_patch(start, ks, xx) for xx in xs]
            sc = judge.score(ps, self.render(ps))
            tot = [INVALID if sv <= INVALID else
                   sv - STAY * float(np.mean(np.abs(np.clip(xx, 0, 1) - x0)))
                   - PER_CHANGE * sum(pp[k.offset] != start[k.offset] for k in ks)
                   for xx, pp, (sv, _, _) in zip(xs, ps, sc)]
            es.tell(xs, [-t for t in tot])                              # CMA minimises
            done += len(ps)
            yield xs, ps, sc

    def confirm(self, start: bytes, s0: float, cands: List[dict], judge: "Judge", log: Callable) -> Optional[dict]:
        """G2b: the first candidate that beats the start by MIN_GAIN (penalties included) and whose CLAP cosine does
        not fall at CHECK_NOTES either; None if none does."""
        cands = [c for c in cands if c["total"] >= s0 + MIN_GAIN]
        if not cands:
            log(f"  no candidate gained {MIN_GAIN} over the start")
            return None
        base = {nt: judge.cosines(self.render([start], nt))[0] for nt in CHECK_NOTES}
        for c in cands:
            got = {nt: judge.cosines(self.render([c["patch"]], nt))[0] for nt in CHECK_NOTES}
            if all(got[nt] >= base[nt] for nt in CHECK_NOTES):
                return c
            log("  a candidate fell at note " + ", ".join(str(nt) for nt in CHECK_NOTES if got[nt] < base[nt])
                + ": not kept")
        return None

    def run(self, text: str, seeds: int = SEEDS, steps: int = STEPS, log: Callable = print,
            progress: Callable[[float], None] = lambda f: None) -> Tuple["S.Query", List[dict]]:
        try:
            import cma
        except ImportError:
            raise RuntimeError("G2 needs the cma package: ~/venvs/patchlab/bin/pip install cma")
        import jp_corpus as J
        q, starts = self.s.search(text, seeds)
        judge = Judge(self.s, q, self.probe_npz, log)
        pairs = []
        for n, r in enumerate(starts):
            x = self.s.sounds[r["sha"]]
            start = J.playable(x.data, self.init)
            ks = knobs(self.params, start, q)
            (s0, c0, g0), = judge.score([start], self.render([start]))
            keep = {"patch": start, "score": s0, "cosine": c0, "matched": g0, "stay": 0.0}
            log(f"start {n + 1}/{len(starts)}: {x.name} - moving {', '.join(k.key for k in ks) or 'nothing'}; "
                f"score {s0:.3f}")
            t0, done = time.time(), 1
            if len(ks) >= 1:
                x0 = np.array([(start[k.offset] - k.lo) / max(k.hi - k.lo, 1) for k in ks]).clip(0, 1)
                found: Dict[bytes, dict] = {}                # distinct patches tried -> their best record
                for xs, ps, sc in self.cma_steps(cma, start, ks, x0, judge, steps, seed=1 + n):
                    for xx, pp, (sv, cv, gv) in zip(xs, ps, sc):
                        if sv <= INVALID or pp == start:
                            continue
                        mv = float(np.mean(np.abs(np.clip(xx, 0, 1) - x0)))
                        nch = sum(pp[k.offset] != start[k.offset] for k in ks)
                        tot = sv - STAY * mv - PER_CHANGE * nch
                        if pp not in found or tot > found[pp]["total"]:
                            found[pp] = {"patch": pp, "score": sv, "cosine": cv, "matched": gv, "stay": mv,
                                         "total": tot}
                    done += len(ps)
                    progress((n + min(done, steps) / steps) / len(starts))
                keep = self.confirm(start, s0, sorted(found.values(), key=lambda f: -f["total"])[:TOP], judge,
                                    log) or keep
                log(f"  {done} renders, {time.time() - t0:.0f} s: "
                    + (f"kept, score {keep['score']:.3f} (start {s0:.3f})" if keep["patch"] != start
                       else "no change passed the checks: the start is kept"))
            best = keep
            changes = [{"key": k.key, "from": start[k.offset], "to": best["patch"][k.offset]}
                       for k in ks if best["patch"][k.offset] != start[k.offset]]
            improved = best["patch"] != start
            pairs.append({
                "start": {"sha": r["sha"], "name": x.name, "file": x.path, "score": s0, "cosine": c0, "matched": g0,
                          "patch": start},
                "result": {"name": renamed(best["patch"])[:16].decode("ascii", "replace").rstrip() if improved
                           else x.name, "score": best["score"], "cosine": best["cosine"], "matched": best["matched"],
                           "stay": best["stay"], "patch": renamed(best["patch"]) if improved else start},
                "improved": improved, "changes": changes, "renders": done})
        progress(1.0)
        return q, pairs


def write_generated(q: "S.Query", pairs: List[dict], d: Path, engine, audio: bool = True) -> dict:
    """J4: bank (start, result, ...), audio for both, results.json. Returns what results.json holds."""
    import review as R
    import shutil
    d.mkdir(parents=True, exist_ok=True)
    R.write_bank(d / "results.syx", [p for x in pairs for p in (x["start"]["patch"], x["result"]["patch"])])
    ext = None
    if audio:
        ext = "mp3" if shutil.which("ffmpeg") else "wav"
        (d / "audio").mkdir(exist_ok=True)
    import preview as PV
    cat = next(iter(q.want.get("category", ())), None)
    out_pairs = []
    for i, x in enumerate(pairs):
        row = {"improved": x["improved"], "changes": x["changes"], "renders": x["renders"]}
        for side in ("start", "result"):
            v = {k: val for k, val in x[side].items() if k != "patch"}
            if ext:
                f = d / "audio" / f"{i + 1}-{side}.{ext}"
                a = PV.render(engine, x[side]["patch"], cat)     # the category's phrase (P2)
                if ext == "mp3":
                    R.write_mp3(f, a)
                else:
                    S.write_wav(f, a)
                v["audio"] = f"audio/{f.name}"
            row[side] = v
        out_pairs.append(row)
    out = {"mode": "generate", "text": q.text, "read_as": q.matched, "want": {k: sorted(v) for k, v in q.want.items()},
           "avoid": {k: sorted(v) for k, v in q.avoid.items()}, "bank": "results.syx",
           "settings": {"seeds": len(pairs), "steps": STEPS, "pop": POP, "sigma": SIGMA, "stay": STAY,
                        "per_change": PER_CHANGE, "max_knobs": MAX_KNOBS, "min_gain": MIN_GAIN,
                        "check_notes": CHECK_NOTES, "tag_bonus": S.TAG_BONUS}, "pairs": out_pairs}
    (d / "results.json").write_text(json.dumps(out, indent=1), encoding="utf-8")
    return out


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("text", help="the description, in quotes")
    ap.add_argument("--seeds", type=int, default=SEEDS)
    ap.add_argument("--steps", type=int, default=STEPS)
    ap.add_argument("--lab", type=Path, default=Path(".lab"))
    ap.add_argument("--out", type=Path, default=Path(".lab/generate"))
    ap.add_argument("--backend", choices=("laion", "stub"), default="laion")
    ap.add_argument("--no-audio", action="store_true")
    a = ap.parse_args()
    from engine_mvance import MvanceEngine
    lab = a.lab
    s = S.Searcher(lab / "lab.db", lab / "takes.db", lab / "reports/probe-tags.json",
                   lab / "models/music_audioset_epoch_15_esc_90.14.pt", a.backend)
    e = MvanceEngine()
    try:
        q, pairs = Generator(s, e, lab / "models/probe.npz").run(a.text, a.seeds, a.steps)
    except RuntimeError as err:
        sys.exit(f"generate: {err}")
    d = a.out / S.slug(a.text)
    write_generated(q, pairs, d, e, not a.no_audio)
    for k, x in enumerate(pairs, 1):
        st, rs = x["start"], x["result"]
        print(f"  {k}. {st['name']:16} {st['score']:.3f} -> {rs['score']:.3f}  "
              f"{len(x['changes'])} changed" + ("" if x["improved"] else " (no better version found)"))
    print(f"generate: {d / 'results.json'} and {d / 'results.syx'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
