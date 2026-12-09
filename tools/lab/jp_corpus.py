# SPDX-License-Identifier: GPL-3.0-only
"""Patch Lab, phase 0: read a folder of JP-8000 / JP-8080 sound sets into patch and performance records.

What it reads (by content, not by file extension):
  * raw SysEx (.syx, .j8k, ...): F0 .. F7 messages one after another
  * Standard MIDI Files (.mid): the SysEx events of every track
  * WinJPLib files: .pat (128 JP-8000 patches) and .pfm (64 JP-8000 performances)
  * .zip archives (standard library) and .rar archives (only if the `rarfile` package and an
    extractor it can use, such as unar, UnRAR or 7-Zip, are installed); members are read in memory

What it keeps: every Roland DT1 message for model 00 06 (JP-8000 / JP-8080), assembled by address:
  01 00 40..43 xx   temporary upper / lower patch
  02 bb pp xx       user patch bb * 64 + pp / 2 (the odd page pp holds bytes 128..)
  03 pp 00 xx       performance pp: common block (name 0..15, KEY MODE 0x10, SPLIT 0x11, BALANCE 0x13 ...)
  03 pp 08 xx       performance pp: second common block (JP-8080)
  03 pp 10/11 xx    performance pp: upper / lower part block
  01 00 00..43 xx   the temporary performance, the same layout
  03 pp 40..43 xx   performance pp: upper (40/41) / lower (42/43) patch
The address rules are the firmware's (firmware/src/mv_patch.c addr_offset, tools/mid2bank.c take_perf).

Nothing here changes a file. The model is told by the length that arrived: a JP-8000 patch is the
first 239 bytes of the JP-8080's 248.
"""
from __future__ import annotations

import hashlib
import io
import zipfile
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, Iterator, List, Optional, Tuple

PATCH_BYTES = 248           # bytes: a JP-8080 patch
JP8000_BYTES = 239          # bytes: a JP-8000 patch (the first 239 of the JP-8080's)
NAME_BYTES = 16             # bytes: the name at the start of a patch or performance
PANEL_END = 74              # byte offset: end of the panel parameters (74.. is the morph / velocity area)
PAT_HEADER = 128            # bytes: WinJPLib file header ("JP-8000 USER PATCH" / "... PERFORMANCE")
PFM_COMMON = 50             # bytes: WinJPLib performance block before its two patches
SMF_MAGIC = b"MThd"
ARCHIVE_EXT = {".zip", ".rar"}
SKIP_EXT = {".txt", ".pdf", ".mp3", ".exe", ".dmg", ".xls", ".rsrc", ".ds_store", ".jpg", ".png", ".doc", ".rtf"}


# --------------------------------------------------------------------------------------------- records
@dataclass
class Patch:
    """One patch as it was found. `data` holds the bytes that arrived, from offset 0 (239 or 248)."""
    source: str                 # file path (and "!member" inside an archive)
    kind: str                   # user | temp-upper | temp-lower | perf-upper | perf-lower | pat
    slot: int                   # user patch number 0..127, performance number, or WinJPLib index
    data: bytes
    holes: int = 0              # bytes inside `data` that no message wrote (a broken dump)
    flags: str = ""             # "bad-sum": a message had a wrong Roland checksum (a JP would refuse it)

    @property
    def model(self) -> str:
        return "JP-8080" if len(self.data) >= PATCH_BYTES else ("JP-8000" if len(self.data) >= JP8000_BYTES else "partial")

    @property
    def name(self) -> str:
        return bytes(b if 32 <= b < 127 else 32 for b in self.data[:NAME_BYTES]).decode("ascii").rstrip()

    def sha_all(self) -> str:
        """D0 identity: every byte that arrived, the name included."""
        return hashlib.sha1(self.data).hexdigest()[:16]

    def sha_sound(self) -> str:
        """D1 identity: the sound bytes only, the name (0..15) left out and only the 239 bytes both models
        share, so a JP-8000 dump and a JP-8080 dump of the same patch match."""
        return hashlib.sha1(self.data[NAME_BYTES:JP8000_BYTES]).hexdigest()[:16]

    def sha_panel(self) -> str:
        """D1p identity: the panel bytes only (16..73: LFOs, oscillators, filter, envelopes, amp, effects,
        voice). The morph / velocity bytes (74..238) are left out: the same patch saved by a JP-8000 and a
        JP-8080 librarian can differ there (found 9 Dec 2026 in the two Vengeance X-Plorations copies, bytes
        129..133), and they only sound with the mod controllers or velocity."""
        return hashlib.sha1(self.data[NAME_BYTES:PANEL_END]).hexdigest()[:16]


