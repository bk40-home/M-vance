#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The automation's ramps on the host build (Kris 19 Dec: claude/jt80x0-seq-cc-ramps-proposal-2026-12-19.md, 2a, the
recommendations; mv_ramp.h, mv_seqx.h's shape map): a track written from the page with a shaped point (the shape map
after its events) plays a LIN / EXP ramp to the next point, a loop at a time; a live knob takes the CC over until the
loop goes round; STOP puts it back; a read sends the map (head flag 10) and a track without one goes as before; a
user clip keeps its shapes in flash; a map naming a note refuses the write; a map before its events is refused
alone (the events go as STEP points).

  python3 tests/seq_ramp_host_test.py [HOST_BINARY]   (default: builds build/host/mvance-seqx)"""
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(ROOT / "tests"))
from seq_xfer_test import sysex, addr, head, rq, msgs, run, check   # noqa: E402
import seq_xfer_test as X                                            # noqa: E402
from seq_auto_host_test import temp_rq, cutoffs                      # noqa: E402

SHAPE = 32 + 4 * 4000                           # the shape map's offset (mv_seqx.h MV_SX_SHAPE)
SHAPED = 0x10                                   # head flag MV_SXF_SHAPED
LOOP = 2000                                     # ms: 1 bar at 120 BPM


def wire(events):
    """events (tick, cc or note, velocity | 0x80 for a point) as area 04 bytes; the points' shapes as map bytes"""
    body, shp = [], []
    for t, n, v in events:
        if v & 0x80:
            body += [0x60 | t >> 9, t >> 2 & 0x7F, n, v & 0x7F]
            shp.append(t & 3)
        else:
            body += [t >> 7, t & 0x7F, n, v]
            shp.append(0)
    mp = [shp[i] | (shp[i + 1] if i + 1 < len(shp) else 0) << 2 for i in range(0, len(shp), 2)]
    return body, mp


def write(tt, events, bars=1, with_map=True, map_first=False):
    body, mp = wire(events)
    out = [sysex(0x12, addr(tt, 32), body)]
    if with_map and any(mp):
        m = sysex(0x12, addr(tt, SHAPE), mp)
        out = [m] + out if map_first else out + [m]
    return out + [sysex(0x12, addr(tt, 0), head(bars, 0x7F, 1, len(events)))]


