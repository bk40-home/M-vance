# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G1: text search. A description in, the best existing sounds out, to hear and to load.

    ~/venvs/patchlab/bin/python tools/lab/search.py "dark evolving pad with slow chorus"
    ~/venvs/patchlab/bin/python tools/lab/search.py "fat mono bass with glide, no delay" -n 8

The first rung of the generator ladder (proposal section 5, decision 7a): every later rung (G2 search-by-synthesis,
G3 the learned generator) must beat it at Gate 2. Needs the CLAP text encoder, so it runs in the WSL venv
(embed.py has the setup); everything else is light. Run tags.py, embed.py and probe.py --write first.

How a description is used (decisions H1-H5, Kris 2026-12-09, all a):
  H1 reading   words and phrases are matched against tags.VOCAB plus SYNONYMS (longest phrase first). "no" / "without"
               / "dry" before an effect or voice tag asks for it to be absent. Words that match nothing still count:
               the whole text goes to CLAP.
  H2 filters   category, effects and voice are hard filters (their tags are 94-100 % precise). A sound is in a
               category if its name says so, or, when its name gives none, if the category is in the probe's top 3
               (81 % right on unnamed sounds, C1). Timbre, motion and envelope only add to the score.
  H3 ranking   score = cosine(CLAP text, CLAP audio) + TAG_BONUS for each requested soft tag the sound has (from its
               name, the rules, or a probe at or above its adopted threshold). The raw cosine, not G0's softmax:
               C1 showed the softmax hid most of what CLAP knows.
  H4 variety   at most one result per family (WP5): the top N are not N tweaks of one patch.
  H5 output    the list on the console, and under .lab/search/<slug>/ (local: third-party sounds):
                 results.html   a player per result, with its score, the tags it matched, name and file
                 results.syx    the results as one bank (performance form, as review.py writes), slot 1 first
                 audio/         each result at note 60 (WP3's take), as MP3 if ffmpeg is there, else WAV
                 results.json   the query as read, and each result's numbers

The text is embedded the way embed.py embedded the tag prompts: averaged over embed.TEMPLATES, so a query and the
tag vectors live in the same place. --backend stub (a fake encoder) lets test_g1.py run without the model.
"""
from __future__ import annotations

import argparse
import html
import json
import re
import shutil
import sqlite3
import sys
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, List, Optional, Set, Tuple

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import tags as T  # noqa: E402

N_DEFAULT = 8               # results shown (and written to the bank)
TAG_BONUS = 0.05            # added to the cosine per requested soft tag the sound has. CLAP cosines between a text and
                            # these sounds span roughly 0.1; 0.05 lets a matching tag lift a sound past close rivals
                            # without letting tags alone outrank what CLAP hears. To be tuned at Gate 2.
PROBE_TOP_K = 3             # an unnamed sound is "in" a category if the probe ranks it in its top K
HARD_AXES = ("category", "effects", "voice")
NEGATORS = ("no", "without", "non", "not", "dry")

# Extra words and phrases (lower case) -> (axis, tag). The vocabulary's own tag names and tags.NAME_WORDS are added
# by phrase_table(); this holds the rest. Deliberately left out: "slow" alone ("slow chorus" is a chorus rate, not an
# attack), "squelchy" / "acid" (a resonance sound, not a tag we have), "hoover" (a patch type, not a tag).
SYNONYMS: Dict[str, Tuple[str, str]] = {
    **dict.fromkeys(("brilliant", "crisp", "airy", "shiny", "sparkly", "sparkling", "glassy"), ("timbre", "bright")),
    **dict.fromkeys(("dull", "muffled", "murky", "deep", "subby"), ("timbre", "dark")),
    **dict.fromkeys(("analog", "analogue", "soft", "mellow", "smooth", "round"), ("timbre", "warm")),
    **dict.fromkeys(("aggressive", "gritty", "nasty", "rough", "distorted", "edgy", "raspy"), ("timbre", "harsh")),
    **dict.fromkeys(("nasal", "hollow sounding", "square"), ("timbre", "hollow")),
    **dict.fromkeys(("small", "weak", "narrow", "tinny"), ("timbre", "thin")),
    **dict.fromkeys(("big", "huge", "thick", "massive", "phat", "wide", "full"), ("timbre", "fat")),
    **dict.fromkeys(("steady", "stable", "constant", "unchanging"), ("motion", "static")),
    **dict.fromkeys(("moving", "morphing", "changing", "evolves", "animated", "shifting"), ("motion", "evolving")),
    **dict.fromkeys(("wobbly", "wobbling", "wub", "vibrato", "tremolo", "modulated", "lfo"), ("motion", "wobble")),
    **dict.fromkeys(("sweeping", "filter sweep", "swept", "rising filter", "opening filter"), ("motion", "sweep")),
    **dict.fromkeys(("short", "staccato", "snappy", "punchy", "percussive envelope"), ("envelope", "plucky")),
    **dict.fromkeys(("slow attack", "swell", "swelling", "fade in", "fading in", "slow swell"),
                    ("envelope", "slow attack")),
    **dict.fromkeys(("held", "long", "sustaining", "droning", "drone"), ("envelope", "sustained")),
    **dict.fromkeys(("chorused", "ensemble"), ("effects", "chorus")),
    **dict.fromkeys(("flanged", "flanging", "jet"), ("effects", "flanger")),
    **dict.fromkeys(("phased", "phasing"), ("effects", "phaser")),
    **dict.fromkeys(("echo", "echoes", "echoing", "delayed"), ("effects", "delay")),
    **dict.fromkeys(("super saw", "supersaws", "super-saw"), ("voice", "supersaw")),
    **dict.fromkeys(("detuned stack", "stacked"), ("voice", "unison")),
    **dict.fromkeys(("monophonic", "mono synth"), ("voice", "mono")),
    **dict.fromkeys(("portamento", "slide", "sliding", "gliding"), ("voice", "glide")),
    **dict.fromkeys(("pads", "basses", "bassline", "synth bass"), ("category", None)),     # filled by phrase_table
    **dict.fromkeys(("synth lead", "leads"), ("category", "lead")),
    **dict.fromkeys(("piano", "organ", "electric piano", "rhodes"), ("category", "keys")),
    **dict.fromkeys(("choir", "voice pad"), ("category", "vox")),
    **dict.fromkeys(("sequence", "arpeggio", "arpeggiated"), ("category", "arp")),
    **dict.fromkeys(("drum", "percussion"), ("category", "perc")),
}
_CATEGORY_FILL = {"pads": "pad", "basses": "bass", "bassline": "bass", "synth bass": "bass"}


def phrase_table() -> Dict[str, Tuple[str, str]]:
    """Every phrase that means a tag: SYNONYMS, the vocabulary's own words, the name words (lower case)."""
    out: Dict[str, Tuple[str, str]] = {}
    for w, cat in T.NAME_WORDS.items():                     # "LD", "BS", "PAD" ... -> category
        if len(w) > 2:                                      # two-letter codes ("BS", "PD") are name habits, not words
            out[w.lower()] = ("category", cat)
    for ax, ts in T.VOCAB.items():
        for t in ts:
            out[t] = (ax, t)
    for w, (ax, t) in SYNONYMS.items():
        out[w] = (ax, t if t is not None else _CATEGORY_FILL[w])
    out["pluck"] = ("category", "pluck")                    # the noun is the category; "plucky" is the envelope
    out["plucked"] = ("category", "pluck")
    out["hit"] = ("category", "stab")                       # as tags.NAME_WORDS has it
    return out


PHRASES = phrase_table()
_LONGEST = max(len(p.split()) for p in PHRASES)


@dataclass
class Query:
    text: str
    want: Dict[str, Set[str]] = field(default_factory=dict)     # axis -> tags asked for
    avoid: Dict[str, Set[str]] = field(default_factory=dict)    # axis -> tags asked to be absent (hard axes only)
    matched: List[str] = field(default_factory=list)            # the phrases recognised, for the report

    def soft(self) -> List[Tuple[str, str]]:
        return [(ax, t) for ax, ts in self.want.items() if ax not in HARD_AXES for t in sorted(ts)]


def parse(text: str) -> Query:
    """Read a description: longest phrase first, left to right. A negator just before a hard-axis tag means "absent";
    "dry" asks for no effects at all."""
    q = Query(text)
    words = re.findall(r"[a-z]+(?:-[a-z]+)?", text.lower())
    i, neg = 0, False
    while i < len(words):
        hit = None
        for n in range(min(_LONGEST, len(words) - i), 0, -1):
            phrase = " ".join(words[i:i + n])
            if phrase in PHRASES:
                hit = (phrase, n)
                break
        if hit is None:
            w = words[i]
            if w == "dry":                                  # "dry": no effects at all
                q.avoid.setdefault("effects", set()).update(T.VOCAB["effects"])
                q.matched.append("dry")
            neg = w in NEGATORS or (neg and w in ("and", "or", "any"))
            i += 1
            continue
        phrase, n = hit
        ax, t = PHRASES[phrase]
        if neg and ax in HARD_AXES and ax != "category":
            q.avoid.setdefault(ax, set()).add(t)
            q.matched.append(f"no {phrase}")
        else:
            if ax == "category" and q.want.get("category"):
                pass                                        # one category per sound: the first named wins
            else:
                q.want.setdefault(ax, set()).add(t)
                q.matched.append(phrase)
        i += n
        neg = neg and ax in ("effects", "voice")            # "no chorus or delay": the negation carries on
    return q


# --------------------------------------------------------------------------------------------- what each sound has
@dataclass
class Sound:
    sha: str
    name: str
    path: str
    data: bytes
    family: Optional[int]
    tags: Set[Tuple[str, str]]                              # from name, rules, adopted probes (not CLAP, not category)
    name_cat: Optional[str]                                 # the name's category, if any
    probe_cats: List[str]                                   # the probe's top PROBE_TOP_K categories


def load_sounds(lab: sqlite3.Connection, takes: sqlite3.Connection, probe_tags: Dict[str, dict]) -> Dict[str, Sound]:
    """Every searchable sound (not INIT, not broken, not silent at note 60) with what is known about it."""
    silent = {s for (s,) in takes.execute("SELECT sha_sound FROM take WHERE note = 60 AND silent")}
    fam: Dict[str, int] = {}
    if lab.execute("SELECT 1 FROM sqlite_master WHERE name = 'family'").fetchone():
        fam = {s: f for s, f in lab.execute("SELECT sha_sound, family FROM family")}
    out: Dict[str, Sound] = {}
    for s, n, p, d in lab.execute("SELECT s.sha_sound, s.name, f.path, p.data FROM sound s JOIN patch p"
                                  " ON p.id = s.rep_patch_id JOIN file f ON f.id = p.file_id"
                                  " WHERE NOT s.is_init AND NOT s.broken"):
        if s not in silent:
            out[s] = Sound(s, n or "(no name)", p, bytes(d), fam.get(s), set(), None, [])
    cat_p: Dict[str, Dict[str, float]] = {}
    for s, ax, t, src, sc in lab.execute("SELECT sha_sound, axis, tag, source, score FROM tag"
                                         " WHERE source IN ('name', 'rules', 'probe')"):
        x = out.get(s)
        if x is None:
            continue
        if ax == "category":
            if src == "name":
                x.name_cat = t
            elif src == "probe":
                cat_p.setdefault(s, {})[t] = sc
        elif src in ("name", "rules"):
            x.tags.add((ax, t))
        elif src == "probe" and f"{ax}:{t}" in probe_tags and sc >= probe_tags[f"{ax}:{t}"]["threshold"]:
            x.tags.add((ax, t))
    for s, p in cat_p.items():
        out[s].probe_cats = sorted(p, key=lambda c: -p[c])[:PROBE_TOP_K]
    return out


def passes(x: Sound, q: Query) -> bool:
    """The hard filters (H2)."""
    for c in q.want.get("category", ()):
        if not (x.name_cat == c or (x.name_cat is None and c in x.probe_cats)):
            return False
    for ax in HARD_AXES[1:]:
        if any((ax, t) not in x.tags for t in q.want.get(ax, ())):
            return False
        if any((ax, t) in x.tags for t in q.avoid.get(ax, ())):
            return False
    return True


def rank(q: Query, sounds: Dict[str, Sound], cos: Dict[str, float], n: int) -> List[dict]:
    """H3 + H4: score every sound that passes, best first, one per family."""
    soft = q.soft()
    scored = []
    for s, x in sounds.items():
        if s not in cos or not passes(x, q):
            continue
        got = [f"{ax}:{t}" for ax, t in soft if (ax, t) in x.tags]
        scored.append({"sha": s, "score": cos[s] + TAG_BONUS * len(got), "cosine": cos[s], "matched": got})
    scored.sort(key=lambda r: (-r["score"], r["sha"]))
    out, seen = [], set()
    for r in scored:
        f = sounds[r["sha"]].family
        if f is not None and f in seen:
            continue
        if f is not None:
            seen.add(f)
        out.append(r)
        if len(out) == n:
            break
    return out


# --------------------------------------------------------------------------------------------- output
def slug(text: str) -> str:
    return re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")[:60] or "query"


def page(q: Query, res: List[dict], sounds: Dict[str, Sound], ext: Optional[str]) -> str:
    import review as R
    e = html.escape
    asked = ", ".join(q.matched) or "(no tag words: CLAP only)"
    L = ["<!DOCTYPE html><html lang='en'><head><meta charset='utf-8'><meta name='viewport' "
         f"content='width=device-width,initial-scale=1'><title>Patch Lab search: {e(q.text)}</title>"
         f"<style>{R.CSS}</style></head><body>",
         f"<header><h1>{e(q.text)}</h1><p class='note'>Read as: {e(asked)}. {len(res)} results, one per family. "
         "<b>results.syx</b> holds them in this order (slot 1 first).</p></header><main>"]
    for k, r in enumerate(res, 1):
        x = sounds[r["sha"]]
        play = f'<button class="play" data-s="{x.sha}">&#9654;</button>' if ext else ""
        tags = ", ".join(r["matched"]) or "-"
        L.append(f'<div class="card"><h3>{k}. {play}<span class="name">{e(x.name)}</span>'
                 f'<span class="meta">score {r["score"]:.3f} (CLAP {r["cosine"]:.3f}) &middot; tags matched: '
                 f'{e(tags)}</span></h3><div class="meta">{e(Path(x.path).name)} &middot; {e(x.path)}</div></div>')
    L.append("</main>")
    if ext:
        L += [f'<audio id="a-{r["sha"]}" preload="none" src="audio/{r["sha"]}.{ext}"></audio>' for r in res]
        L.append("<script>let playing=null;document.addEventListener('click',ev=>{const b=ev.target.closest("
                 "'button.play');if(!b)return;const a=document.getElementById('a-'+b.dataset.s);if(playing&&playing!"
                 "==a){playing.pause();playing.currentTime=0;}document.querySelectorAll('button.play.on').forEach(x=>"
                 "x.classList.remove('on'));if(a.paused){a.currentTime=0;a.play();b.classList.add('on');playing=a;"
                 "a.onended=()=>b.classList.remove('on');}else{a.pause();playing=null;}});</script>")
    L.append("</body></html>")
    return "\n".join(L)


def write_results(q: Query, res: List[dict], sounds: Dict[str, Sound], d: Path, audio: bool,
                  engine=None) -> dict:
    """H5: page, bank, audio and JSON in folder d. engine: a running MvanceEngine to reuse (the server keeps one);
    None builds one when audio is wanted. Returns what results.json holds (the page in lab.html reads the same)."""
    import jp_corpus as J
    import review as R
    from engine_mvance import load_init_patch
    d.mkdir(parents=True, exist_ok=True)
    init = bytes(load_init_patch())
    playable = [J.playable(sounds[r["sha"]].data, init) for r in res]
    R.write_bank(d / "results.syx", playable)
    ext = None
    if audio and res:
        ext = "mp3" if shutil.which("ffmpeg") else "wav"
        (d / "audio").mkdir(exist_ok=True)
        if engine is None:
            from engine_mvance import MvanceEngine
            engine = MvanceEngine()
        import preview as PV
        asked = next(iter(q.want.get("category", ())), None)
        for r, p in zip(res, playable):
            x = sounds[r["sha"]]                        # the preview phrase by the sound's own category (P2)
            cat = x.name_cat or (x.probe_cats[0] if x.probe_cats else None) or asked
            a = PV.render(engine, p, cat)
            f = d / "audio" / f"{r['sha']}.{ext}"
            if ext == "mp3":
                R.write_mp3(f, a)
            else:
                write_wav(f, a)
    (d / "results.html").write_text(page(q, res, sounds, ext), encoding="utf-8")
    out = {"text": q.text, "read_as": q.matched, "want": {k: sorted(v) for k, v in q.want.items()},
           "avoid": {k: sorted(v) for k, v in q.avoid.items()}, "tag_bonus": TAG_BONUS, "bank": "results.syx",
           "results": [dict(r, name=sounds[r["sha"]].name, file=sounds[r["sha"]].path, patch=p.hex(),
                            audio=f"audio/{r['sha']}.{ext}" if ext else None) for r, p in zip(res, playable)]}
    (d / "results.json").write_text(json.dumps(out, indent=1), encoding="utf-8")
    return out


def write_wav(path: Path, audio: np.ndarray) -> None:
    import wave
    pcm = (np.clip(audio, -1.0, 1.0) * 32767.0).astype("<i2")
    with wave.open(str(path), "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(44100)
        w.writeframes(pcm.tobytes())


def text_cosines(tk: sqlite3.Connection, enc, text: str, model: str) -> Dict[str, float]:
    """Cosine of the query (averaged over embed.TEMPLATES, as the tag prompts were) with every sound embedded by
    `model`."""
    import embed as E
    v = E.unit(E.unit(enc.text([tpl.format(text) for tpl in E.TEMPLATES])).mean(axis=0))
    return {s: float(np.frombuffer(b, dtype=np.float32) @ v)
            for s, b in tk.execute("SELECT sha_sound, vec FROM clap WHERE model = ?", (model,))}


class Searcher:
    """Everything a search needs, loaded once: the databases, what is known about each sound, the CLAP encoder.
    The command line makes one per call; the web server (serve.py) keeps one for the session. Not thread-safe:
    use it from one thread (SQLite connections belong to the thread that opened them)."""

    def __init__(self, db: Path, takes: Path, probe_tags: Path, ckpt: Path, backend: str = "laion") -> None:
        import embed as E
        self.lab = sqlite3.connect(f"file:{db}?mode=ro", uri=True)
        self.tk = sqlite3.connect(f"file:{takes}?mode=ro", uri=True)
        probe = json.loads(probe_tags.read_text(encoding="utf-8")) if probe_tags.exists() else {}
        self.sounds = load_sounds(self.lab, self.tk, probe)
        self.enc = E.make_encoder(backend, ckpt)
        self.model = self.enc.id
        if backend == "stub":                               # the plumbing test: fake text vectors against the real
            self.model = next((m for (m,) in self.tk.execute("SELECT DISTINCT model FROM clap")), self.enc.id)
        self.takes = takes

    def search(self, text: str, n: int = N_DEFAULT) -> Tuple[Query, List[dict]]:
        q = parse(text)
        cos = text_cosines(self.tk, self.enc, text, self.model)
        if not cos:
            raise RuntimeError(f"no CLAP embeddings for {self.model} in {self.takes}; run embed.py first")
        return q, rank(q, self.sounds, cos, n)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("text", help="the description, in quotes")
    ap.add_argument("-n", type=int, default=N_DEFAULT, help="results (default %(default)s)")
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    ap.add_argument("--probe-tags", type=Path, default=Path(".lab/reports/probe-tags.json"))
    ap.add_argument("--out", type=Path, default=Path(".lab/search"))
    ap.add_argument("--ckpt", type=Path, default=Path(".lab/models/music_audioset_epoch_15_esc_90.14.pt"))
    ap.add_argument("--backend", choices=("laion", "stub"), default="laion")
    ap.add_argument("--no-audio", action="store_true", help="skip the renders (no players on the page)")
    args = ap.parse_args()
    s = Searcher(args.db, args.takes, args.probe_tags, args.ckpt, args.backend)
    try:
        q, res = s.search(args.text, args.n)
    except RuntimeError as e:
        sys.exit(f"search: {e}")
    sounds = s.sounds
    print(f"read as: {', '.join(q.matched) or '(no tag words: CLAP only)'}")
    if not res:
        print("no sound passes the filters; try fewer category / effect / voice words")
        return 1
    for k, r in enumerate(res, 1):
        x = sounds[r["sha"]]
        print(f"  {k}. {r['score']:.3f}  {x.name:18}  {', '.join(r['matched']) or '-':30}  {Path(x.path).name}")
    d = args.out / slug(q.text)
    write_results(q, res, sounds, d, not args.no_audio)
    print(f"search: {d / 'results.html'} and {d / 'results.syx'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