@dataclass
class Performance:
    source: str
    slot: int
    common: bytes = b""         # the common block as it arrived (name first)
    blocks: Dict[int, bytes] = field(default_factory=dict)  # 0x08 extra common, 0x10 upper / 0x11 lower part
    flags: str = ""
    upper: Optional[Patch] = None
    lower: Optional[Patch] = None

    @property
    def name(self) -> str:
        return bytes(b if 32 <= b < 127 else 32 for b in self.common[:NAME_BYTES]).decode("ascii").rstrip()


@dataclass
class FileReport:
    """What one file (or archive member) held: the phase 0 inventory row."""
    source: str
    form: str                   # syx | smf | winjplib-pat | winjplib-pfm | archive | unknown | skipped
    size: int
    messages: int = 0           # SysEx messages seen
    jp_dt1: int = 0             # of those, JP-8000/8080 DT1 that were read
    bad_sum: int = 0            # Roland checksum wrong (kept, and the record flagged "bad-sum")
    bad_frame: int = 0          # no F7, or data byte > 0x7F (message dropped)
    other: int = 0              # SysEx that is not a JP DT1 (other maker, other model, RQ1 ...)
    unused_addr: int = 0        # JP DT1 at an address that is not a patch or performance (system, motion ...)
    tail_moved: int = 0         # JP-8080 6-byte tails sent to the wrong offset, put back (see tail_misplaced)
    patches: List[Patch] = field(default_factory=list)
    perfs: List[Performance] = field(default_factory=list)
    note: str = ""


INIT_NAME = "INIT PATCH"
INIT_MAX_DIFF = 3           # panel bytes: a patch this close to the INIT sound is an INIT (see is_init)


def init_reference(patches) -> Optional[Patch]:
    """The INIT sound: the commonest panel among patches named INIT PATCH. Found from the corpus, not from
    M-vance's own INIT, which differs from the JP's in 15 panel bytes (checked 9 Dec 2026)."""
    from collections import Counter
    named = [p for p in patches if p.name.upper() == INIT_NAME]
    if not named:
        return None
    top = Counter(p.sha_panel() for p in named).most_common(1)[0][0]
    return next(p for p in named if p.sha_panel() == top)


def is_init(patch: Patch, ref: Optional[Patch]) -> bool:
    """True when the panel bytes are within INIT_MAX_DIFF of the INIT sound, whatever the name.
    The name alone is not enough: 900 different sounds in Kris's corpus are still called INIT PATCH (Seraphic
    Alpha Centauri, for one), and INIT copies are also called "Created By", "Lightfinger" and so on. The 1..3
    bytes allowed are what INIT copies differ by: OSC SHIFT (73), and delay time / feedback with the delay off."""
    if ref is None:
        return patch.name.upper() == INIT_NAME
    return sum(1 for i in range(NAME_BYTES, PANEL_END) if patch.data[i] != ref.data[i]) <= INIT_MAX_DIFF


def all_patches(reps) -> List[Patch]:
    """Every patch in a list of reports, performance layers included."""
    return [p for r in reps for p in r.patches + [x for pf in r.perfs for x in (pf.upper, pf.lower) if x]]


def folder_rank(rel: Path) -> int:
    """Source-set rank of a path relative to the sound-set folder, best first (phase 0 delivery, P1):
    0 a vendor folder, 1 _Freeware / _unreleased, 2 _unsorted/Trance, 3 _unsorted."""
    top = rel.parts[0] if rel.parts else ""
    if top == "_unsorted":
        return 2 if len(rel.parts) > 2 and rel.parts[1] == "Trance" else 3
    if top in ("_Freeware", "_unreleased"):
        return 1
    return 0


def preference(p: Patch) -> tuple:
    """Sort key choosing the copy that stands for a sound, best first (phase 0 delivery, P1): a good
    checksum, no misplaced tail, the full JP-8080 length, the folder rank, then the path and slot."""
    rel = Path(p.source.split("!")[0])
    return ("bad-sum" in p.flags, "tail-moved" in p.flags, len(p.data) < PATCH_BYTES, folder_rank(rel),
            str(rel).lower(), p.kind, p.slot)


