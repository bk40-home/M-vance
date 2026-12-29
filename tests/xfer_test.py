#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The program transfer on the host build (mv_xfer.h; Kris 4 Nov): a bank sent into the slots comes back, byte for
byte, in a dump; one targeted slot leaves the others alone; the temporary area is not saved; flash waits for the end.

  python3 tests/xfer_test.py [HOST_BINARY]   (default: builds build/host/mvance-xfer; needs build/mvance-factory.syx
                                              from tools/make_bank.py, or build/mvance-public.syx without the
                                              local bank)
Linux / macOS / WSL. Exit 0: all checks passed."""
import os
import re
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
checks = fails = 0


def check(ok, what):
    global checks, fails
    checks += 1
    if not ok:
        fails += 1
        print("FAIL", what)


def msgs(b):
    """the F0..F7 messages of a byte string"""
    return [m.group(0) for m in re.finditer(rb"\xF0[^\xF7]*\xF7", b)]


def dt1(addr, body, dev=0x10):
    s = (128 - (sum(addr) + sum(body)) % 128) % 128
    return bytes([0xF0, 0x41, dev, 0x00, 0x06, 0x12] + list(addr) + list(body) + [s, 0xF7])


def rq1(addr, size):
    s = (128 - (sum(addr) + sum(size)) % 128) % 128
    return bytes([0xF0, 0x41, 0x10, 0x00, 0x06, 0x11] + list(addr) + list(size) + [s, 0xF7])


def renumber(m, pp):
    """a performance message moved to performance pp (its sum again)"""
    b = bytearray(m)
    b[7] = pp
    b[-2] = (128 - sum(b[6:-2]) % 128) % 128
    return bytes(b)


def run(exe, tmp, name, script, files):
    for fn, data in files.items():
        (tmp / fn).write_bytes(data)
    (tmp / (name + ".txt")).write_text(script.replace("$T", str(tmp)))
    out = subprocess.run([str(exe), str(tmp / name), str(tmp / (name + ".txt"))], capture_output=True, text=True,
                         check=True).stdout
    dump = tmp / (name + ".syx")
    return out, dump.read_bytes() if dump.exists() else b""


def main():
    exe = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "build/host/mvance-xfer"
    if len(sys.argv) < 2:
        exe.parent.mkdir(parents=True, exist_ok=True)
        subprocess.run(["cc", "-O2", "-Wno-unused-function", "-DDINGHY_HOST", '-DAPP_VER="xfer"', "-Ifirmware/hal",
                        "-Ifirmware/src", "-Ifirmware/gen", "-o", str(exe), "firmware/src/mvance.c",
                        "firmware/src/mv_dsp.c"], cwd=ROOT, check=True)
    all64 = rq1([0x03, 0, 0, 0], [0, 64, 0, 0])
    with tempfile.TemporaryDirectory() as t:
        tmp = Path(t)
        # the factory as the device actually holds it: patches are canonicalised on load, so a raw source .syx can
        # differ at inert/unmapped bytes (e.g. 130/131); dumping the untouched factory gives the device's own bytes,
        # the right baseline for a transfer round-trip (everything the firmware models comes back byte for byte).
        _, facdump = run(exe, tmp, "fac", "100 syx $T/rq.syx\n4000 end\n", {"rq.syx": all64})
        fac = msgs(facdump)
        check(len(fac) == 256, f"the factory dump: 4 messages a program ({len(fac)})")
        # a different bank: each program one slot on (64 -> 1), so every slot changes
        alt = [renumber(m, (m[7] + 1) % 64) for m in fac]
        alt.sort(key=lambda m: m[7])
        # 1. a whole bank in, a dump of all 64 out: the same bytes
        out, dump = run(exe, tmp, "bank", f"100 syx $T/alt.syx\n9000 syx $T/rq.syx\n16000 end\n",
                        {"alt.syx": b"".join(alt), "rq.syx": all64})
        check(dump == b"".join(alt), f"bank in, dump out: the same {len(b''.join(alt))} bytes (got {len(dump)})")
        saves = [ln for ln in out.splitlines() if "saved" in ln]
        first = min((int(ln.split()[0]) for ln in saves if "blob" in ln), default=0)
        check(first > 100 + 30 * 255, f"flash waits for the transfer's end (first blob at {first} ms)")
        check(sum("blob" in ln for ln in saves) == 8 and sum("slot 0" in ln for ln in saves) == 1,
              "all 8 blobs and the perf slot written once")
        # 2. one targeted slot: performance 9 (program 10) only; the others dump as the factory's
        one = [renumber(m, 9) for m in alt if m[7] == 20]   # (program 21's of the alt bank into slot 10)
        out, dump = run(exe, tmp, "one", f"100 syx $T/one.syx\n2000 syx $T/rq.syx\n9000 end\n",
                        {"one.syx": b"".join(one), "rq.syx": all64})
        d = msgs(dump)
        exp = [m for m in fac]
        exp[36:40] = one
        check(d == exp, "a targeted slot: slot 10 the new one, the other 63 untouched")
        # 3. the temporary area: heard, not saved; a dump of it answers with 01 00 ..
        tmp_msgs = [bytes(bytearray(m[:6]) + bytes([0x01, 0x00]) + m[8:]) for m in alt if m[7] == 5]
        tmp_msgs = [dt1(list(m[6:10]), m[10:-2]) for m in tmp_msgs]
        out, dump = run(exe, tmp, "temp", f"100 syx $T/t.syx\n1000 syx $T/rq.syx\n5000 end\n",
                        {"t.syx": b"".join(tmp_msgs), "rq.syx": rq1([0x01, 0, 0, 0], [0, 0, 0x10, 0])})
        d = msgs(dump)
        check(d == tmp_msgs, "the temporary area: what plays comes back as it was sent")
        check("saved" not in out.replace("settings 0 saved", ""), "an audition writes nothing to flash")
        # 4. a bad checksum: refused, nothing written
        bad = bytearray(alt[1]); bad[-2] ^= 1
        out, dump = run(exe, tmp, "bad", f"100 syx $T/b.syx\n1000 syx $T/rq.syx\n4000 end\n",
                        {"b.syx": bytes(bad), "rq.syx": rq1([0x03, 0, 0, 0], [0, 1, 0, 0])})
        check(msgs(dump) == fac[0:4], "a bad checksum: refused (slot 1 as the factory's)")
        # 5. who is there (Kris 15 Nov, 2a): the Universal Device Inquiry, to all (7F) and to us (10h), answered
        # 7D "MV" "AN" and the version (APP_VER "xfer": no digits, 0.0.0); another device id: no answer
        ident = bytes([0xF0, 0x7E, 0x10, 0x06, 0x02, 0x7D, 0x4D, 0x56, 0x41, 0x4E, 0, 0, 0, 0, 0xF7])
        for dev in (0x7F, 0x10):
            _, dump = run(exe, tmp, f"id{dev:02x}", "100 syx $T/i.syx\n1000 end\n", {"i.syx": bytes([0xF0, 0x7E, dev, 0x06, 0x01, 0xF7])})
            check(dump == ident, f"the identity reply to device {dev:02X}h ({dump.hex()})")
        _, dump = run(exe, tmp, "idother", "100 syx $T/i.syx\n1000 end\n", {"i.syx": bytes([0xF0, 0x7E, 0x05, 0x06, 0x01, 0xF7])})
        check(dump == b"", "another device id: no answer")
        # 6. the settings, area 72 (Kris 19 Dec 2026, F2): a read is one DT1 (no link: nothing reported
        # after it); a write is held in range (FREEZE 5 -> 1, OUT GAIN 7 -> 2), heard, kept in flash 2 s on; linked,
        # a panel turn of REVERB is reported (01 00 72), and the page's own write is not echoed. From 29 Dec 2026 25
        # bytes: REVERB, OUT GAIN, ARP, ARP SYNC, PATCH VELO, TEMPO (two bytes), CLICK. A read of an older page asks
        # for 8, and gets them all
        DEF = [0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 2, 1, 64, 0, 127, 0, 0, 0, 0, 0, 120, 0, 80, 0, 80]
        rqs = rq1([0x01, 0, 0x72, 0], [0, 0, 0, 8])
        st_of = lambda m: list(m[10:-2]) if m[6:10] == bytes([1, 0, 0x72, 0]) else None
        _, dump = run(exe, tmp, "st0", "100 syx $T/r.syx\n2000 end\n", {"r.syx": rqs})
        d = msgs(dump)
        check(len(d) == 1 and st_of(d[0]) is not None and st_of(d[0]) == DEF,
              f"a settings read: one DT1 to 01 00 72, all 25 as they start ({[m.hex() for m in d]})")
        w = dt1([0x01, 0, 0x72, 0], [100, 10, 20, 30, 40, 50, 5, 7])
        out, dump = run(exe, tmp, "st1", "100 syx $T/w.syx\n500 syx $T/r.syx\n4000 end\n", {"w.syx": w, "r.syx": rqs})
        d = msgs(dump)
        check(len(d) == 1 and st_of(d[0]) == [100, 10, 20, 30, 40, 50, 1, 2] + DEF[8:],
              f"a settings write, held in range, reads back ({[st_of(m) for m in d]})")
        check(any("settings" in ln and "saved" in ln and int(ln.split()[0]) >= 2100 for ln in out.splitlines()),
              "the settings written are kept in flash (2 s after)")
        check(not any("blob" in ln for ln in out.splitlines()), "a settings write saves no program")
        link = rq1([0x01, 0, 0, 0], [0, 0, 0x10, 0])
        _, dump = run(exe, tmp, "st2", "100 syx $T/l.syx\n1000 enc 5 3\n2000 syx $T/w.syx\n3000 end\n",
                      {"l.syx": link, "w.syx": w})
        d = msgs(dump)
        reps = [st_of(m) for m in d[4:] if st_of(m) is not None]
        check(len(d) >= 5 and len(reps) == 1, f"linked: a REVERB turn on the panel is reported once, the page's write "
              f"is not echoed ({[m[6:10].hex() for m in d]})")
        _, dump = run(exe, tmp, "st3", "100 syx $T/r.syx\n1000 enc 5 3\n2000 end\n", {"r.syx": rqs})
        check(len(msgs(dump)) == 1, "a settings read does not link: a turn after it is not reported")
        # 7. the settings from 29 Dec: written at off, read back; what is out of range is held, TEMPO as a whole
        def wrote(name, *writes):
            files = {f"w{i}.syx": dt1([0x01, 0, 0x72, off], body) for i, (off, body) in enumerate(writes)}
            files["r.syx"] = rqs
            s = "".join(f"{100 + 50 * i} syx $T/w{i}.syx\n" for i in range(len(writes)))
            o, b = run(exe, tmp, name, s + "1500 syx $T/r.syx\n6000 end\n", files)
            m = [st_of(x) for x in msgs(b)]
            return o, m[0] if len(m) == 1 else None
        full = [1, 2, 3, 4, 5, 6, 1, 0, 1, 13, 9, 4, 127, 100, 0, 1, 1, 1, 1, 1, 112, 2, 127, 1, 0]
        _, got = wrote("sa", (0, full))
        check(got == full, f"all 25 written at once read back ({got})")
        _, got = wrote("sb", (8, [9, 99, 99, 0, 0, 127, 127, 9, 9, 9, 9]), (0x15, [9, 127, 9, 127]), (0x19, [1, 2, 3]))
        check(got == DEF[:8] + [1, 13, 9, 1, 1, 100, 127, 1, 1, 1, 1, 0, 120, 2, 127, 1, 127],
              f"the arp, SYNC, PATCH VELO and CLICK held in range, bytes past the last ignored ({got})")
        for name, writes, bpm in (("ta", [(0x13, [0, 127])], 127), ("tb", [(0x13, [0, 127]), (0x13, [1, 0])], 128),
                                  ("tc", [(0x13, [1, 5]), (0x14, [6])], 134), ("td", [(0x13, [0, 5])], 40),
                                  ("te", [(0x13, [127, 127])], 240), ("tf", [(0x13, [1, 112]), (0x13, [0])], 112),
                                  ("tg", [(0x13, [0, 90]), (0x07, [1])], 90)):
            _, got = wrote(name, *writes)
            check(got and (got[0x13] << 7 | got[0x14]) == bpm, f"TEMPO {writes}: {bpm} ({got and got[0x13:0x15]})")
        # PATCH VELO stays when another kept setting is turned after it (REVERB, HOME's knob 4)
        _, dump = run(exe, tmp, "pv", "100 syx $T/w.syx\n1000 enc 5 3\n2000 syx $T/r.syx\n3000 end\n",
                      {"w.syx": dt1([0x01, 0, 0x72, 0x12], [1]), "r.syx": rqs})
        got = st_of(msgs(dump)[-1])
        check(got[0x12] == 1 and got[:8] != DEF[:8], f"PATCH VELO stays after another setting's turn ({got})")
        # linked: a write to all of them is not echoed; the panel's ARP button is reported once, as byte 08
        _, dump = run(exe, tmp, "li", "100 syx $T/l.syx\n1000 syx $T/w.syx\n2000 end\n",
                      {"l.syx": link, "w.syx": dt1([0x01, 0, 0x72, 0], full)})
        check(len(msgs(dump)) == 4, f"linked: 25 written, nothing echoed ({len(msgs(dump))} messages)")
        # the flash: saved once for a change, not again for the same values, nor for one put back before the save
        n_saved = lambda o: sum("settings" in ln and "saved" in ln for ln in o.splitlines())
        base = n_saved(run(exe, tmp, "f0", "15000 end\n", {})[0])
        f = {"a.syx": dt1([0x01, 0, 0x72, 0x08], [1]), "b.syx": dt1([0x01, 0, 0x72, 0x08], [0])}
        same = n_saved(run(exe, tmp, "f1", "4000 syx $T/a.syx\n8000 syx $T/a.syx\n15000 end\n", f)[0])
        back = n_saved(run(exe, tmp, "f2", "4000 syx $T/a.syx\n4500 syx $T/b.syx\n15000 end\n", f)[0])
        check(same == base + 1, f"the same setting written twice: one save ({same - base})")
        check(back == base, f"a setting moved and put back: no save ({back - base})")
        # the factory dump for tests/library_test.js: the library page's adapter reads the firmware's own bytes
        out = ROOT / "build/unit/host_factory_dump.syx"
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(facdump)
    print(f"xfer_test: {checks} checks, {fails} failed")
    return fails != 0


if __name__ == "__main__":
    sys.exit(main())
