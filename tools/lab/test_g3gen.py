# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G3-2: checks for g3gen.py's parts (no model, engine or CLAP needed).

    python tools/lab/test_g3gen.py

  1 to_patch: tokens land on their offsets as value + min, the rest is INIT's, the name is set; g3data.tokens reads
    the same row back
  2 patch_name: first words, filler words dropped, 16 characters at most
  3 nearest: counts only live differences; the closest row is found
  4 passes_hard: an effect asked for must be on, one asked absent must be off
The whole loop runs on the real model in WSL: g3gen.py "..." (and the page's Create mode).
"""
from __future__ import annotations

import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parent))
import g3data as GD  # noqa: E402
import g3gen as GG  # noqa: E402
import search as S  # noqa: E402

fails = 0


def check(ok: bool, what: str) -> None:
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


params = [{"key": "A", "offset": 20, "min": 0, "max": 127}, {"key": "B", "offset": 30, "min": 1, "max": 9},
          {"key": "C", "offset": 62, "min": 0, "max": 127}, {"key": "D", "offset": 66, "min": 0, "max": 127}]
init = bytes(range(248))
tok = np.array([100, 3, 0, 40])
p = GG.to_patch(tok, params, init, "dark pad")
check(p[20] == 100 and p[30] == 4 and p[62] == 0 and p[66] == 40 and p[21] == 21 and p[:16] == b"DARK PAD        ",
      "to_patch: value + min at each offset, INIT elsewhere, name set")
check(list(GD.tokens(p, [dict(q) for q in params])) == list(tok), "to_patch: g3data.tokens reads it back")
check(GG.patch_name("a dark, evolving pad with slow chorus") == "dark evolving pa", "patch_name: first words, 16 max")

corpus = np.array([[0, 0, 0, 0], [100, 2, 9, 9], [100, 3, 0, 41]])
i, d = GG.nearest(tok, corpus, np.array([True, True, False, True]))
check((i, d) == (2, 1), f"nearest: row 2, one live difference (the dead third ignored) -> {(i, d)}")

check(GG.passes_hard(p, S.parse("pad with echo")) and not GG.passes_hard(p, S.parse("pad with chorus")),
      "passes_hard: delay on (byte 66) passes 'echo'; chorus off (byte 62) fails 'chorus'")
check(not GG.passes_hard(p, S.parse("pad, no delay")), "passes_hard: 'no delay' fails a patch with delay on")

print("all passed" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