def playable(data: bytes, init: bytes) -> bytes:
    """248 bytes an engine can play: a JP-8000 patch (239 bytes) completed the way the firmware completes it
    (mv_patch.c 143..149): the engine's INIT bytes for 239..247, with OCT CTRL (240) and both TABLE bytes
    (246, 247) at 0. init: the engine's INIT patch (Engine.init_patch())."""
    b = bytearray(init[:PATCH_BYTES])
    b[:len(data)] = data[:PATCH_BYTES]
    if len(data) < PATCH_BYTES:
        b[240] = 0
        b[246] = b[247] = 0
    return bytes(b)


def out_of_range(patch: Patch, params: List[dict]) -> List[int]:
    """Byte offsets whose value is outside the parameter's range (params: Engine.params() rows, with
    offset / size / min / max). Only bytes that arrived are checked. The firmware clamps these on import."""
    bad = []
    for q in params:
        o, n = q["offset"], q.get("size", 1)
        if o + n > len(patch.data) or o < NAME_BYTES:
            continue
        v = (patch.data[o] << 7 | patch.data[o + 1]) if n == 2 else patch.data[o]
        if not q["min"] <= v <= q["max"]:
            bad.append(o)
    return bad


# --------------------------------------------------------------------------------------------- byte sources
def roland_sum_ok(msg: bytes) -> bool:
    """Roland checksum over address + data: (address + data + sum) % 128 == 0."""
    return sum(msg[6:-1]) % 128 == 0


def split_syx(data: bytes) -> Iterator[Optional[bytes]]:
    """Raw SysEx stream -> each F0..F7 message. Yields None for an F0 with no closing F7."""
    i, n = 0, len(data)
    while i < n:
        if data[i] != 0xF0:
            i += 1
            continue
        j = data.find(b"\xF7", i + 1)
        if j < 0:
            yield None
            return
        yield data[i:j + 1]
        i = j + 1


def _vlq(b: bytes, i: int) -> Tuple[int, int]:
    """MIDI variable-length quantity at b[i] -> (value, next index)."""
    v = 0
    while True:
        c = b[i]
        i += 1
        v = (v << 7) | (c & 0x7F)
        if not c & 0x80:
            return v, i


def split_smf(data: bytes) -> Iterator[Optional[bytes]]:
    """Standard MIDI File -> each SysEx event as F0..F7. A message split over F0 + F7 continuation events
    is joined. Same walk as tools/mid2bank.c, with bounds checks so a damaged file ends cleanly."""
    n = len(data)
    i = 8 + int.from_bytes(data[4:8], "big")
    while i + 8 <= n and data[i:i + 4] == b"MTrk":
        end = min(n, i + 8 + int.from_bytes(data[i + 4:i + 8], "big"))
        j, rs, pending = i + 8, 0, b""
        try:
            while j < end:
                _, j = _vlq(data, j)                    # delta time (not needed)
                s = data[j]
                if s in (0xF0, 0xF7):
                    ln, j = _vlq(data, j + 1)
                    chunk = data[j:j + ln]
                    j += ln
                    pending = (b"\xF0" + chunk) if s == 0xF0 else pending + chunk
                    if pending.endswith(b"\xF7"):
                        yield pending
                        pending = b""
                elif s == 0xFF:                         # meta event
                    ln, j = _vlq(data, j + 2)
                    j += ln
                else:                                   # channel message, with running status
                    if s & 0x80:
                        rs, j = s, j + 1
                    j += 1 if (rs & 0xF0) in (0xC0, 0xD0) else 2
        except IndexError:
            pass                                        # truncated track: keep what was read
        if pending:
            yield None
        i = end


