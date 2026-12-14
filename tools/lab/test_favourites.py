# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab F1 / F2 (13 Dec 2026): checks for favourites.py, the "favourites only" filter and the sampler's per-row
pins and `avoid` (what Variations relies on). No database, engine or CLAP needed; the sampler checks need PyTorch
(skipped without it).

    python tools/lab/test_favourites.py

  1 read_bank: complete patches kept, an INIT copy (by the library's verdict, or an unknown patch still named INIT
    PATCH) left out, a repeat kept once, a short (partial) patch left out
  2 add_bank / remove_bank / shas / find / summary: a sound held by an earlier bank is not kept twice; adding a bank
    again by name replaces it; the page's summary carries no patch bytes; a file with no JP patches is refused
  3 load: a missing or broken file is an empty store; save then load round-trips
  4 similar_library(only=...): only the allowed sounds come back
  5 g3model.sample: (n, P) pins hold per row; `avoid` makes a hidden position differ from the banned value; a position
    whose only legal value is banned keeps it (no empty choice)
"""
from __future__ import annotations

import sys
import tempfile
from pathlib import Path
from types import SimpleNamespace

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import controls as C  # noqa: E402
import favourites as FV  # noqa: E402
import review as R  # noqa: E402
sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "match"))
import jp_patch as JP  # noqa: E402


def write_user(path: Path, patches) -> None:
    """Patches as user-patch dumps (slot 0 first), as a librarian saves a patch bank."""
    JP.write_syx(path, b"".join(JP.user_patch_syx(p, k) for k, p in enumerate(patches)))

fails = 0


def check(ok: bool, what: str) -> None:
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


def patch(name: str, fill: int) -> bytes:
    """A 248-byte JP-8080 patch: the name, then every panel byte `fill` (a different sound per fill)."""
    return name.encode().ljust(16)[:16] + bytes([fill]) * (248 - 16)


tmp = Path(tempfile.mkdtemp())

# ---- 1 read_bank
a, b, init_named = patch("LEAD A", 10), patch("PAD B", 20), patch("INIT PATCH", 30)
lib_init = patch("SOMETHING", 40)                          # the library says this sound is an INIT copy
bank = tmp / "bank.syx"
write_user(bank, [a, b, a, init_named, lib_init])
import jp_corpus as J  # noqa: E402
sha_lib_init = J.Patch("", "user", 0, lib_init).sha_sound()
got, left = FV.read_bank(bank.read_bytes(), "bank.syx", {sha_lib_init: True})
names = [g["name"] for g in got]
check(names == ["LEAD A", "PAD B"], f"read_bank: two kept in order -> {names}")
check(left == {"partial": 0, "init": 2, "repeat": 1}, f"read_bank: 2 INIT (named, library), 1 repeat -> {left}")
check(bytes.fromhex(got[0]["patch"])[:248] == a, "read_bank: the patch bytes are kept")

perf = tmp / "perf.syx"                                    # a performance whose part is still called INIT PATCH
R.write_bank(perf, [patch("INIT PATCH", 70)])
pg, _ = FV.read_bank(perf.read_bytes(), "perf.syx", {})
check(len(pg) == 1 and pg[0]["name"].endswith(" U") and pg[0]["kind"] == "perf-upper",
      f"read_bank: an INIT-named performance part is kept as '<performance> U' -> {[x['name'] for x in pg]}")

# ---- 2 add / remove / shas / find / summary
fav = {"banks": []}
r1 = FV.add_bank(fav, "Bank one", bank.read_bytes(), "bank.syx", {sha_lib_init: True})
bank2 = tmp / "bank2.syx"
c = patch("BASS C", 50)
write_user(bank2, [b, c])
r2 = FV.add_bank(fav, "Bank two", bank2.read_bytes(), "bank2.syx", {})
check(r1["kept"] == 2 and r2["kept"] == 1 and r2["already"] == 1, f"add_bank: PAD B kept once -> {r1['kept']}, {r2}")
check(len(FV.shas(fav)) == 3 and FV.find(fav, got[1]["sha"])["bank"] == "Bank one", "shas / find: 3 sounds, PAD B in Bank one")
FV.add_bank(fav, "Bank two", bank2.read_bytes(), "bank2.syx", {})
check([x["name"] for x in fav["banks"]] == ["Bank one", "Bank two"], "add_bank: the same name replaces, not adds")
check(all("patch" not in s for x in FV.summary(fav) for s in x["sounds"]), "summary: no patch bytes for the page")
try:
    FV.add_bank(fav, "junk", b"not a bank at all", "junk.syx", {})
    check(False, "add_bank: refuses a file with no JP patches")
except ValueError:
    check(True, "add_bank: refuses a file with no JP patches")
check(FV.remove_bank(fav, "Bank one") and not FV.remove_bank(fav, "Bank one"), "remove_bank: once, then nothing to remove")
check(FV.bank_name("Alan_Marcero_-_Trance_Soundset_A.mid") == "Alan Marcero - Trance Soundset A", "bank_name: from the file")

# ---- 3 load / save
check(FV.load(tmp / "none.json") == {"banks": []}, "load: a missing file is an empty store")
(tmp / "bad.json").write_text("{not json", encoding="utf-8")
check(FV.load(tmp / "bad.json") == {"banks": []}, "load: a broken file is an empty store")
FV.save(tmp / "f.json", fav)
check(FV.load(tmp / "f.json") == fav, "save / load: round trip")

# ---- 4 similar_library(only=...)
sounds = {f"s{i}": SimpleNamespace(data=patch(f"S{i}", 60 + i), family=None) for i in range(6)}
searcher = SimpleNamespace(sounds=sounds)
attrs = SimpleNamespace(of_sound=lambda s: np.full(len(C.ATTRS), 0.5))
_, res = C.similar_library(searcher, attrs, patch("REF", 60), None, None, 6, only={"s1", "s4"})
check(sorted(r["sha"] for r in res) == ["s1", "s4"], f"similar_library(only): only the favourites -> {[r['sha'] for r in res]}")

# ---- 5 sampler pins and avoid
try:
    import torch
    import g3model as M
except ImportError:
    torch = None
    print("skip sampler checks (no PyTorch here)")
if torch is not None:
    torch.manual_seed(0)
    sizes = [8, 8, 8, 1]                                   # the last position has a single legal value
    m = M.PatchModel(sizes, cond_dim=4, d=16, layers=1, heads=2)
    n = 32
    fixed = torch.full((n, 4), -1, dtype=torch.long)
    fixed[:, 0] = torch.arange(n) % 8                      # row k pins position 0 to k % 8
    avoid = torch.full((n, 4), -1, dtype=torch.long)
    avoid[:, 1] = 3                                        # position 1 must not come back as 3
    avoid[:, 3] = 0                                        # position 3 can only be 0: the ban is ignored there
    g = torch.Generator().manual_seed(1)
    tok = M.sample(m, None, n, steps=4, fixed=fixed, avoid=avoid, generator=g)
    check(bool((tok[:, 0] == torch.arange(n) % 8).all()), "sample: (n, P) pins hold, each row its own")
    check(bool((tok[:, 1] != 3).all()), "sample: avoid keeps a hidden position off the banned value")
    check(bool((tok[:, 3] == 0).all()), "sample: a banned only-value is kept (nothing else legal)")
    tok1 = M.sample(m, None, 4, steps=4, fixed=torch.tensor([5, -1, -1, -1]), generator=g)
    check(bool((tok1[:, 0] == 5).all()), "sample: a (P,) pin still works as before")

print("all passed" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
