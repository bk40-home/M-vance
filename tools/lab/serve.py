#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab in the browser: a small web server on this computer for the text search (G1) and search by synthesis
(G2) and new patches from the learned generator (G3). Type a description, press Search, Generate or Create, listen, download the bank or open it in the bank editor.

    ~/venvs/patchlab/bin/python tools/lab/serve.py [--port 8766] [--no-open] [--backend stub]
    (or double-click tools/lab/start-lab.bat on Windows: it starts this in WSL)

It opens http://localhost:8766 (Windows' own browser when run in WSL). Only this computer can reach it (127.0.0.1).
Runs go one at a time, in order; each is kept in .lab/runs/<run id>/ (results.json, results.syx, audio/), so the page
lists earlier runs too. At start-up, in the background, the server loads the sound database and CLAP and builds the
engine (about 20 s; the page shows it), so the first search is as quick as the rest: a second or two. A G2 run takes
about 2 minutes (4 starts x 150 renders) and reports its progress.

The page uses the fm1-kit look (docs/sim/theme.css and theme.js, the same themes as the simulator, the bank editor
and the library; the choice is shared through the browser's storage for this address).

The page (lab.html) talks to this server only through the JSON interface below. That interface is the seam for the
end goal, a page that runs without this server (the small model through ONNX in the browser, after Gate 2): the page
stays, and only its `api` object changes.

    POST /api/parse        {"text": "..."} -> controls (controls.Controls: category, sliders, switches, read_as)
    GET  /api/health       -> {"state": loading|ready|error, "log": [...], "error", "modes": {mode: [n choices]}}
    POST /api/run          {"mode": "search" | "generate" | "create" | "similar" | "vary", "text": "...", "n": 8,
                            "controls": {...}, "ref": {"run", "index"} (similar, vary: the result to start from)
                            or {"fav": sha} (vary: a favourite), "amount": 0.15 | 0.25 | 0.4 | 0.6 (vary)}
                           -> {"id": run id}  (controls: as /api/parse returns, edited; missing: read from the text;
                           search and create use them, generate (G2) reads the text)
                           (search: n results; generate: n starts; create: n new patches - only when the G3
                           model loaded, which /api/health's modes shows)
    GET  /api/status/<id>  -> {"id", "mode", "text", "n", "state": queued|running|done|error, "progress": 0..1,
                               "log": [...], "result": results.json (search.write_results / generate.write_generated),
                               "error"}
    POST /api/rate         {"run", "index", "rating": 1 | -1 | 0, "nudges": [...]} -> {"words_tuned", "taste"}
                           (step 2: kept in .lab/feedback.db; nudges tune the description's words; the taste model
                           is refitted)
    GET  /api/rated/<id>   {index: {"rating", "nudges"}} for a run
    GET  /api/taste        the taste model's status (how many ratings, how well it predicts unseen ones)
    GET  /api/words        {"mine": Kris's own words (V2, .lab/words.json), "built_in": how many}
    POST /api/words        {"word", "controls"}: save the controls as a word;  POST /api/words/delete {"word"}
    GET  /api/runs         -> [{"id", "mode", "text", "state", "count"}], newest first
    GET  /bank             the Bank Builder page (bank.html): a 64-slot user bank from the favourites (bank.py)
    GET  /api/banks        [{"id", "name", "created", "empty", "all_new"}]
    GET  /api/bank/<id>    the bank (bank.summary: slots, candidates without bytes) + its unfinished jobs
    POST /api/bank/new     {"name"} -> {"id", "job"}: a new bank, then a fill of every slot
    POST /api/bank/<id>/edit   {"slot", "keep": i | null, "lock", "name", "group"} (a new group re-sources the slot)
    POST /api/bank/<id>/redo | source | vary  {"slot" (, "amount")} -> {"job"}: new breeds | a new favourite | two
                                Variations of the slot's chosen candidate
    POST /api/bank/<id>/fill   {"all": false} -> {"job"}: empty unlocked slots (all: every unlocked slot)
    POST /api/bank/<id>/swap   {"a", "b"};  POST /api/bank/<id>/export -> {"urls", "all_new", "picks"}
    GET  /banks/<id>/audio/<f>.mp3 | /banks/<id>/export/<f>.syx|mid
    GET  /api/favourites   {"banks": [{"name", "file", "added", "sounds": [{"sha", "name"}]}]} (F1, favourites.py)
    POST /api/favourites/add     {"name", "filename", "data": base64 of the .syx / .mid}: add (or replace) a bank
    POST /api/favourites/delete  {"name"}
    (controls.favourites = true: Search and Similar take only the favourite sounds. Variations (F2, mode "vary",
    once the G3 model loads): new patches from one patch, about `amount` of its settings rewritten by the model,
    structure kept, never a copy (g3gen.Creator.vary))
    GET  /files/<id>/<results.syx | audio/<name>.mp3|wav>
    GET  /sim/<path>       the built web pages (docs/sim/): theme.css / theme.js for this page, and the bank editor
                           (sim/bank/editor.html?load=...) with its simulator, so a result bank can be played in the
                           browser or sent to the FM-1 (WebMIDI needs a secure context; localhost is one)

Python standard library, plus what search.py needs. Read-only on lab.db and takes.db.
"""
from __future__ import annotations

import argparse
import json
import queue
import re
import shutil
import subprocess
import sys
import threading
import time
import traceback
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse

import numpy as np

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "match"))
import search as S  # noqa: E402
import generate as G  # noqa: E402
import g3gen  # noqa: E402
import controls as C  # noqa: E402
import feedback as F  # noqa: E402
import favourites as FV  # noqa: E402
import base64  # noqa: E402
import vocab as V  # noqa: E402  (torch is imported only when a G3 model is there to load)
import bank as B  # noqa: E402  (the Bank Builder, 13 Dec)

LAB = ROOT / ".lab"
RUNS = LAB / "runs"                                     # one folder per run (git-ignored with the rest of .lab)
MODES = {"search": (4, 8, 16), "generate": (2, 4, 8), "similar": (4, 8, 16)}   # mode -> the n it takes (results / starts / new patches)
CREATE_N = (4, 8, 16)                                   # "create" (G3) joins MODES once its model loads
MAX_TEXT = 300                                          # characters: the longest description taken
CTYPES = {".mid": "audio/midi", ".json": "application/json", ".syx": "application/octet-stream", ".mp3": "audio/mpeg", ".wav": "audio/wav",
          ".html": "text/html; charset=utf-8", ".js": "text/javascript; charset=utf-8",
          ".css": "text/css; charset=utf-8", ".wasm": "application/wasm"}
SIM = ROOT / "docs/sim"                                 # the built pages (theme, bank editor, simulator)

JOBS: dict = {}                                         # run id -> job dict (this session's runs)
HEALTH = {"state": "loading", "log": [], "error": None}  # the start-up load, for the page
FEEDBACK = LAB / "feedback.db"                          # step 2: Kris's ratings (local)
WORDS = LAB / "words.json"                              # V2: Kris's own words (local)
FAVS = LAB / "favourites.json"                          # F1: Kris's favourite banks (local: not ours to publish)
FAV_LOCK = threading.Lock()                             # (adds / deletes from the HTTP threads)
PREF = F.Preference()                                   # what the ratings have taught (refitted on each rating)
CLAP_OF: dict = {}                                      # sha -> the library sound's CLAP embedding (warm_up)
PREF_LOCK = threading.Lock()                            # (the HTTP threads refit, the job thread ranks)
WORK: "queue.Queue[str]" = queue.Queue()
BANKS = LAB / "banks"                                   # Bank Builder: one folder per bank (bank.json, audio/, export/)
BANK_MEM: dict = {}                                     # bank id -> the bank (the page's edits and the job share it)
BANK_LOCK = threading.Lock()                            # (edits come from the HTTP threads, fills from the job thread)
BUILDER: dict = {}                                      # the job thread's Builder, rebuilt when favourites change
LOCK = threading.Lock()


def run_id(text: str) -> str:
    """A folder-safe id: the time, then the description's first words."""
    return time.strftime("%Y%m%d-%H%M%S-") + S.slug(text)[:40]


def view(j: dict) -> dict:
    return {k: j.get(k) for k in ("id", "mode", "text", "n", "state", "progress", "error", "result")} | \
        {"log": j["log"][-50:]}


def warm_up(backend: str):
    """Load what every run needs, once, as the server starts: (Searcher, engine, Generator), or None on failure
    (HEALTH then says why; runs are refused). BaseException: the CLAP loader exits with its setup steps when the
    model is missing, and that must reach the page, not end the thread."""
    log = HEALTH["log"].append
    try:
        log("loading the sound database and CLAP (about 20 s) ...")
        searcher = S.Searcher(LAB / "lab.db", LAB / "takes.db", LAB / "reports/probe-tags.json",
                              LAB / "models/music_audioset_epoch_15_esc_90.14.pt", backend)
        attrs = C.Attributes(searcher.tk)
        for sha, v in searcher.tk.execute("SELECT sha_sound, vec FROM clap WHERE model = ?", (searcher.model,)):
            CLAP_OF[sha] = np.frombuffer(v, dtype=np.float32)
        if CLAP_OF:                                     # step 2's taste model: the library's CLAP spread, then
            PREF.pca = F.ClapPCA(np.stack(list(CLAP_OF.values())))   # whatever has been rated so far
        with PREF_LOCK:
            PREF.fit(F.ratings(F.connect(FEEDBACK)))
        log("taste: " + PREF.status()["message"])
        log(f"{len(searcher.sounds)} sounds, {len(attrs.sha)} with measured attributes; building the engine ...")
        from engine_mvance import MvanceEngine
        engine = MvanceEngine()
        import importlib.util
        if importlib.util.find_spec("cma") is None:
            log("G2 needs the cma package: ~/venvs/patchlab/bin/pip install cma (search works without it)")
        creator = None
        if (LAB / "models/g3.pt").exists() and (LAB / "g3/dataset.npz").exists() \
                and importlib.util.find_spec("torch") is not None:
            creator = g3gen.Creator(searcher, engine, LAB / "models/g3.pt", LAB / "g3/dataset.npz",
                                    LAB / "models/probe.npz")
            creator.pref = PREF
            MODES["create"] = CREATE_N
            MODES["vary"] = CREATE_N                    # F2 Variations uses the same model
            log(f"G3 model loaded (epoch {creator.epoch})")
        elif importlib.util.find_spec("torch") is None:
            log("Create (G3) is off: this Python has no PyTorch (start it with the venv's python)")
        else:
            log("Create (G3) is off: no .lab/models/g3.pt or .lab/g3/dataset.npz (g3data.py, then g3train.py)")
        HEALTH["state"] = "ready"
        log("ready")
        return searcher, engine, G.Generator(searcher, engine, LAB / "models/probe.npz"), creator, attrs
    except BaseException as e:                          # noqa: B902 (see above)
        HEALTH["state"], HEALTH["error"] = "error", f"{type(e).__name__}: {e}"
        log(traceback.format_exc())
        return None


def worker(backend: str) -> None:
    """The one job thread. It owns the Searcher (SQLite connections belong to their thread), the engine and the
    Generator, all loaded at start-up (warm_up) before the first job is taken."""
    loaded = warm_up(backend)
    while True:
        rid = WORK.get()
        j = JOBS[rid]
        try:
            if loaded is None:
                raise RuntimeError(f"the server could not load: {HEALTH['error']}")
            searcher, engine, gen, creator, attrs = loaded
            if j["mode"] == "bank":                     # Bank Builder jobs: no run folder, the bank is the record
                j["state"] = "running"
                bank_job(j, searcher, engine, creator)
                j["state"], j["progress"] = "done", 1.0
                continue
            ctl = C.Controls.from_json(j["controls"]) if j.get("controls") else \
                C.from_text(j["text"], V.load_user(WORDS))
            ctl.text = j["text"]
            j["state"] = "running"
            if j["mode"] == "similar":                  # library sounds built and sounding like a result (13 Dec)
                ref = run_result(j["ref"]["run"]).get("results", [])[j["ref"]["index"]]
                clap = np.array(ref["clap"], dtype=np.float32) if ref.get("clap") else CLAP_OF.get(ref.get("sha", ""))
                level, res = C.similar_library(searcher, attrs, bytes.fromhex(ref["patch"]), clap, ref.get("attributes"),
                                               j["n"], exclude=[ref.get("sha", "")], clap_of=CLAP_OF.get,
                                               only=fav_only(ctl))
                j["log"].append(f"like {ref.get('name')}: same {level}; {len(res)} results; rendering ...")
                q = ctl.query()
                j["result"] = S.write_results(q, res, searcher.sounds, RUNS / rid, True, engine)
                j["result"]["controls"] = ctl.to_json()
                j["result"]["similar_to"] = {"name": ref.get("name"), "level": level}
            elif j["mode"] == "search":
                with PREF_LOCK:
                    q, res = C.search_library(searcher, attrs, ctl, j["n"], PREF, CLAP_OF.get, only=fav_only(ctl))
                j["log"].append(f"read as: {', '.join(ctl.read_as) or '(no tag words)'}; "
                                f"{len(res)} results; rendering ...")
                j["result"] = S.write_results(q, res, searcher.sounds, RUNS / rid, True, engine)
                j["result"]["controls"] = ctl.to_json()
            elif j["mode"] == "vary":                   # F2: new patches made from one patch
                src, name, sha = vary_source(j["ref"])
                x = searcher.sounds.get(sha or "")
                cat = ctl.category or (x and (x.name_cat or (x.probe_cats[0] if x.probe_cats else None)))
                q, res, source = creator.vary(src, name, ctl, j["n"], j["amount"], log=j["log"].append,
                                              progress=lambda f, j=j: j.__setitem__("progress", round(min(f, 0.99), 3)))
                j["log"].append("rendering the results and the source ...")
                j["result"] = g3gen.write_created(q, res, RUNS / rid, engine, True, creator.epoch, ctl,
                                                  creator.last_seed, "vary", source, j["amount"], cat)
                j["result"]["ref"] = j["ref"]               # (the page's More: the same source again)
            elif j["mode"] == "create":
                q, res = creator.run(ctl, j["n"], log=j["log"].append,
                                     progress=lambda f, j=j: j.__setitem__("progress", round(min(f, 0.99), 3)))
                j["log"].append("rendering the results ...")
                j["result"] = g3gen.write_created(q, res, RUNS / rid, engine, True, creator.epoch, ctl,
                                                  creator.last_seed)
            else:
                q, pairs = gen.run(j["text"], j["n"], G.STEPS, log=j["log"].append,
                                   progress=lambda f, j=j: j.__setitem__("progress", round(min(f, 0.99), 3)))
                j["log"].append("rendering the pairs ...")
                j["result"] = G.write_generated(q, pairs, RUNS / rid, engine)
            (RUNS / rid / "run.json").write_text(json.dumps(view(j) | {"state": "done"}, indent=1), encoding="utf-8")
            j["state"], j["progress"] = "done", 1.0
        except Exception as e:                          # the page shows it; the server carries on
            j["state"], j["error"] = "error", f"{type(e).__name__}: {e}"
            j["log"].append(traceback.format_exc())
        finally:
            WORK.task_done()


def past_runs() -> list:
    """Earlier sessions' runs (their run.json) and this session's, newest first."""
    seen = {}
    for f in RUNS.glob("*/run.json"):
        try:
            d = json.loads(f.read_text(encoding="utf-8"))
            seen[d["id"]] = d
        except (OSError, ValueError, KeyError):
            continue
    seen.update({rid: j for rid, j in JOBS.items()})
    out = [{"id": d["id"], "mode": d.get("mode"), "text": d.get("text"), "state": d.get("state"),
            "count": len((d.get("result") or {}).get("results") or (d.get("result") or {}).get("pairs") or [])}
           for d in seen.values() if d.get("mode") != "bank"]
    return sorted(out, key=lambda d: d["id"], reverse=True)


# ------------------------------------------------------------------------------------------------- Bank Builder
def get_bank(bid: str):
    """The bank (cached; call with BANK_LOCK held), or None."""
    if bid not in BANK_MEM:
        f = BANKS / bid / "bank.json"
        if not f.exists():
            return None
        BANK_MEM[bid] = B.load(BANKS / bid)
    return BANK_MEM[bid]


def bank_builder(searcher, engine) -> "B.Builder":
    """The job thread's Builder: favourites with their groups and families, the library's tokens (the "new"
    rule). Rebuilt when favourites.json changes."""
    stamp = FAVS.stat().st_mtime if FAVS.exists() else None
    if BUILDER.get("stamp") == stamp and BUILDER.get("b"):
        return BUILDER["b"]
    favs = FV.sounds(FV.load(FAVS))
    if not favs:
        raise ValueError("add your favourite banks first (Patch Lab page, Favourite banks): a bank is made from them")
    if "corpus" not in BUILDER:
        z = np.load(LAB / "g3/dataset.npz", allow_pickle=True)
        BUILDER["corpus"] = (z["tok"].astype(np.int64), json.loads(str(z["params"])))
    import sqlite3
    con = sqlite3.connect(f"file:{LAB / 'lab.db'}?mode=ro", uri=True)
    try:
        fam = dict(con.execute("SELECT sha_sound, family FROM family"))
        files = dict(con.execute("SELECT sha_sound, files FROM sound"))
    finally:
        con.close()

    def cat(sha):
        x = searcher.sounds.get(sha)
        return x and (x.name_cat or (x.probe_cats[0] if x.probe_cats else None))
    from engine_mvance import load_init_patch
    tok, params = BUILDER["corpus"]
    BUILDER["b"] = B.Builder(engine, tok, params, B.prepare_favourites(favs, cat, fam, files),
                             bytes(load_init_patch()), CLAP_OF.get)
    BUILDER["stamp"] = stamp
    return BUILDER["b"]


def bank_job(j: dict, searcher, engine, creator) -> None:
    """fill (every unlocked slot with no candidates, or every unlocked slot: all), redo (new breeds), source (a new
    favourite for the slot), vary (two Variations of the slot's chosen candidate: needs the G3 model)."""
    bd = bank_builder(searcher, engine)
    bid, op, folder = j["bank"], j["op"], BANKS / j["bank"]
    with BANK_LOCK:
        bank = get_bank(bid)
    if op == "fill":
        todo = [k for k, s in enumerate(bank["slots"]) if not s["lock"] and (j.get("all") or not s["cands"])]
        for i, k in enumerate(todo):
            with BANK_LOCK:
                bd.fill_slot(bank, k, folder, log=j["log"].append)
                B.save(folder, bank)
            j["progress"] = round((i + 1) / len(todo), 3)
    elif op in ("redo", "source"):
        with BANK_LOCK:
            bd.fill_slot(bank, j["slot"], folder, new_source=op == "source", log=j["log"].append)
            B.save(folder, bank)
    elif op == "vary":
        if creator is None:
            raise ValueError("vary needs the G3 model (start the page with the WSL venv's python)")
        with BANK_LOCK:
            s = bank["slots"][j["slot"]]
            c = B.chosen(s)
        if c is None:
            raise ValueError("the slot is empty: fill it first")
        _, res, _ = creator.vary(bytes.fromhex(c["patch"]), c["name"], C.Controls(), 2, j["amount"],
                                 log=j["log"].append)
        with BANK_LOCK:
            for r in res:
                cid, tag = bd.new_id(s)
                nm = f"{B.PREFIX[s['group']]} VAR {j['slot'] + 1:02d}{tag}"[:16]
                p = B.with_name(r["patch"], nm)
                au = B.audio_name()
                if bd.audition(p, s["group"], folder / au):
                    s["cands"].append({"id": cid, "kind": "vary", "name": nm, "patch": p.hex(), "new": True,
                                       "from": [c["name"]], "changed": r["source_differ"],
                                       "nearest": r["nearest"]["differ"], "audio": au})
            B.save(folder, bank)


def queue_bank(bid: str, op: str, **kw) -> str:
    rid = f"bank-{bid}-{time.strftime('%H%M%S')}-{op}-{len(JOBS)}"
    with LOCK:
        JOBS[rid] = {"id": rid, "mode": "bank", "text": f"{op} {bid}", "n": 0, "state": "queued", "progress": 0.0,
                     "log": [], "result": None, "bank": bid, "op": op} | kw
        WORK.put(rid)
    return rid


def bank_jobs(bid: str) -> list:
    """This bank's unfinished jobs, oldest first (the page shows them and polls)."""
    return [view(j) | {"op": j["op"], "slot": j.get("slot")} for j in JOBS.values()
            if j.get("mode") == "bank" and j.get("bank") == bid and j["state"] in ("queued", "running")]


def _bank_post(self, bid: str, op: str, body: dict) -> None:
    """POST /api/bank/new and /api/bank/<id>/<op>."""
    if op == "new":
        name = re.sub(r"[^\x20-\x7e]", "", str(body.get("name", "")))[:60].strip() or time.strftime("Bank %d %b")
        with BANK_LOCK:
            bid = B.bank_id(name)
            k = 2
            while (BANKS / bid).exists():
                bid, k = f"{B.bank_id(name)}-{k}", k + 1
            bank = B.new_bank(name)
            bank["id"] = bid
            B.save(BANKS / bid, bank)
            BANK_MEM[bid] = bank
        return self.send(200, {"id": bid, "job": queue_bank(bid, "fill")})
    with BANK_LOCK:
        bank = get_bank(bid)
        if bank is None:
            return self.send(404, {"error": "no such bank"})
        slot = body.get("slot")
        if op in ("edit", "redo", "source", "vary") and not (isinstance(slot, int) and 0 <= slot < B.SLOTS):
            return self.send(400, {"error": "slot must be 0..63"})
        if op == "edit":                                 # keep / lock / name / group of one slot
            s = bank["slots"][slot]
            if "keep" in body:
                k = body["keep"]
                if k is not None and not (isinstance(k, int) and 0 <= k < len(s["cands"])):
                    return self.send(400, {"error": "keep: a candidate index or null"})
                s["keep"] = k
            if "lock" in body:
                s["lock"] = bool(body["lock"])
            if "name" in body:
                s["name"] = re.sub(r"[^\x20-\x7e]", "", str(body["name"]))[:16].rstrip()
            if "group" in body:
                if body["group"] not in B.GROUPS:
                    return self.send(400, {"error": f"group must be one of {', '.join(B.GROUPS)}"})
                if body["group"] != s["group"]:          # a new kind: the old candidates go, a new source comes
                    s.update(group=body["group"], source=None, family=None, cands=[], keep=None)
                    B.save(BANKS / bid, bank)
                    return self.send(200, {"job": queue_bank(bid, "source", slot=slot)})
            B.save(BANKS / bid, bank)
            return self.send(200, {"ok": True})
        if op == "swap":                                 # move a slot: swap two
            a, b = body.get("a"), body.get("b")
            if not all(isinstance(x, int) and 0 <= x < B.SLOTS for x in (a, b)):
                return self.send(400, {"error": "a and b must be slots 0..63"})
            sl = bank["slots"]
            sl[a], sl[b] = sl[b], sl[a]                  # (audio files have their own names: nothing to rename)
            B.save(BANKS / bid, bank)
            return self.send(200, {"ok": True})
        if op == "export":
            r = B.export(bank, BANKS / bid)
            return self.send(200, r | {"urls": [f"/banks/{bid}/{f}" for f in r["files"]]})
        if op in ("redo", "source"):
            if bank["slots"][slot]["lock"]:
                return self.send(400, {"error": "the slot is locked"})
            return self.send(200, {"job": queue_bank(bid, op, slot=slot)})
        if op == "vary":
            amount = next((a for a in g3gen.VARY_AMOUNTS if abs(a - float(body.get("amount", 0.25))) < 1e-6), None)
            if amount is None:
                return self.send(400, {"error": f"amount must be one of {g3gen.VARY_AMOUNTS}"})
            if "vary" not in MODES:
                return self.send(400, {"error": "vary needs the G3 model (not loaded)"})
            return self.send(200, {"job": queue_bank(bid, "vary", slot=slot, amount=amount)})
        if op == "fill":
            return self.send(200, {"job": queue_bank(bid, "fill", all=bool(body.get("all")))})
    return self.send(404, {"error": "no such bank action"})


def bank_list() -> list:
    out = []
    for f in sorted(BANKS.glob("*/bank.json")):
        try:
            with BANK_LOCK:
                b = get_bank(f.parent.name)
            sm = B.summary(b)
            out.append({"id": b["id"], "name": b["name"], "created": b.get("created"), "empty": sm["empty"],
                        "all_new": sm["all_new"]})
        except (OSError, ValueError, KeyError):
            continue
    return sorted(out, key=lambda d: d.get("created") or "", reverse=True)


class Handler(BaseHTTPRequestHandler):
    def log_message(self, fmt, *args):                  # quiet: the page polls
        pass

    def send(self, code: int, body, ctype: str = "application/json", extra: dict = None) -> None:
        data = body if isinstance(body, bytes) else (json.dumps(body) if ctype == "application/json" else body).encode()
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(data)))
        self.send_header("Cache-Control", "no-store")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        self.wfile.write(data)

    def do_GET(self) -> None:
        path = urlparse(self.path).path
        if path in ("/", "/index.html"):
            return self.send(200, (HERE / "lab.html").read_bytes(), "text/html; charset=utf-8")
        if path == "/api/runs":
            return self.send(200, past_runs())
        if path in ("/bank", "/bank.html"):
            return self.send(200, (HERE / "bank.html").read_bytes(), "text/html; charset=utf-8")
        if path == "/api/banks":
            return self.send(200, bank_list())
        m = re.fullmatch(r"/api/bank/([\w-]+)", path)
        if m:
            with BANK_LOCK:
                b = get_bank(m.group(1))
                sm = B.summary(b) if b else None
            return self.send(200, sm | {"jobs": bank_jobs(m.group(1)), "vary": "vary" in MODES}) if sm else \
                self.send(404, {"error": "no such bank"})
        m = re.fullmatch(r"/banks/([\w-]+)/((?:audio|export)/[\w-]+\.(?:mp3|syx|mid))", path)    # (no "..")
        if m and (BANKS / m.group(1) / m.group(2)).is_file():
            f = BANKS / m.group(1) / m.group(2)
            extra = {} if f.suffix == ".mp3" else \
                {"Content-Disposition": f'attachment; filename="{m.group(1)}-{f.name}"'}
            return self.send(200, f.read_bytes(), CTYPES[f.suffix], extra)
        if path == "/api/favourites":
            return self.send(200, {"banks": FV.summary(FV.load(FAVS))})
        if path == "/api/taste":
            return self.send(200, PREF.status())
        if path == "/api/words":
            return self.send(200, {"mine": V.load_user(WORDS), "built_in": len(V.BUILT_IN)})
        m = re.fullmatch(r"/api/rated/([\w-]+)", path)
        if m:                                           # this run's ratings, for the page's buttons
            db = F.connect(FEEDBACK)
            return self.send(200, {str(i): {"rating": r, "nudges": json.loads(nd or "[]")} for i, r, nd in db.execute(
                "SELECT idx, rating, nudges FROM rating WHERE run = ?", (m.group(1),))})
        if path == "/api/health":
            return self.send(200, HEALTH | {"log": HEALTH["log"][-20:], "modes": MODES})
        m = re.fullmatch(r"/api/status/([\w-]+)", path)
        if m:
            j = JOBS.get(m.group(1))
            if j:
                return self.send(200, view(j))
            f = RUNS / m.group(1) / "run.json"
            return self.send(200, json.loads(f.read_text(encoding="utf-8"))) if f.exists() else \
                self.send(404, {"error": "no such run"})
        m = re.fullmatch(r"/files/([\w-]+)/((?:audio/)?[\w-]+\.(?:syx|mp3|wav|json))", path)   # (no "..": \w and -)
        if m:
            f = RUNS / m.group(1) / m.group(2)
            if f.exists():
                extra = {"Content-Disposition": f'attachment; filename="{m.group(1)}.syx"'} if f.suffix == ".syx" else {}
                return self.send(200, f.read_bytes(), CTYPES[f.suffix], extra)
        m = re.fullmatch(r"/sim/((?:[\w-]+/)?[\w-]+\.(?:html|js|css|wasm))", path)       # (one folder deep, no "..")
        if m and (SIM / m.group(1)).is_file():
            f = SIM / m.group(1)
            return self.send(200, f.read_bytes(), CTYPES[f.suffix])
        self.send(404, {"error": "not found"})

    def do_POST(self) -> None:
        path = urlparse(self.path).path
        mb = re.fullmatch(r"/api/bank/(?:(new)|([\w-]+)/(edit|redo|source|vary|fill|swap|export))", path)
        if path not in ("/api/run", "/api/parse", "/api/rate", "/api/words", "/api/words/delete",
                        "/api/favourites/add", "/api/favourites/delete") and not mb:
            return self.send(404, {"error": "not found"})
        limit = 3_000_000 if path == "/api/favourites/add" else 16384      # (a bank file, base64)
        try:
            body = json.loads(self.rfile.read(min(int(self.headers.get("Content-Length", 0)), limit)) or b"{}")
        except ValueError:
            return self.send(400, {"error": "send JSON"})
        if path == "/api/parse":                         # the words read into controls (no database needed)
            return self.send(200, C.from_text(str(body.get("text", ""))[:MAX_TEXT], V.load_user(WORDS)).to_json())
        if mb:
            if HEALTH["state"] == "error":
                return self.send(503, {"error": f"the server could not load: {HEALTH['error']}"})
            return _bank_post(self, mb.group(2), mb.group(1) or mb.group(3), body)
        if path == "/api/rate":
            return _rate(self, body)
        if path.startswith("/api/favourites/"):
            return _favourites(self, path, body)
        if path == "/api/words":                         # V2: save the controls as one of Kris's words
            word = " ".join(V._TOKEN.findall(str(body.get("word", "")).lower()))[:40]
            if not word:
                return self.send(400, {"error": "type the word to save"})
            c = C.Controls.from_json(body.get("controls") or {})
            setting = {"category": c.category, "sliders": c.set_sliders(),
                       "switches": {k: v for k, v in c.switches.items() if v is not None}}
            if not setting["category"] and not setting["sliders"] and not setting["switches"]:
                return self.send(400, {"error": "set a category, a slider or a switch first: that is what the word "
                                                "will mean"})
            words = V.load_user(WORDS)
            words[word] = setting
            V.save_user(WORDS, words)
            return self.send(200, {"saved": word, "setting": setting})
        if path == "/api/words/delete":
            words = V.load_user(WORDS)
            gone = words.pop(str(body.get("word", "")).lower(), None)
            V.save_user(WORDS, words)
            return self.send(200, {"deleted": bool(gone)})
        mode, text = body.get("mode", "search"), str(body.get("text", "")).strip()
        n = body.get("n", S.N_DEFAULT)
        if mode not in MODES:
            return self.send(400, {"error": f"mode must be one of {', '.join(MODES)}"})
        ref, amount = body.get("ref"), None
        if mode == "vary":                               # F2: a favourite, or a result, to vary
            try:
                amount = next(a for a in g3gen.VARY_AMOUNTS if abs(a - float(body.get("amount", 0.25))) < 1e-6)
                if isinstance(ref, dict) and "fav" in ref:
                    x = FV.find(FV.load(FAVS), str(ref["fav"]))
                    name = x["name"] if x else None
                else:
                    ok = isinstance(ref, dict) and re.fullmatch(r"[\w-]+", str(ref.get("run", ""))) \
                        and isinstance(ref.get("index"), int)
                    rows = (run_result(str(ref["run"])).get("results") or []) if ok else []
                    name = rows[ref["index"]].get("name") if ok and 0 <= ref["index"] < len(rows) \
                        and rows[ref["index"]].get("patch") else None
            except (StopIteration, ValueError, TypeError):
                return self.send(400, {"error": f"amount must be one of {g3gen.VARY_AMOUNTS}"})
            if not name:
                return self.send(400, {"error": "Variations needs a favourite, or a result, to start from"})
            text = text or f"variations of {name}"
        if not text or len(text) > MAX_TEXT:
            return self.send(400, {"error": f"type a description (up to {MAX_TEXT} characters)"})
        if n not in MODES[mode]:
            return self.send(400, {"error": f"n must be one of {MODES[mode]} for {mode}"})
        if mode == "similar":
            ok = isinstance(ref, dict) and re.fullmatch(r"[\w-]+", str(ref.get("run", ""))) \
                and isinstance(ref.get("index"), int)
            rows = run_result(str(ref.get("run"))).get("results") or [] if ok else []
            if not ok or not 0 <= ref["index"] < len(rows) or not rows[ref["index"]].get("patch"):
                return self.send(400, {"error": "similar needs a Search or Create result to start from"})
        if HEALTH["state"] == "error":
            return self.send(503, {"error": f"the server could not load: {HEALTH['error']}"})
        rid = run_id(text)
        with LOCK:
            JOBS[rid] = {"id": rid, "mode": mode, "text": text, "n": n, "state": "queued", "progress": 0.0, "log": [],
                         "result": None, "controls": body.get("controls") if isinstance(body.get("controls"), dict)
                         else None, "ref": ref if mode in ("similar", "vary") else None, "amount": amount}
            WORK.put(rid)
        self.send(200, {"id": rid})


def run_result(run: str) -> dict:
    """A finished run's results.json (this session's, or an earlier one's from its folder)."""
    j = JOBS.get(run)
    if j and j.get("result"):
        return j["result"]
    f = RUNS / run / "run.json"
    if f.exists():
        return json.loads(f.read_text(encoding="utf-8")).get("result") or {}
    return {}


def fav_only(ctl: "C.Controls"):
    """F1: the favourite sounds when the controls ask for them (None: the whole library)."""
    if not ctl.favourites:
        return None
    only = FV.shas(FV.load(FAVS))
    if not only:
        raise ValueError("favourites only is ticked, but no favourite banks are added yet")
    return only


def vary_source(ref: dict):
    """F2: the patch to vary -> (248 playable bytes, name, library sha or None). ref: {"fav": sha} (a favourite) or
    {"run", "index"} (a result: its patch is already playable)."""
    import jp_corpus as J
    from engine_mvance import load_init_patch
    if "fav" in ref:
        x = FV.find(FV.load(FAVS), str(ref["fav"]))
        if x is None:
            raise ValueError("that favourite is no longer in the favourites")
        return J.playable(bytes.fromhex(x["patch"]), bytes(load_init_patch())), x["name"], x["sha"]
    row = run_result(str(ref["run"])).get("results", [])[ref["index"]]
    return bytes.fromhex(row["patch"]), row.get("name") or "VARIATION", row.get("sha")


def _favourites(self, path: str, body: dict) -> None:
    """POST /api/favourites/add and /delete (F1)."""
    with FAV_LOCK:
        fav = FV.load(FAVS)
        if path.endswith("/delete"):
            gone = FV.remove_bank(fav, str(body.get("name", "")))
            FV.save(FAVS, fav)
            return self.send(200, {"deleted": gone, "banks": FV.summary(fav)})
        filename = Path(str(body.get("filename", "bank.syx"))).name[:120]
        try:
            data = base64.b64decode(str(body.get("data", "")), validate=True)
            r = FV.add_bank(fav, str(body.get("name") or FV.bank_name(filename))[:80], data, filename,
                            FV.library_init(LAB / "lab.db"))
        except (ValueError, TypeError) as e:
            return self.send(400, {"error": str(e)})
        FV.save(FAVS, fav)
        return self.send(200, r | {"banks": FV.summary(fav)})


def _rate(self, body: dict) -> None:
    """POST /api/rate {"run", "index", "rating": 1 | -1 | 0, "nudges": [...]}: keep the rating, let the nudges tune
    the description's words, refit the taste model. Search and Create results only (they carry attributes)."""
    run, idx = str(body.get("run", "")), body.get("index")
    rating, nudges = body.get("rating", 0), [n for n in body.get("nudges", []) if n in F.NUDGES]
    if not re.fullmatch(r"[\w-]+", run) or not isinstance(idx, int) or rating not in (1, -1, 0):
        return self.send(400, {"error": "run, index and rating (1, -1 or 0) please"})
    res = run_result(run)
    rows = res.get("results") or []
    if res.get("mode") == "generate" or not 0 <= idx < len(rows):
        return self.send(400, {"error": "only Search and Create results can be rated"})
    row = rows[idx]
    ctl = res.get("controls") or {}
    clap = row.get("clap")
    clap = np.array(clap, dtype=np.float32) if clap else CLAP_OF.get(row.get("sha", ""))
    db = F.connect(FEEDBACK)
    F.record(db, run, idx, row, ctl, res.get("mode") or "search", rating, nudges, clap)
    changed = []
    if nudges and ctl.get("words"):
        words = V.load_user(WORDS)
        changed = F.tune_words(words, json.loads(json.dumps(ctl)), nudges)
        if changed:
            V.save_user(WORDS, words)
    with PREF_LOCK:
        status = PREF.fit(F.ratings(db))
    return self.send(200, {"ok": True, "words_tuned": changed, "taste": status})


def open_browser(url: str) -> None:
    """Windows' browser when in WSL (cmd.exe start), else the default one."""
    cmd = shutil.which("cmd.exe")
    if cmd:
        subprocess.Popen([cmd, "/c", "start", "", url], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                         cwd="/mnt/c" if Path("/mnt/c").exists() else None)
    else:
        webbrowser.open(url)


def main() -> int:
    global RUNS, FEEDBACK, WORDS, FAVS, BANKS
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", type=int, default=8766)
    ap.add_argument("--host", default="127.0.0.1", help="address to listen on (default: this computer only)")
    ap.add_argument("--backend", choices=("laion", "stub"), default="laion", help="stub: the plumbing test")
    ap.add_argument("--no-open", action="store_true", help="do not open the browser")
    ap.add_argument("--runs", type=Path, default=RUNS, help="where runs are kept (default: %(default)s)")
    ap.add_argument("--state", type=Path, default=LAB, help="where the ratings (feedback.db) and your words "
                    "(words.json), favourites (favourites.json) and banks (banks/) live (default: %(default)s; tests point it elsewhere)")
    a = ap.parse_args()
    RUNS = a.runs
    FEEDBACK, WORDS, FAVS = a.state / "feedback.db", a.state / "words.json", a.state / "favourites.json"
    BANKS = a.state / "banks"
    RUNS.mkdir(parents=True, exist_ok=True)
    threading.Thread(target=worker, args=(a.backend,), daemon=True).start()
    srv = ThreadingHTTPServer((a.host, a.port), Handler)
    url = f"http://localhost:{a.port}"
    print(f"Patch Lab: {url}   (runs kept in {RUNS})   Ctrl+C to stop", flush=True)
    if not a.no_open:
        open_browser(url)
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        print("stopped")
    return 0


if __name__ == "__main__":
    sys.exit(main())