# --------------------------------------------------------------------------------------------- assembly
class _Slots:
    """Collects DT1 data by area. A write at offset 0 of an area that already holds data starts a new
    instance, so a file that sends the same address twice (two banks through one area) keeps both."""

    def __init__(self) -> None:
        self.buf: Dict[tuple, List[Tuple[bytearray, bytearray, set]]] = {}

    def write(self, key: tuple, off: int, data: bytes, size: int, flag: str = "") -> None:
        lst = self.buf.setdefault(key, [])
        if not lst or (off == 0 and any(lst[-1][1])):
            lst.append((bytearray(size), bytearray(size), set()))
        val, got, flags = lst[-1]
        if flag:
            flags.add(flag)
        for k, b in enumerate(data):
            if off + k < size:
                val[off + k] = b
                got[off + k] = 1

    def tail_misplaced(self, key: tuple, off: int, n: int) -> bool:
        """True for a JP-8080 patch's 6-byte tail (bytes 242..247) sent to offset 128 instead of 242: the
        current instance already holds bytes 0..241 (one 242-byte message) and nothing after. Found in 1600
        messages of Kris's corpus (9 Dec 2026), e.g. Vengeance X-Plorations Vol.1.mid: 02 00 01 00 + 6 bytes
        where the other files send 02 00 01 72. Written as sent, it lands on morph bytes 128..133."""
        lst = self.buf.get(key)
        if off != 128 or n != PATCH_BYTES - 242 or not lst:
            return False
        got = lst[-1][1]
        return all(got[:242]) and not any(got[242:])

    def items(self) -> Iterator[Tuple[tuple, int, bytes, int, str]]:
        """-> (key, instance, bytes 0..last written, holes inside that range, flags)"""
        for key, lst in self.buf.items():
            for inst, (val, got, flags) in enumerate(lst):
                last = max((k for k in range(len(got)) if got[k]), default=-1)
                yield (key, inst, bytes(val[:last + 1]), sum(1 for k in range(last + 1) if not got[k]),
                       ",".join(sorted(flags)))


def _patch_write(slots: _Slots, key: tuple, a2: int, a3: int, data: bytes, flag: str, rep: FileReport,
                 repair: bool) -> None:
    off = ((a2 & 1) << 7) | a3
    if repair and slots.tail_misplaced(key, off, len(data)):
        off = 242                                   # the tail's own place (see _Slots.tail_misplaced)
        flag = ",".join(f for f in (flag, "tail-moved") if f)
        rep.tail_moved += 1
    slots.write(key, off, data, PATCH_BYTES, flag)


def _take_dt1(msg: bytes, slots: _Slots, rep: FileReport, flag: str, repair: bool) -> None:
    a0, a1, a2, a3 = msg[6:10]
    data = msg[10:-2]
    if a0 == 0x02 and a1 <= 0x01:                                   # user patch
        _patch_write(slots, ("user", (a1 << 6) | (a2 >> 1), 0), a2, a3, data, flag, rep, repair)
    elif a0 in (0x01, 0x03) and a1 < 0x40 and 0x40 <= a2 <= 0x43:    # performance patch (01 00: temporary)
        _patch_write(slots, ("pp", a1 if a0 == 3 else -1, a2 >> 1 & 1), a2, a3, data, flag, rep, repair)
    elif a0 in (0x01, 0x03) and a1 < 0x40 and a2 in (0x00, 0x08, 0x10, 0x11):   # performance blocks
        slots.write(("pb" + str(a2), a1 if a0 == 3 else -1, 0), a3, data, 128, flag)
    else:
        rep.unused_addr += 1
        return
    rep.jp_dt1 += 1


def _read_messages(msgs: Iterator[Optional[bytes]], rep: FileReport, repair: bool) -> None:
    slots = _Slots()
    for m in msgs:
        rep.messages += 1
        if m is None:
            rep.bad_frame += 1
            continue
        if len(m) < 12 or m[1] != 0x41 or m[3] != 0x00 or m[4] != 0x06 or m[5] != 0x12:
            rep.other += 1
            continue
        if any(b > 0x7F for b in m[1:-1]):
            rep.bad_frame += 1
            continue
        flag = ""
        if not roland_sum_ok(m):                # kept: the data may be fine (a hand-edited dump); flagged
            rep.bad_sum += 1
            flag = "bad-sum"
        _take_dt1(m, slots, rep, flag, repair)
    _finish(slots, rep)


def _finish(slots: _Slots, rep: FileReport) -> None:
    """Turn the collected areas into Patch and Performance records."""
    perfs: Dict[Tuple[int, int], Performance] = {}

    def perf(slot: int, inst: int) -> Performance:
        return perfs.setdefault((slot, inst), Performance(rep.source, slot))

    for (area, slot, half), inst, data, holes, flags in slots.items():
        if area == "user":
            rep.patches.append(Patch(rep.source, "user", slot, data, holes, flags))
        elif area == "pp":
            p = Patch(rep.source, "perf-lower" if half else "perf-upper", slot, data, holes, flags)
            if half:
                perf(slot, inst).lower = p
            else:
                perf(slot, inst).upper = p
        else:                                   # "pb<n>": a performance block at area n
            pf = perf(slot, inst)
            blk = int(area[2:])
            if blk == 0:
                pf.common = data
            else:
                pf.blocks[blk] = data
            if flags:
                pf.flags = flags
    for k in sorted(perfs):
        pf = perfs[k]
        if pf.slot < 0 and not pf.common:       # a temporary patch on its own, not a performance
            for p in (pf.upper, pf.lower):
                if p is not None:
                    p.kind = "temp-" + p.kind.split("-")[1]
                    p.slot = k[1]
                    rep.patches.append(p)
        else:
            rep.perfs.append(pf)