def read_full(dump, tt):
    """the last whole read of tt: (head, events with their shapes put back from the map, map bytes or None)"""
    got = None
    for m in msgs(dump):
        if len(m) < 12 or m[5] != 0x12 or m[6] != 0x04 or m[7] != tt:
            continue
        off, d = m[8] << 7 | m[9], list(m[10:-2])
        if off == 0:
            got = [d, [], None]
        elif got is not None and off >= SHAPE:
            got[2] = (got[2] or []) + d
        elif got is not None:
            for i in range(0, len(d), 4):
                if d[i] >= 0x60:
                    got[1].append([(d[i] & 0x1F) << 9 | d[i + 1] << 2, d[i + 2], 0x80 | d[i + 3]])
                else:
                    got[1].append([d[i] << 7 | d[i + 1], d[i + 2], d[i + 3]])
    if got and got[2]:
        for j, e in enumerate(got[1]):
            if j // 2 < len(got[2]):
                e[0] |= got[2][j // 2] >> (2 * (j & 1)) & 3
    return (got[0], [tuple(e) for e in got[1]], got[2]) if got else (None, [], None)


def main():
    exe = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build/host/mvance-seqx"
    if len(sys.argv) < 2:
        (ROOT / "build/host").mkdir(parents=True, exist_ok=True)
        subprocess.run(["cc", "-O2", "-Wall", "-Wno-unused-function", "-DDINGHY_HOST", '-DAPP_VER="dev"', "-Ifirmware/hal",
                        "-Ifirmware/src", "-Ifirmware/gen", "-o", str(exe), "firmware/src/mvance.c",
                        "firmware/src/mv_dsp.c"], cwd=ROOT, check=True)
    lin = [(1, 74, 0x80 | 0), (288, 74, 0x80 | 120)]   # LIN 0 -> 120 over 3/4 bar (1500 ms), then a STEP
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        # 1. played: the ramp's path, two loops; a takeover mid-ramp; STOP
        P = 300                                 # (PLAY: the transport's bar 1, as seq_auto_host_test's page case)
        lines = X.paced(100, write(0, lin)) + [(250, "midi 0xB0 74 20"), (P, "btn 12")]
        lines += [(P + ms, temp_rq()) for ms in (375, 750, 1125, 1700, LOOP + 750)]
        lines += [(P + 2 * LOOP + 700, "midi 0xB0 74 5"), (P + 2 * LOOP + 900, temp_rq()),   # takeover in loop 3
                  (P + 3 * LOOP + 750, temp_rq()),                                           # loop 4: ramping again
                  (P + 4 * LOOP + 100, "btn 12"), (P + 4 * LOOP + 400, temp_rq()),            # STOP
                  (P + 4 * LOOP + 600, rq(0)), (P + 4 * LOOP + 1500, "end")]
        _, dump = run(exe, tmp, "lin", lines)
        c = cutoffs(dump)
        check(len(c) == 8, f"eight reads of what plays ({len(c)})")
        if len(c) == 8:
            for k, (want, got) in enumerate(zip((30, 60, 90), c[:3])):
                check(abs(got - want) <= 6, f"LIN at {k + 1}/4 of its way: about {want} ({got})")
            check(c[3] == 120, f"the next (STEP) point lands: 120 ({c[3]})")
            check(abs(c[4] - 60) <= 6, f"the next loop ramps again: about 60 half way ({c[4]})")
            check(c[5] == 5, f"a knob mid-ramp takes CUTOFF over ({c[5]})")
            check(abs(c[6] - 60) <= 6, f"the loop after: the ramp again ({c[6]})")
            check(c[7] == 20, f"STOP: CUTOFF back to its value at PLAY (20; {c[7]})")
        h, ev, mp = read_full(dump, 0)
        check(h is not None and h[5] & SHAPED, "the read's head says a shape map follows")
        check(ev == lin and mp == [1], f"read back as written, the shape put back from the map ({ev}, {mp})")
        # 2. EXP: slow start (a quarter of the way half way)
        exp = [(2, 74, 0x80 | 0), (288, 74, 0x80 | 120)]
        lines = X.paced(100, write(0, exp)) + [(P, "btn 12"), (P + 750, temp_rq()), (P + 1300, "end")]
        _, dump = run(exe, tmp, "exp", lines)
        c = cutoffs(dump)
        check(len(c) == 1 and 22 <= c[0] <= 38, f"EXP half way: about 30 ({c})")
        # 3. no shapes: no map, no flag (as before)
        plain = [(0, 74, 0x80 | 10), (192, 74, 0x80 | 100)]
        lines = X.paced(100, write(0, plain)) + [(400, rq(0)), (900, "end")]
        _, dump = run(exe, tmp, "plain", lines)
        h, ev, mp = read_full(dump, 0)
        check(h is not None and not h[5] & SHAPED and mp is None and ev == plain, "no shaped point: no map, no flag")
        # 4. refused: a map naming a note; a map before its events. The track keeps what it had
        bad = [(0, 60, 100), (1, 74, 0x80 | 5), (96, 60, 0)]
        body, _ = wire(bad)
        lines = X.paced(100, write(0, plain)) + X.paced(400, [
            sysex(0x12, addr(0, 32), body), sysex(0x12, addr(0, SHAPE), [0x01]),   # slot 0: the note
            sysex(0x12, addr(0, 0), head(1, 0x7F, 1, 3))])
        lines += [(900, rq(0)), (1400, "end")]
        _, dump = run(exe, tmp, "bad", lines)
        h, ev, mp = read_full(dump, 0)
        check(ev == plain, f"a map naming a note: the write refused, the track as it was ({ev})")
        lines = X.paced(100, write(0, lin, map_first=True)) + [(600, rq(0)), (1100, "end")]
        _, dump = run(exe, tmp, "first", lines)
        h, ev, mp = read_full(dump, 0)
        check(ev == [(0, 74, 0x80), (288, 74, 0x80 | 120)] and mp is None,
              f"a map before its events: refused alone, the events go as STEP points ({ev})")
        # 5. a user clip keeps its shapes (flash)
        lines = X.paced(100, write(0x10, lin)) + [(800, rq(0x10)), (1300, "end")]
        _, dump = run(exe, tmp, "clip", lines)
        h, ev, mp = read_full(dump, 0x10)
        check(ev == lin and mp == [1] and h[5] & SHAPED, f"user clip 1: shapes kept ({ev}, {mp})")
    print(f"seq_ramp_host: {X.checks} checks, {X.fails} failed")
    return 1 if X.fails else 0


if __name__ == "__main__":
    sys.exit(main())
