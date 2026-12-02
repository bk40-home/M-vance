#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""JT-80x0's Melodee schema and ranges from the firmware's parameter table (firmware/gen/mv_params.h, itself made by
tools/gen_params.py from the YAML). M5 of claude/jt80x0-melodee-module-proposal-2026-11-30.md (5a).
  melodee/jt_schema.h  every parameter the engine plays (the DROP ones left out), by section on pages of four, the
                       roles (HOME, MIDI CC, Stage's pictures). A parameter's id is its patch byte (permanent). Built
                       for the host only (mod_dump.c writes the SCHM chunk from it): none of it in the module's image.
  melodee/jt_ranges.h  each parameter's byte, size, range and centre, and the parameter at each byte: the module's
                       sanitiser (as mv_patch_sanitize, without the 4 KB table and its names) and its pget / pput.
How a value is shown: a plain or listed byte is a FIELD (MOD3_F_INT / MOD3_F_ENUM); a signed one (64 or 127 its zero)
and a two-byte one (0..254, the high byte first: the morph depths) are MOD3_SK_CALL, the module's pget / pput giving
value - centre; OSC2 RANGE is a list (-WIDE, -24 .. +24, +WIDE).
    python3 melodee/gen_schema.py      (melodee/build.sh runs it)"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SRC = ROOT / "firmware" / "gen" / "mv_params.h"
OUT_S = ROOT / "melodee" / "jt_schema.h"
OUT_R = ROOT / "melodee" / "jt_ranges.h"
SECTIONS = {"LFO1": "LFO1", "LFO2": "LFO2", "OSCC": "OSC COMMON", "PITCH": "PITCH", "PENV": "PITCH ENV", "OSC1": "OSC1",
            "OSC2": "OSC2", "FILT": "FILTER", "FENV": "FILTER ENV", "AMP": "AMP", "AENV": "AMP ENV", "FX": "EFFECTS",
            "VOICE": "VOICE", "CTRL": "CTRL MORPH", "VELO": "VELO MORPH"}
PAGE_SHORT = {"CTRL": "CTRL", "VELO": "VELO"}         # (a page title is 12 at most: CTRL 1 .. in the CTRL MORPH tab)
PAGE_FLAG = {"AENV": "MOD3_PG_ENV", "LFO1": "MOD3_PG_LFO", "LFO2": "MOD3_PG_LFO"}
SHORT = [("PITCH_ENVELOPE_DEPTH", "PENV DEPTH"), ("FILTER_ENV_DEPTH", "FENV DEPTH"), ("CROSS_MODULATION_DEPTH", "XMOD"), ("OSCILLATOR_BALANCE", "BALANCE"), ("PITCH_ENVELOPE", "PENV"),
         ("FILTER_ENV", "FENV"), ("AMP_ENV", "AENV"), ("CUTOFF_FREQ_KEY_FOLLOW", "KEY FOLLOW"),
         ("CUTOFF_FREQUENCY", "CUTOFF"), ("RESONANCE", "RESO"), ("TONE_CONTROL_", ""), ("MULTI_EFFECTS", "MFX"),
         ("PORTAMENTO", "PORTA"), ("FINE_WIDE", "FINE"), ("CONTROL", "CTRL"), ("ATTACK_TIME", "ATK"),
         ("DECAY_TIME", "DEC"), ("RELEASE_TIME", "REL"), ("SUSTAIN_LEVEL", "SUS"), ("FEEDBACK", "FBK"),
         ("DELAY", "DLY"), ("PITCH_", "PIT "), ("FILTER_", "FLT "), ("_DEPTH", ""), ("_", " ")]
ROLES = [("MOD3_R_HOME1", "MOD3_RF_PIC_FILTER", 41), ("MOD3_R_HOME2", "MOD3_RF_PIC_FILTER", 42),
         ("MOD3_R_HOME3", "0", 31), ("MOD3_R_HOME4", "0", 46),
         ("MOD3_R_CC_BRIGHT", "0", 41), ("MOD3_R_CC_RESO", "0", 42), ("MOD3_R_CC_ATK", "0", 54),
         ("MOD3_R_CC_DEC", "0", 55), ("MOD3_R_CC_REL", "0", 57), ("MOD3_R_CC_GLIDE", "0", 70),
         ("MOD3_R_CUTOFF", "0", 41), ("MOD3_R_RESO", "0", 42),
         ("MOD3_R_ENV_A", "MOD3_RF_PIC_ENV", 54), ("MOD3_R_ENV_D", "MOD3_RF_PIC_ENV", 55),
         ("MOD3_R_ENV_S", "MOD3_RF_PIC_ENV", 56), ("MOD3_R_ENV_R", "MOD3_RF_PIC_ENV", 57)]


def fail(msg):
    sys.exit("gen_schema: " + msg)


def c_str(s):
    return '"' + s.replace("\\", "\\\\").replace('"', '\\"') + '"'


def load():
    s = SRC.read_text()
    names = {m.group(1): re.findall(r'"([^"]*)"', m.group(2))
             for m in re.finditer(r"static const char \*const (MV_N_\w+)\[\] = \{(.*?)\};", s)}
    keys = {int(m.group(2)): m.group(1) for m in re.finditer(r"\bMV_P_(\w+) = (\d+),", s)}
    body = s[s.index("static const mv_param_t MV_PARAMS"):]
    body = body[:body.index("};")]
    rows = re.findall(r'\{(\d+), (\d), (\d+), (\d+), (\d+), (\d+), MV_D_(\w+), MV_SEC_(\w+), MV_ST_(\w+), (\d+), '
                      r'"([^"]*)", (\w+)\}', body)
    n = int(re.search(r"#define MV_NPARAMS (\d+)u", s).group(1))
    if len(rows) != n or len(keys) != n:
        fail(f"{len(rows)} rows, {len(keys)} names, MV_NPARAMS {n}")
    ps = []
    for i, r in enumerate(rows):
        off, size, mn, mx, df, ctr = (int(x) for x in r[:6])
        ps.append({"id": i, "off": off, "size": size, "min": mn, "max": mx, "def": df, "centre": ctr, "disp": r[6],
                   "sec": r[7], "status": r[8], "label": r[10], "names": names.get(r[11]) if r[11] != "0" else None,
                   "key": keys[i]})
    init = [int(x) for x in re.findall(r"\d+", s[s.index("MV_PATCH_INIT[248] = {"):].split("};")[0])[1:]]
    return ps, init


def label(p):
    """a column's label (<= 12): the morph depths' from their key, the rest the panel's"""
    if p["sec"] in ("CTRL", "VELO") and p["key"][:2] in ("C_", "V_"):
        k = p["key"][2:]
        for a, b in SHORT:
            k = k.replace(a, b)
        return k.strip()[:12]
    return p["label"][:12]


def long_name(p):
    k = p["key"][2:] if p["key"][:2] in ("C_", "V_") else p["key"]
    pre = {"CTRL": "CTRL ", "VELO": "VELO "}.get(p["sec"], "")
    return pre + k.replace("_", " ")


def main():
    ps, init = load()
    by_off = {p["off"]: p for p in ps}
    # ---- ranges (the image)
    at = [255] * 248
    for p in ps:
        at[p["off"]] = p["id"]
        if p["size"] == 2:
            at[p["off"] + 1] = 254                    # (the second byte of a pair)
    r = ["/* SPDX-License-Identifier: GPL-3.0-only */",
         "/* GENERATED by melodee/gen_schema.py from firmware/gen/mv_params.h: do not edit. Each parameter's byte, size",
         " * (2: 0..254 as two 7-bit bytes, the high one first), range and centre (its zero when shown signed), and the",
         " * parameter at each patch byte (255 none, 254 a pair's second byte). The module's sanitiser and pget / pput. */",
         "#pragma once",
         "#include <stdint.h>",
         f"#define JT_NPARAM {len(ps)}u",
         f"static const uint8_t JT_RANGE[{len(ps)}][5] = {{   /* byte, size, min, max, centre */"]
    for i in range(0, len(ps), 6):
        r.append("    " + " ".join(f"{{{p['off']}, {p['size']}, {p['min']}, {p['max']}, {p['centre']}}},"
                                   for p in ps[i:i + 6]))
    r += ["};", "static const uint8_t JT_AT[248] = {"]
    for i in range(0, 248, 24):
        r.append("    " + ", ".join(str(x) for x in at[i:i + 24]) + ",")
    r.append("};")
    OUT_R.write_text("\n".join(r) + "\n")
    # ---- the schema (the host)
    shown = [p for p in ps if p["status"] != "DROP"]
    par, enums = [], []
    for p in shown:
        call = p["size"] == 2 or p["disp"] in ("SIGNED", "CENT")
        if p["disp"] == "RANGE":                      # OSC2 RANGE: 0 = -WIDE, 50 = +WIDE, else value - 25 semitones
            nm = ["-WIDE"] + [f"{v - 25:+d}" if v != 25 else "0" for v in range(1, 50)] + ["+WIDE"]
            if p["min"] != 0 or p["max"] != 50:
                fail("OSC2 RANGE's range changed")
        else:
            nm = p["names"]
        if nm:
            if len(nm) != p["max"] - p["min"] + 1:
                fail(f"byte {p['off']}: {len(nm)} names for {p['min']}..{p['max']}")
            ename = f"JT_N{p['off']}"
            enums.append(f"static const char *const {ename}[] = {{{', '.join(c_str(x) for x in nm)}}};")
        else:
            ename = "0"
        lab, name = label(p), long_name(p)
        unit = c_str("c") if p["disp"] == "CENT" else "0"
        if call:
            c = p["centre"]
            par.append(f"    {{{p['off']}, MOD3_SK_CALL, MOD3_F_INT, {p['min'] - c}, {p['max'] - c}, {p['def'] - c}, "
                       f"{p['off']}, 0, 0, MOD3_SF_SIGNED, {c_str(lab)}, {c_str(name)}, 0, {unit}, 0, 0}},")
        else:
            fmt = "MOD3_F_ENUM" if nm else "MOD3_F_INT"
            par.append(f"    {{{p['off']}, MOD3_SK_FIELD, {fmt}, {p['min']}, {p['max']}, {p['def']}, {p['off']}, 0, 8, "
                       f"0, {c_str(lab)}, {c_str(name)}, {ename}, {unit}, 0, 0}},")
    pages = []
    for sec, title in SECTIONS.items():
        ids = [p["off"] for p in shown if p["sec"] == sec]
        chunks = [ids[i:i + 4] for i in range(0, len(ids), 4)]
        for k, ch in enumerate(chunks):
            t = title if len(chunks) == 1 else f"{PAGE_SHORT.get(sec, title)} {k + 1}"
            if len(t) > 12:
                fail(f"page title {t!r} is longer than 12 (mod_schema.h MOD_SCH_NAME)")
            col = ", ".join(str(x) for x in ch + [65535] * (4 - len(ch)))
            pages.append(f"    {{{c_str(t)}, MOD3_W_NONE, {PAGE_FLAG.get(sec, '0')}, {{{col}}}, 0, {{0, 0, 0, 0}}, 0, 0, "
                         f"{c_str(title)}}},")
    for _, _, i in ROLES:
        if i not in by_off:
            fail(f"a role names byte {i}, no parameter")
    s = ["/* SPDX-License-Identifier: GPL-3.0-only */",
         "/* GENERATED by melodee/gen_schema.py from firmware/gen/mv_params.h: do not edit. JT-80x0's schema (the SDK's",
         f" * mod_schema.h): its patch is the JP's 248 bytes, named by its first 16; {len(shown)} parameters (ids: their patch",
         f" * bytes, permanent) on {len(pages)} pages by section; the roles. Built for the host only (jt80x0_module.c). */",
         "#pragma once"] + enums + [
         f"static const mod_sch_param_src JT_SCH_PARAM[{len(par)}] = {{",
         "    /* id, kind, fmt, min, max, def, byte, shift, width, flags, label, name, names, unit, icon, flags2 */"] + par + [
         "};", f"static const mod_sch_page_src JT_SCH_PAGE[{len(pages)}] = {{",
         "    /* title, widget, flags, the four knobs' ids, ninst, istride, inames, wid, section */"] + pages + [
         "};", f"static const mod_sch_role_src JT_SCH_ROLE[{len(ROLES)}] = {{"] + \
        [f"    {{{a}, {b}, {i}, 0}}," for a, b, i in ROLES] + [
         "};",
         "static const mod_sch_src JT_SCHEMA = {",
         "    .patch = MV_PATCH_BYTES, .def = MV_PATCH_INIT, .store = MOD_SCH_STORE_NONE,",
         "    .flags = MOD_SCH_F_SNAME | MOD_SCH_F_NOEDIT,  /* a part's sound is its patch's name; no E1..E8 panel */",
         "    .abbr = \"JT\", .name = MV_NAME_OFF, .nlen = MV_NAME_LEN, .first = 1,   /* (picked: Pluck 01, not INIT) */",
         "    .utag = 'J', .pname = \"JP PATCH\", .wdef = MOD_SCH_NONE, .mmap = MOD_SCH_NONE,",
         "    .param = JT_SCH_PARAM, .nparam = sizeof JT_SCH_PARAM / sizeof *JT_SCH_PARAM,",
         "    .page = JT_SCH_PAGE, .npage = sizeof JT_SCH_PAGE / sizeof *JT_SCH_PAGE,",
         "    .role = JT_SCH_ROLE, .nrole = sizeof JT_SCH_ROLE / sizeof *JT_SCH_ROLE,",
         "};"]
    OUT_S.write_text("\n".join(s) + "\n")
    print(f"gen_schema: {OUT_S.relative_to(ROOT)}: {len(par)} parameters, {len(pages)} pages, {len(ROLES)} roles; "
          f"{OUT_R.relative_to(ROOT)}: {len(ps)} ranges")


if __name__ == "__main__":
    main()