def _read_winjplib(data: bytes, rep: FileReport) -> None:
    """WinJPLib .pat: 128-byte header + 128 x 239-byte JP-8000 patches.
    WinJPLib .pfm: 128-byte header + 64 x (50-byte performance block + upper 239 + lower 239).
    Layout found by the name positions in Kris's files (9 Dec 2026); the 50-byte block is kept raw."""
    body = data[PAT_HEADER:]
    if data[:18] == b"JP-8000 USER PATCH":
        rep.form = "winjplib-pat"
        for k in range(len(body) // JP8000_BYTES):
            rep.patches.append(Patch(rep.source, "pat", k, body[k * JP8000_BYTES:(k + 1) * JP8000_BYTES]))
    else:
        rep.form = "winjplib-pfm"
        step = PFM_COMMON + 2 * JP8000_BYTES
        for k in range(len(body) // step):
            blk = body[k * step:(k + 1) * step]
            pf = Performance(rep.source, k, common=blk[:PFM_COMMON])   # (only its name is read, for now)
            pf.upper = Patch(rep.source, "perf-upper", k, blk[PFM_COMMON:PFM_COMMON + JP8000_BYTES])
            pf.lower = Patch(rep.source, "perf-lower", k, blk[PFM_COMMON + JP8000_BYTES:])
            rep.perfs.append(pf)


# --------------------------------------------------------------------------------------------- files
def read_bytes(source: str, data: bytes, repair: bool = True) -> List[FileReport]:
    """One file's bytes -> one report (or one per member, for an archive). repair=False reads every message
    exactly where it is addressed (as the firmware does), for the cross-check in test_phase0.py."""
    ext = Path(source.split("!")[-1]).suffix.lower()
    if ext in ARCHIVE_EXT:
        return _read_archive(source, data, ext, repair)
    rep = FileReport(source, "unknown", len(data))
    if data[:4] == SMF_MAGIC:
        rep.form = "smf"
        _read_messages(split_smf(data), rep, repair)
    elif b"\xF0\x41" in data[:4096]:          # raw SysEx, perhaps after some leading junk
        rep.form = "syx"
        _read_messages(split_syx(data), rep, repair)
    elif data[:15] == b"JP-8000 USER PA" or data[:18] == b"JP-8000 USER PERFO":
        _read_winjplib(data, rep)
    elif ext in SKIP_EXT or Path(source).name.startswith("._"):
        rep.form = "skipped"
    elif not data.strip(b"\x00"):
        rep.note = "empty: every byte is 0"
    else:
        rep.note = "not SysEx, SMF or WinJPLib"
    return [rep]


def _read_archive(source: str, data: bytes, ext: str, repair: bool) -> List[FileReport]:
    out: List[FileReport] = []
    try:
        if ext == ".zip":
            arc = zipfile.ZipFile(io.BytesIO(data))
            members = [(i.filename, i) for i in arc.infolist() if not i.is_dir()]
            read = arc.read
        else:
            import rarfile                              # optional: pip install rarfile (+ unar / UnRAR / 7-Zip)
            arc = rarfile.RarFile(io.BytesIO(data))
            members = [(i.filename, i) for i in arc.infolist() if not i.is_dir()]
            read = arc.read
    except Exception as e:                              # missing package, extractor, or a damaged archive
        return [FileReport(source, "archive", len(data), note=f"not opened: {type(e).__name__}: {e}")]
    for name, info in members:
        if "__MACOSX" in name:
            continue
        try:
            out.extend(read_bytes(f"{source}!{name}", read(info), repair))
        except Exception as e:
            out.append(FileReport(f"{source}!{name}", "archive", 0, note=f"member not read: {type(e).__name__}: {e}"))
    return out


def read_tree(root: Path, repair: bool = True) -> List[FileReport]:
    """Every file under `root`, sorted by path, archives opened. macOS resource-fork litter is skipped."""
    reps: List[FileReport] = []
    for p in sorted(root.rglob("*")):
        if not p.is_file() or "__MACOSX" in p.parts:
            continue
        reps.extend(read_bytes(str(p.relative_to(root)), p.read_bytes(), repair))
    return reps
