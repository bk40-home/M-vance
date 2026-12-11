# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G0 (CLAP part): audio and text embeddings, zero-shot tags, and text search.

Run where the CLAP model can be downloaded and loaded: Kris's WSL (not the Cowork sandbox, which can't reach
Hugging Face and has too little disk and memory). One-off setup, about 2.5 GB in all, in a virtual environment
in the Linux home (Ubuntu 24.04 refuses pip installs into the system Python, PEP 668; a venv on /mnt/c is slow):

    sudo apt install -y python3-venv
    python3 -m venv ~/venvs/patchlab
    ~/venvs/patchlab/bin/pip install torch --index-url https://download.pytorch.org/whl/cpu
    ~/venvs/patchlab/bin/pip install laion-clap cma           # (cma: G2, generate.py)
    mkdir -p .lab/models && wget -P .lab/models \
      https://huggingface.co/lukewys/laion_clap/resolve/main/music_audioset_epoch_15_esc_90.14.pt

(No version pins: laion-clap 1.1.7 handles the newer transformers itself - it drops the checkpoint's
position_ids - and an old transformers has no Python 3.12 wheel for its tokenizers, so it needs Rust to build.
laion-clap brings numpy < 2 and scipy, which the rest of Patch Lab needs too.)

Then, from the repo root:

    ~/venvs/patchlab/bin/python tools/lab/embed.py          # embed every sound, then the clap tags into lab.db
    ~/venvs/patchlab/bin/python tools/lab/embed.py --query "dark evolving pad with slow chorus"   # text search

What it does:
  audio   each sound that is neither INIT nor broken, played as in WP3 (note 60, velocity 100, held 2 s, 2 s of
          release, the M-vance host engine), mono, resampled 44.1 -> 48 kHz (what CLAP was trained on), through
          CLAP's audio encoder: 512 numbers, unit length. Stored in takes.db, table clap(sha_sound, model, vec).
  text    a prompt per tag of tags.VOCAB (PROMPT gives the wording), averaged over TEMPLATES: clap_text table.
  tags    per sound and axis, the softmax of the cosine similarities (x LOGIT_SCALE) over the axis' tags, written
          to lab.db's tag table with source "clap" (the score is that probability). Which probability counts as
          "yes" is decided against Kris's corrected labels (label.py --score), not guessed here.
  query   the text's embedding against every sound's: the nearest N, with name and file.

Resumes: sounds already embedded with this model are skipped. --backend stub uses a fake, deterministic encoder
so test_g0.py can check the plumbing without the model; its results mean nothing.
"""
from __future__ import annotations

import argparse
import hashlib

import sqlite3
import sys
import time
from pathlib import Path
from typing import Dict, List

import numpy as np

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import describe as W  # noqa: E402
import jp_corpus as J  # noqa: E402
import tags as T  # noqa: E402

CKPT_DEFAULT = Path(".lab/models/music_audioset_epoch_15_esc_90.14.pt")   # LAION-CLAP, music + AudioSet
AMODEL = "HTSAT-base"       # the audio encoder that checkpoint was trained with
SR_CLAP = 48000             # Hz: CLAP's input rate
DIM = 512                   # embedding size
LOGIT_SCALE = 100.0         # CLAP's trained temperature (cosine x 100 before the softmax)
NOTE, VEL = 60, 100
BATCH = 16                  # sounds per encoder call
TEMPLATES = ("a {} synthesizer sound", "the sound of a {} synth", "{} synth patch")
PROMPT: Dict[str, str] = {  # how each tag is worded for the text encoder (tags.VOCAB keys)
    "bass": "bass", "lead": "lead", "pad": "pad", "pluck": "plucked", "stab": "chord stab", "strings": "strings",
    "brass": "brass", "keys": "keyboard, piano or organ", "bell": "bell", "arp": "arpeggiated sequence",
    "fx": "sound effect", "perc": "percussive drum", "vox": "vocal choir",
    "slow attack": "slowly swelling", "plucky": "short plucky", "sustained": "sustained",
    "static": "static, unchanging", "evolving": "evolving", "wobble": "wobbling, modulated", "sweep": "filter sweep",
}


# --------------------------------------------------------------------------------------------- backends
class LaionClap:
    """The real encoder (laion_clap). Import and load are done here so the module loads without them."""

    def __init__(self, ckpt: Path, amodel: str = AMODEL) -> None:
        try:
            import laion_clap
        except ImportError as e:
            if e.name != "laion_clap":               # installed, but something it imports failed: say what
                raise
            sys.exit("embed: laion_clap is not installed in this Python. Setup (once), then run with the venv's python:\n"
                     "  sudo apt install -y python3-venv\n"
                     "  python3 -m venv ~/venvs/patchlab\n"
                     "  ~/venvs/patchlab/bin/pip install torch --index-url https://download.pytorch.org/whl/cpu\n"
                     "  ~/venvs/patchlab/bin/pip install laion-clap\n"
                     "  ~/venvs/patchlab/bin/python tools/lab/embed.py")
        if not ckpt.exists():
            sys.exit(f"embed: no checkpoint at {ckpt}. Download it (about 2 GB):\n  mkdir -p {ckpt.parent} && "
                     f"wget -P {ckpt.parent} https://huggingface.co/lukewys/laion_clap/resolve/main/{ckpt.name}")
        self.model = laion_clap.CLAP_Module(enable_fusion=False, amodel=amodel)
        self.model.load_ckpt(str(ckpt), verbose=False)   # (verbose lists every parameter)
        self.id = f"laion-clap:{ckpt.name}"

    def audio(self, batch: np.ndarray) -> np.ndarray:
        """(N, samples) float32 at 48 kHz -> (N, 512). Quantised to 16 bits first, as laion_clap's README does."""
        q = (np.clip(batch, -1.0, 1.0) * 32767.0).astype(np.int16).astype(np.float32) / 32767.0
        return np.asarray(self.model.get_audio_embedding_from_data(x=q, use_tensor=False), dtype=np.float32)

    def text(self, texts: List[str]) -> np.ndarray:
        return np.asarray(self.model.get_text_embedding(texts, use_tensor=False), dtype=np.float32)


