/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0's schema (the SDK's mod_schema.h): its patch is the JP's 248 bytes (firmware/gen/mv_params.h), named by its
 * own first 16. M2 (claude/jt80x0-melodee-module-proposal-2026-11-30.md) shows eight of its parameters on two pages;
 * M5 generates every parameter and page from tools/mvance-params.yaml.
 * A parameter's id is its patch byte and never changes (Motion, MIDI learn and stored sounds name it). Signed values
 * (64 = 0) show as their byte here, 0..127, until M5. */
static const mod_sch_param_src JT_SCH_PARAM[] = {   /* id, kind, fmt, min, max, def, byte, shift, width, flags, label, name */
    {17, MOD3_SK_FIELD, MOD3_F_INT, 0, 127, 64, 17, 0, 8, 0, "LFO RATE", "LFO1 RATE", 0, 0, 0, 0},
    {31, MOD3_SK_FIELD, MOD3_F_INT, 0, 127, 0, 31, 0, 8, 0, "SHAPE", "OSC1 CTRL1", 0, 0, 0, 0},
    {41, MOD3_SK_FIELD, MOD3_F_INT, 0, 127, 127, 41, 0, 8, 0, "CUTOFF", "FILTER CUTOFF", 0, 0, 0, 0},
    {42, MOD3_SK_FIELD, MOD3_F_INT, 0, 127, 0, 42, 0, 8, 0, "RESO", "FILTER RESONANCE", 0, 0, 0, 0},
    {44, MOD3_SK_FIELD, MOD3_F_INT, 0, 127, 64, 44, 0, 8, 0, "LFO>FLT", "FILTER LFO1 DEPTH", 0, 0, 0, 0},
    {46, MOD3_SK_FIELD, MOD3_F_INT, 0, 127, 64, 46, 0, 8, 0, "ENV DEP", "FILTER ENV DEPTH", 0, 0, 0, 0},
    {54, MOD3_SK_FIELD, MOD3_F_INT, 0, 127, 0, 54, 0, 8, 0, "ATTACK", "AMP ENV ATTACK", 0, 0, 0, 0},
    {57, MOD3_SK_FIELD, MOD3_F_INT, 0, 127, 40, 57, 0, 8, 0, "RELEASE", "AMP ENV RELEASE", 0, 0, 0, 0},
};
static const mod_sch_page_src JT_SCH_PAGE[] = {     /* title, widget, flags, the four knobs' ids */
    {"JT FILTER", MOD3_W_NONE, 0, {41, 42, 46, 31}, 0, {0, 0, 0, 0}, 0, 0, 0},
    {"JT LFO AMP", MOD3_W_NONE, 0, {17, 44, 54, 57}, 0, {0, 0, 0, 0}, 0, 0, 0},
};
static const mod_sch_role_src JT_SCH_ROLE[] = {
    {MOD3_R_HOME1, MOD3_RF_PIC_FILTER, 41, 0}, {MOD3_R_HOME2, MOD3_RF_PIC_FILTER, 42, 0},
    {MOD3_R_HOME3, 0, 31, 0}, {MOD3_R_HOME4, 0, 46, 0},
    {MOD3_R_CC_BRIGHT, 0, 41, 0}, {MOD3_R_CC_RESO, 0, 42, 0},   /* MIDI CC 74 / 71 */
    {MOD3_R_CC_ATK, 0, 54, 0}, {MOD3_R_CC_REL, 0, 57, 0},       /* MIDI CC 73 / 72 */
    {MOD3_R_CUTOFF, 0, 41, 0}, {MOD3_R_RESO, 0, 42, 0},         /* Stage's filter picture */
};
static const mod_sch_src JT_SCHEMA = {
    .patch = MV_PATCH_BYTES, .def = MV_PATCH_INIT, .store = MOD_SCH_STORE_NONE,
    .flags = MOD_SCH_F_SNAME | MOD_SCH_F_NOEDIT,  /* a part's sound is its patch's name; no E1..E8 panel */
    .abbr = "JT", .name = MV_NAME_OFF, .nlen = MV_NAME_LEN, .first = 1,   /* (picked: Pluck 01, not INIT) */
    .utag = 'J', .pname = "JP PATCH", .wdef = MOD_SCH_NONE, .mmap = MOD_SCH_NONE,
    .param = JT_SCH_PARAM, .nparam = sizeof JT_SCH_PARAM / sizeof *JT_SCH_PARAM,
    .page = JT_SCH_PAGE, .npage = sizeof JT_SCH_PAGE / sizeof *JT_SCH_PAGE,
    .role = JT_SCH_ROLE, .nrole = sizeof JT_SCH_ROLE / sizeof *JT_SCH_ROLE,
};
