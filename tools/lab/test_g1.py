# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab G1: checks for search.py (no model, no corpus needed for 1-3; 4 runs on lab.db if given).

    python tools/lab/test_g1.py                    # 1-3
    python tools/lab/test_g1.py .lab               # and 4: the whole path on the real database, stub encoder

  1 parse: phrases, longest first, negation carried through "or", "dry", one category, unknown words ignored
  2 filters: category by name, else probe top 3; effects / voice required and avoided
  3 ranking: soft tags add TAG_BONUS each; one result per family; ties broken by hash (repeatable)
  4 end to end with the stub encoder: results pass the filters, the bank holds them, the page and JSON exist
"""
from __future__ import annotations

import json
import sqlite3
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import search as S  # noqa: E402

fails = 0


def check(ok: bool, what: str) -> None:
    global fails
    print(("ok   " if ok else "FAIL ") + what)
    fails += 0 if ok else 1


# 1 parse
q = S.parse("Dark evolving PAD with slow chorus")
check(q.want == {"timbre": {"dark"}, "motion": {"evolving"}, "category": {"pad"}, "effects": {"chorus"}},
      "parse: tags from a typical description, case ignored, 'slow' alone ignored")
q = S.parse("bright plucky lead without chorus or delay")
check(q.avoid == {"effects": {"chorus", "delay"}} and "effects" not in q.want, "parse: negation carries over 'or'")
q = S.parse("no delay, bright pad")
check(q.want.get("timbre") == {"bright"} and q.avoid == {"effects": {"delay"}}, "parse: negation stops at a soft tag")
check(S.parse("a warm string swell").want.get("envelope") == {"slow attack"}, "parse: synonym 'swell'")
check(S.parse("filter sweep pad").want.get("motion") == {"sweep"}, "parse: two-word phrase before its words")
check(S.parse("dry bass").avoid.get("effects") == set(S.T.VOCAB["effects"]), "parse: 'dry' avoids every effect")
check(S.parse("bass lead").want.get("category") == {"bass"}, "parse: the first category wins")
check(S.parse("pluck").want == {"category": {"pluck"}} and S.parse("plucky").want == {"envelope": {"plucky"}},
      "parse: 'pluck' is the category, 'plucky' the envelope")
check(S.parse("zorblax quux").want == {}, "parse: unknown words match nothing (CLAP still reads them)")


# 2, 3 filters and ranking on hand-made sounds
def snd(sha, fam, tags=(), name_cat=None, probe=()):
    return S.Sound(sha, sha, f"x/{sha}.syx", b"", fam, set(tags), name_cat, list(probe))


sounds = {
    "a": snd("a", 1, [("effects", "chorus"), ("timbre", "dark")], name_cat="pad"),
    "b": snd("b", 1, [("effects", "chorus")], name_cat="pad"),                       # same family as a
    "c": snd("c", 2, [("effects", "chorus")], probe=["lead", "pad", "bass"]),         # unnamed, pad in probe top 3
    "d": snd("d", 3, [("effects", "chorus"), ("effects", "delay")], name_cat="pad"),
    "e": snd("e", None, [("effects", "chorus")], name_cat="lead"),                    # named lead: not a pad
    "f": snd("f", None, [], name_cat="pad"),                                          # no chorus
}
q = S.parse("dark pad with chorus, no delay")
passed = sorted(s for s, x in sounds.items() if S.passes(x, q))
check(passed == ["a", "b", "c"], f"filters: category by name or probe, chorus needed, delay avoided ({passed})")
cos = {"a": 0.20, "b": 0.24, "c": 0.21, "d": 0.5, "e": 0.5, "f": 0.5}
res = S.rank(q, sounds, cos, 8)
check([r["sha"] for r in res] == ["a", "c"] and abs(res[0]["score"] - 0.25) < 1e-9,
      f"rank: 'dark' adds {S.TAG_BONUS}, so a (0.20+bonus) beats b (0.24); b dropped as a's family; c next "
      f"({[(r['sha'], round(r['score'], 3)) for r in res]})")
check(S.rank(q, sounds, cos, 1) == res[:1], "rank: n limits the list")
cos2 = dict(cos, c=0.25)
check([r["sha"] for r in S.rank(q, sounds, cos2, 8)] == ["a", "c"], "rank: equal scores ordered by hash")

# 4 end to end
if len(sys.argv) > 1:
    lab = Path(sys.argv[1])
    with tempfile.TemporaryDirectory() as tmp:
        r = subprocess.run([sys.executable, str(Path(__file__).with_name("search.py")), "dark pad with chorus",
                            "--backend", "stub", "--no-audio", "--db", str(lab / "lab.db"), "--takes",
                            str(lab / "takes.db"), "--probe-tags", str(lab / "reports" / "probe-tags.json"),
                            "--out", tmp], capture_output=True, text=True)
        check(r.returncode == 0, "e2e: search.py runs (stub encoder)" + ("" if r.returncode == 0 else r.stderr[-400:]))
        d = Path(tmp) / "dark-pad-with-chorus"
        if r.returncode == 0:
            j = json.loads((d / "results.json").read_text())
            con = sqlite3.connect(f"file:{lab / 'lab.db'}?mode=ro", uri=True)
            tk = sqlite3.connect(f"file:{lab / 'takes.db'}?mode=ro", uri=True)
            probe = json.loads((lab / "reports" / "probe-tags.json").read_text())
            sn = S.load_sounds(con, tk, probe)
            qq = S.parse("dark pad with chorus")
            check(all(S.passes(sn[x["sha"]], qq) for x in j["results"]), f"e2e: all {len(j['results'])} pass")
            fams = [sn[x["sha"]].family for x in j["results"] if sn[x["sha"]].family is not None]
            check(len(fams) == len(set(fams)), "e2e: one per family")
            syx = (d / "results.syx").read_bytes()
            check(syx.count(b"\xf0") >= len(j["results"]), f"e2e: the bank has {len(j['results'])} programs")
            check((d / "results.html").exists(), "e2e: page written")

print("all passed" if not fails else f"{fails} FAILED")
sys.exit(1 if fails else 0)