class Stub:
    """A fake encoder for the plumbing test: deterministic vectors from the input's hash. Meaningless."""
    id = "stub"

    @staticmethod
    def _vec(seed: bytes) -> np.ndarray:
        rng = np.random.default_rng(int.from_bytes(hashlib.sha1(seed).digest()[:8], "little"))
        return rng.standard_normal(DIM).astype(np.float32)

    def audio(self, batch: np.ndarray) -> np.ndarray:
        return np.stack([self._vec(np.round(x[::997], 3).tobytes()) for x in batch])

    def text(self, texts: List[str]) -> np.ndarray:
        return np.stack([self._vec(t.encode()) for t in texts])


def unit(x: np.ndarray) -> np.ndarray:
    return x / (np.linalg.norm(x, axis=-1, keepdims=True) + 1e-12)


# --------------------------------------------------------------------------------------------- steps
def to_clap_rate(audio: np.ndarray) -> np.ndarray:
    """(frames, 2) at 44.1 kHz -> mono float32 at 48 kHz (polyphase, 160 / 147)."""
    from scipy.signal import resample_poly
    return resample_poly(audio.mean(axis=1), 160, 147).astype(np.float32)


def embed_audio(lab, tk, enc, limit: int = 0, log=print) -> int:
    """Embed every sound not yet embedded with this encoder. Returns how many were done."""
    from engine_mvance import MvanceEngine
    tk.execute("CREATE TABLE IF NOT EXISTS clap (sha_sound TEXT, model TEXT, vec BLOB, PRIMARY KEY (sha_sound, model))")
    have = {s for (s,) in tk.execute("SELECT sha_sound FROM clap WHERE model = ?", (enc.id,))}
    todo = [(s, d) for s, d in lab.execute(
        "SELECT s.sha_sound, p.data FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
        " WHERE NOT s.is_init AND NOT s.broken ORDER BY s.sha_sound") if s not in have]
    if limit:
        todo = todo[:limit]
    if not todo:
        return 0
    e = MvanceEngine()
    init = bytes(e.init_patch())
    t0, done = time.time(), 0
    for i in range(0, len(todo), BATCH):
        part = todo[i:i + BATCH]
        audio = [to_clap_rate(e.render(J.playable(d, init), NOTE, VEL, W.GATE_MS, W.TOTAL_MS)) for _, d in part]
        n = max(len(a) for a in audio)
        batch = np.stack([np.pad(a, (0, n - len(a))) for a in audio])
        vec = unit(enc.audio(batch))
        tk.executemany("INSERT OR REPLACE INTO clap VALUES (?,?,?)",
                       [(s, enc.id, v.astype(np.float32).tobytes()) for (s, _), v in zip(part, vec)])
        tk.commit()
        done += len(part)
        if done % (BATCH * 20) == 0 or done == len(todo):
            el = time.time() - t0
            log(f"  {done}/{len(todo)} sounds, {el:.0f} s, about {el / done * (len(todo) - done):.0f} s left")
    return done


def embed_text(tk, enc) -> Dict[str, Dict[str, np.ndarray]]:
    """{axis: {tag: unit vector}} for tags.VOCAB, each the mean over TEMPLATES; stored in clap_text."""
    tk.execute("CREATE TABLE IF NOT EXISTS clap_text (model TEXT, axis TEXT, tag TEXT, vec BLOB,"
               " PRIMARY KEY (model, axis, tag))")
    out: Dict[str, Dict[str, np.ndarray]] = {}
    for axis, tags in T.VOCAB.items():
        out[axis] = {}
        for t in tags:
            words = PROMPT.get(t, t)
            v = unit(unit(enc.text([tpl.format(words) for tpl in TEMPLATES])).mean(axis=0))
            out[axis][t] = v
            tk.execute("INSERT OR REPLACE INTO clap_text VALUES (?,?,?,?)", (enc.id, axis, t, v.tobytes()))
    tk.commit()
    return out


def write_tags(lab, tk, enc, text: Dict[str, Dict[str, np.ndarray]]) -> int:
    """Per sound and axis, softmax(cos x LOGIT_SCALE) over the axis' tags -> tag rows with source "clap"."""
    lab.execute("CREATE TABLE IF NOT EXISTS tag (sha_sound TEXT, axis TEXT, tag TEXT, source TEXT, score REAL)")
    lab.execute("DELETE FROM tag WHERE source = 'clap'")
    rows = []
    for s, v in tk.execute("SELECT sha_sound, vec FROM clap WHERE model = ?", (enc.id,)):
        a = np.frombuffer(v, dtype=np.float32)
        for axis, tv in text.items():
            names = list(tv)
            z = LOGIT_SCALE * np.array([float(a @ tv[t]) for t in names])
            p = np.exp(z - z.max())
            p /= p.sum()
            rows += [(s, axis, t, "clap", round(float(pi), 4)) for t, pi in zip(names, p)]
    lab.executemany("INSERT INTO tag VALUES (?,?,?,?,?)", rows)
    lab.commit()
    return len(rows)


def query(lab, tk, enc, text: str, n: int = 10) -> List[tuple]:
    """The n sounds nearest a text: (cosine, name, best copy's file)."""
    q = unit(enc.text([text]))[0]
    names = {s: (nm, p) for s, nm, p in lab.execute(
        "SELECT s.sha_sound, s.name, f.path FROM sound s JOIN patch p ON p.id = s.rep_patch_id"
        " JOIN file f ON f.id = p.file_id")}
    sims = [(float(np.frombuffer(v, dtype=np.float32) @ q), s) for s, v in
            tk.execute("SELECT sha_sound, vec FROM clap WHERE model = ?", (enc.id,))]
    sims.sort(reverse=True)
    return [(c, names[s][0], names[s][1], s) for c, s in sims[:n]]


def make_encoder(backend: str, ckpt: Path):
    return Stub() if backend == "stub" else LaionClap(ckpt)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--db", type=Path, default=Path(".lab/lab.db"))
    ap.add_argument("--takes", type=Path, default=Path(".lab/takes.db"))
    ap.add_argument("--ckpt", type=Path, default=CKPT_DEFAULT)
    ap.add_argument("--backend", choices=("laion", "stub"), default="laion")
    ap.add_argument("--limit", type=int, default=0, help="embed at most this many new sounds this run (0: all)")
    ap.add_argument("--query", help="text search instead of embedding")
    ap.add_argument("-n", type=int, default=10, help="results for --query")
    args = ap.parse_args()
    lab, tk = sqlite3.connect(args.db), sqlite3.connect(args.takes)
    enc = make_encoder(args.backend, args.ckpt)
    if args.query:
        for c, name, path, s in query(lab, tk, enc, args.query, args.n):
            print(f"  {c:.3f}  {name or '(no name)':18}  {Path(path).name}  {s}")
        return 0
    done = embed_audio(lab, tk, enc, args.limit)
    text = embed_text(tk, enc)
    n = write_tags(lab, tk, enc, text)
    total = tk.execute("SELECT COUNT(*) FROM clap WHERE model = ?", (enc.id,)).fetchone()[0]
    print(f"embed: {done} sounds embedded this run, {total} in all ({enc.id}); {n} clap tag rows written")
    return 0


if __name__ == "__main__":
    sys.exit(main())
