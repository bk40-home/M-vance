/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance panel: implementation (pages, buttons, look and MIDI in mv_ui.h). */
#include "mv_ui.h"
#include "mv_build.h"                          /* MV_DEBUG: the DEBUG page (fm1-dock, 12 Nov) */
#if MV_UI_KIT
#include "mv_kit.h"                            /* kit_theme_name, KIT_NTHEME (GLOBAL 2/2) */
#endif

/* what a knob edits: a patch byte (JP offset 0..247), or one of these (from 0x100: never a patch byte) */
#define P_NONE 0xFFFFu                          /* a spare knob (decision 3: left empty) */
#define P_MIDICH 0x100u                         /* GLOBAL: settings, not patch bytes */
#define P_VOICES 0x101u
#define P_TEMPO 0x102u                          /* GLOBAL: the arp's tempo (BPM) */
#define P_LOCAL 0x103u                          /* MIDI (Kris 7 Nov, DAW use): LOCAL ON / OFF (mv_ui_t.midi bits) */
#define P_CLKSRC 0x104u                         /* MIDI 2/2: CLK IN AUTO / OFF / USB / TRS / BLE (Kris 14 Dec; was
                                                   CLOCK AUTO / INT, a bit of mv_ui_t.midi: now mv_ui_t.clkin) */
#define P_CLKOUT 0x105u                         /* MIDI: CLK OUT OFF / ON */
#define P_BT 0x106u                             /* MIDI: BLUETOOTH ON / OFF (Kris 19 Nov; LINKED shows a computer on it) */
#define IS_MIDI(p) ((p) == P_LOCAL || (p) == P_CLKOUT || (p) == P_BT)   /* the MIDI page's switches (mv_ui_t.midi bits) */
#define P_TOUCH 0x107u                          /* KEYS (Kris 22 Nov): TOUCH OFF / ON (fm1-kit fk_touch) */
#define P_VCURVE 0x108u                         /* KEYS: CURVE, the keys' velocity curve -5..+5 */
#define P_PSENS 0x109u                          /* KEYS: SENS, their pressure sensitivity -5..+5 */
#define P_PVELO 0x10Au                          /* KEYS: VELO SW OFF / PATCH (the patches' JP VELOCITY offsets) */
#define P_CHMODE 0x10Bu                         /* MIDI 1/2 (Kris 14 Dec, user feedback): CH MODE PERF / GLOBAL .. */
#define P_GCHLO 0x10Cu                          /* .. LO CH and UP CH, the locked channels (1..16, OFF) */
#define P_GCHUP 0x10Du
#define P_NOTEIN 0x10Eu                         /* MIDI 2/2: NOTE IN ALL / USB / TRS / BLE */
#define P_OUTG 0x10Fu                           /* GLOBAL 1/2: OUT GAIN 0 / +3 / +6 dB (Kris 18 Dec 2026; mv_engine_t.outg) */
#define IS_MIDI2(p) ((p) == P_CLKSRC || ((p) >= P_CHMODE && (p) <= P_NOTEIN))   /* the MIDI pages' others (mv_ui_t
                                                   chmode .. clkin, a byte each) */
#define P_RV 0x110u                             /* REVERB: P_RV + MV_RV_* (global settings, mv_reverb.h) */
#define P_ARP 0x120u                            /* ARP: P_ARP + MV_ARP_* (global settings, mv_arp.h) */
#define P_ARPSYNC 0x129u                        /* ARP 3/3: SYNC KEY / BEAT (Kris 29 Dec 2026; mv_engine_t.arpsync) */
#define P_SV 0x130u                             /* SAVE: P_SV + 0 TO, 1 CURSOR, 2 CHAR, 3 MODE */
#define P_PF 0x140u                             /* PERFORM: P_PF + MV_PF_* (the program's performance bytes) */
#define P_PANEL 0x150u                          /* PERFORM: PANEL, the part(s) the pages edit (the panel's own) */
#define P_DEBUG 0x160u                          /* DEBUG: marks the page (KNOB1: nothing; mvance.c draws it, mv_debug.c) */
#define P_LSYNC 0x170u                          /* LFO 3/3: LFO1 SYNC of the part PANEL edits (a performance byte,
                                                   MV_PF_SYNCUP / LO: Kris 5 Nov, on the LFO page) */
#define P_CSYNC 0x171u                          /* MULTI-FX: CHORUS SYNC RATE, UPPER's (MV_PF_CSYNUP: the FX are UPPER's,
                                                   like the FX bytes beside it; Kris 7 Nov, 6a) */
#define P_GLIDE 0x173u                          /* PLAY MODE 3/3: GLIDE MODE of the part PANEL edits (a performance
                                                   byte, MV_PF_GLIDE: Kris 14 Dec 2026, poly glide 3a) */
#define P_DSYNC 0x172u                          /* DELAY 2/2: DELAY SYNC, UPPER's (MV_PF_DSYNUP); TIME shows it while on */
#define P_SQ 0x180u                             /* SEQ: P_SQ + MV_SQ_* (global settings, mv_seq.h) */
#define P_SQLEN 0x190u                          /* SEQ: LENGTH of the selected track (PANEL's part; BOTH both) */
#define P_SQBAR 0x191u                          /* ROLL: the bar shown (marks the page: mvance.c draws it, mv_roll.c) */
#define P_SQPITCH 0x192u                        /* ROLL: the lowest row shown */
#define P_SQROOT 0x193u                         /* ROLL: TRANSPOSE's ROOT of the selected track (RAM, with its notes) */
#define P_SQE 0x194u                            /* SEQ EDIT (Kris 16 Dec): P_SQE + 0 CURSOR, 1 PITCH, 2 MOVE, 3 LENGTH
                                                   (relative: the caller's mv_sed_t, mv_sedit.h) */
#define P_LK 0x198u                             /* SEQ LINK (Kris 16 Dec): P_LK + 0 UP, 1 LO (clips), 2 TARGET, 3 ACTION */
#define P_CK 0x1D0u                             /* CLICK: P_CK + MV_CK_* (the metronome, global, mv_click.h: Kris 3 Dec) */
#define P_CL 0x1A0u                             /* CLIP: P_CL + 0 CLIP, 1 CURSOR, 2 CHAR, 3 MODE (the panel's own) */
#define P_PGMEM 0x1B2u                          /* GLOBAL 2/2: LAST PG OFF / ON, a section button opens on the page
                                                   last shown in it (Kris 18 Dec, default OFF; kept in flash) */
#define P_USB 0x1B3u                            /* GLOBAL 2/2: USBHOST OFF / ON (LINKED, NO MIDI), on fm1-base only (mvance.c
                                                   MV_USB_HOST); never kept */
#if defined(MV_USB_HOST) && MV_USB_HOST
#define P_USB_K P_USB
#else
#define P_USB_K P_NONE
#endif
#if MV_UI_KIT
#define P_THEME 0x1B0u                          /* GLOBAL 2/2 (the screen kit): THEME, COLOUR (the panel's, kept in flash) */
#define P_COLOUR 0x1B1u
#endif
#if BOARD_SMK37
#define P_FD 0x1C0u                             /* FADERS (the SMK-37, Kris 28 Nov, #6): P_FD + fader, what fader 1..4
                                                   of the bank shown edits (mv_ui_t.fad; mv_fader.h) */
#endif
#define TEMPO_MIN 40
#define TEMPO_MAX 240
#define IS_PATCH(p) ((p) < 0x100u)

typedef struct {
    const char *title;
    uint8_t btn;                                /* the section button (BTN_...) that reaches it */
    uint8_t sub, nsub;                          /* page sub+1 of nsub within the section (header "1/2") */
    uint16_t p[4];                              /* what each knob edits (a patch byte or P_...), left to right */
} ui_page_t;

static const ui_page_t PAGES[] = {
    {"HOME", BTN_HOME, 0, 1, {41, 42, 66, P_RV + MV_RV_LEVEL}},  /* home knobs (Kris 3 Nov): CUTOFF RESO, DELAY send, REVERB
                                                                   (the global LEVEL); drawn by mv_home.c */
    {"LFO", BTN_LFO, 0, 3, {16, 17, 18, 24}},                  /* LFO1 WAVE RATE FADE, LFO1 & ENV DEST */
    {"LFO", BTN_LFO, 1, 3, {19, 20, 25, 26}},                  /* LFO2 RATE, DEPTH SELECT, PITCH LFO1 / LFO2 */
    {"LFO", BTN_LFO, 2, 3, {P_LSYNC, P_NONE, P_NONE, P_NONE}}, /* LFO1 SYNC (the part's: a performance byte) */
    /* OSC 1 and OSC 2 line up (Kris 11 Dec 2026, warp stage 1): page 1 WAVE CTRL1 CTRL2 TABLE, page 2 WT's WARP AMOUNT
     * PHASE RAND (PHASE and RAND are the same two bytes on both: they start both WT oscillators); OSC 2's pitch page last */
    {"OSC 1", BTN_EDIT, 0, 2, {30, 31, 32, 246}},              /* WAVE CTRL1 CTRL2 TABLE (WT's bank, Kris 4 Dec) */
    {"OSC 1", BTN_EDIT, 1, 2, {236, 237, 241, 242}},           /* WT: WARP AMOUNT, PHASE RAND */
    {"OSC 2", BTN_EDIT, 0, 3, {33, 37, 38, 247}},              /* WAVE CTRL1 CTRL2 TABLE */
    {"OSC 2", BTN_EDIT, 1, 3, {238, 239, 241, 242}},           /* WT: WARP AMOUNT, PHASE RAND */
    {"OSC 2", BTN_EDIT, 2, 3, {35, 36, 34, P_NONE}},           /* RANGE FINE/WIDE SYNC (SYNC from page 1, Kris 11 Dec) */
    {"OSC COMMON", BTN_EDIT, 0, 1, {21, 22, 23, 73}},          /* RING X-MOD BALANCE SHIFT */
    {"PITCH ENV", BTN_ENV, 0, 1, {27, 28, 29, P_NONE}},        /* DEPTH ATTACK DECAY */
    {"FILTER", BTN_SEL, 0, 3, {39, 40, 41, 42}},               /* TYPE SLOPE CUTOFF RESO */
    {"FILTER", BTN_SEL, 1, 3, {43, 44, 45, 46}},               /* KEY FOLLOW, LFO1, LFO2, ENV DEPTH */
    {"FILTER", BTN_SEL, 2, 3, {240, P_NONE, P_NONE, P_NONE}},  /* OCT CTRL (JT-80x0's own, byte 240; Kris 2 Dec) */
    {"FILTER ENV", BTN_ENV, 0, 1, {47, 48, 49, 50}},           /* A D S R */
    {"AMP", BTN_SEL, 0, 1, {51, 52, 53, 58}},                  /* LEVEL, LFO1 (pan), LFO2, LFO1 MOD (pan mode) */
    {"AMP ENV", BTN_ENV, 0, 1, {54, 55, 56, 57}},              /* A D S R */
    {"TONE", BTN_FX, 0, 1, {59, 60, 245, P_NONE}},             /* BASS TREBLE, PATCH GAIN */
    {"MULTI-FX", BTN_FX, 0, 1, {61, 62, P_CSYNC, P_NONE}},     /* TYPE (12 = DISTORTION), LEVEL, CHORUS SYNC RATE */
    {"DELAY", BTN_FX, 0, 2, {63, 64, 65, 66}},                 /* TYPE TIME FEEDBACK LEVEL */
    {"DELAY", BTN_FX, 1, 2, {P_DSYNC, P_NONE, P_NONE, P_NONE}}, /* DELAY SYNC (Kris 7 Nov) */
    {"REVERB", BTN_FX, 0, 2, {P_RV + MV_RV_LEVEL, P_RV + MV_RV_SIZE, P_RV + MV_RV_HIDAMP, P_RV + MV_RV_LODAMP}},
    {"REVERB", BTN_FX, 1, 2, {P_RV + MV_RV_LOWPASS, P_RV + MV_RV_HIPASS, P_RV + MV_RV_FREEZE, P_NONE}},
    {"PLAY MODE", BTN_GLO, 0, 3, {71, 72, 69, 70}},            /* MONO LEGATO PORTA, PORTA TIME */
    {"PLAY MODE", BTN_GLO, 1, 3, {243, 244, 67, 68}},          /* UNISON, DETUNE, BEND UP / DOWN */
    {"PLAY MODE", BTN_GLO, 2, 3, {P_GLIDE, P_NONE, P_NONE, P_NONE}},   /* GLIDE MODE (the part's: a performance byte) */
#if MV_PARTS == 2                               /* (one part: no performance to set; mv_build.h) */
    {"PERFORM", BTN_GLO, 0, 2, {P_PF + MV_PF_MODE, P_PF + MV_PF_SPLIT, P_PF + MV_PF_BAL, P_PANEL}},   /* (Kris 3 Nov) */
    {"PERFORM", BTN_GLO, 1, 2, {P_PF + MV_PF_VSPLIT, P_PF + MV_PF_ARP, P_PF + MV_PF_CHLO, P_PF + MV_PF_CHUP}},
#endif
#if MV_UI_KIT
    {"GLOBAL", BTN_GLO, 0, 2, {P_MIDICH, P_VOICES, P_TEMPO, P_OUTG}},
    {"GLOBAL", BTN_GLO, 1, 2, {P_THEME, P_COLOUR, P_PGMEM, P_USB_K}},   /* the screen's look (Kris 14 Nov, plan 5a);
                                                   LAST PG (Kris 18 Dec) */
#else
    {"GLOBAL", BTN_GLO, 0, 2, {P_MIDICH, P_VOICES, P_TEMPO, P_OUTG}},
    {"GLOBAL", BTN_GLO, 1, 2, {P_PGMEM, P_USB_K, P_NONE, P_NONE}},   /* LAST PG (Kris 18 Dec) */
#endif
    {"MIDI", BTN_GLO, 0, 2, {P_CHMODE, P_GCHLO, P_GCHUP, P_LOCAL}},   /* the parts' channels, locked or the program's;
                                                   LOCAL (Kris 14 Dec, user feedback: two pages) */
    {"MIDI", BTN_GLO, 1, 2, {P_NOTEIN, P_CLKSRC, P_CLKOUT, P_BT}},   /* the ports, CLK OUT (Kris 7 Nov, DAW use),
                                                   BLUETOOTH (19 Nov) */
    {"KEYS", BTN_GLO, 0, 1, {P_TOUCH, P_VCURVE, P_PSENS, P_PVELO}},   /* velocity and pressure from the keys, the
                                                   patches' VELOCITY offsets (Kris 22 Nov) */
#if BOARD_SMK37
    {"FADERS", BTN_GLO, 0, 1, {P_FD + 0, P_FD + 1, P_FD + 2, P_FD + 3}},   /* the faders of the bank shown (FADER BANK
                                                   steps it): a knob a fader, through the pages' parameters (#6) */
#endif
#if MV_DEBUG
    {"DEBUG", BTN_GLO, 0, 1, {P_DEBUG, P_NONE, P_NONE, P_NONE}},   /* the meter and the status (Kris 3 Nov): the knobs
                                                                   do nothing here */
#endif
    {"ARP", BTN_ARP, 0, 3, {P_ARP + MV_ARP_MODE, P_ARP + MV_ARP_RATE, P_ARP + MV_ARP_OCT, P_ARP + MV_ARP_GATE}},
    {"ARP", BTN_ARP, 1, 3, {P_ARP + MV_ARP_HOLD, P_ARP + MV_ARP_SWING, P_ARP + MV_ARP_CHANCE, P_ARP + MV_ARP_ORDER}},
    {"ARP", BTN_ARP, 2, 3, {P_ARPSYNC, P_NONE, P_NONE, P_NONE}},   /* SYNC (Kris 29 Dec 2026) */
#if MV_SEQ
    {"SEQ", BTN_SEQ, 0, 6, {P_SQLEN, P_SQ + MV_SQ_QUANT, P_SQ + MV_SQ_MUTELO, P_SQ + MV_SQ_MUTEUP}},   /* (Kris 6 Nov) */
    {"SEQ", BTN_SEQ, 1, 6, {P_SQBAR, P_SQPITCH, P_SQ + MV_SQ_XPOSE, P_SQROOT}},   /* the piano roll (phase 2) */
    {"SEQ EDIT", BTN_SEQ, 2, 6, {P_SQE + 0, P_SQE + 1, P_SQE + 2, P_SQE + 3}},   /* the notes edited (Kris 16 Dec) */
    {"SEQ", BTN_SEQ, 3, 6, {P_CL + 0, P_CL + 1, P_CL + 2, P_CL + 3}},          /* the clips (phase 3) */
    {"SEQ LINK", BTN_SEQ, 4, 6, {P_LK + 0, P_LK + 1, P_LK + 2, P_LK + 3}},   /* the program's clips (Kris 16 Dec) */
    {"CLICK", BTN_SEQ, 5, 6, {P_CK + MV_CK_MODE, P_CK + MV_CK_LEVEL, P_CK + MV_CK_COUNT, P_CK + MV_CK_GDEPTH}},   /* the metronome
                                                   (Kris 3 Dec, B3) */
#endif
    {"SAVE", BTN_SAVE, 0, 1, {P_SV + 0, P_SV + 1, P_SV + 2, P_SV + 3}},
};
#define NPAGES (sizeof PAGES / sizeof PAGES[0])
/* HOME's knob labels (mv_home.c draws them; the dump gives them to the cheat sheet): the delay's LEVEL is its send,
 * the reverb's LEVEL the global one */
static const char *const HOME_LABEL[4] = {"CUTOFF", "RESO", "DELAY", "REVERB"};

/* the one panel (mv_ui_init): col_value reads the SAVE page's state from it */
static const mv_ui_t *ui_self;

#if BOARD_SMK37
/* ---- the faders' parameters (#6): any patch byte or reverb setting on the pages (not the name, not HOME's
 * copies), in page order, each once. The list is walked, not kept (a knob turn on FADERS: about 120 entries) */
static int fd_ok(uint32_t p) { return (IS_PATCH(p) && p >= 16u) || (p >= P_RV && p < P_RV + MV_RV_N); }
static uint32_t fd_nth(int32_t i)               /* the i-th one (0-based), P_NONE past the end */
{
    uint32_t j, c, jj, cc;
    int32_t n = 0;
    for (j = 1; j < NPAGES; j++)
        for (c = 0; c < 4u; c++) {
            const uint32_t p = PAGES[j].p[c];
            int seen = 0;
            if (!fd_ok(p)) continue;
            for (jj = 1; jj <= j && !seen; jj++)
                for (cc = 0; cc < (jj == j ? c : 4u); cc++) if (PAGES[jj].p[cc] == p) { seen = 1; break; }
            if (seen) continue;
            if (n++ == i) return p;
        }
    return P_NONE;
}
static int32_t fd_index(uint32_t p)             /* p's place in the list (-1: nothing, or not in it) */
{
    int32_t i;
    uint32_t q;
    if (!fd_ok(p)) return -1;
    for (i = 0; (q = fd_nth(i)) != P_NONE; i++) if (q == p) return i;
    return -1;
}
static uint32_t fd_p_of(uint32_t c)             /* a stored code as a P_ value */
{
    if (c >= MV_FD_RV && c < MV_FD_RV + MV_RV_N) return P_RV + (c - MV_FD_RV);
    return c >= 16u && c < MV_FD_RV ? c : P_NONE;
}
static uint32_t fd_code_of(uint32_t p) { return p >= P_RV && p < P_RV + MV_RV_N ? MV_FD_RV + (p - P_RV) : p == P_NONE ? MV_FD_EMPTY : p; }
int mv_ui_fd_code_ok(uint32_t c) { return c == 0u || c == MV_FD_EMPTY || fd_index(fd_p_of(c)) >= 0; }
uint32_t mv_ui_fd_param(const mv_ui_t *u, uint32_t f) { return fd_p_of(mv_fd_code(u->fad, u->fbank, f)); }
#endif
static uint32_t page_of(uint32_t b);

/* the part a patch byte is edited in (PANEL, Kris 3 Nov): LOWER only when the panel says so and the program is
 * layered; TONE / MULTI-FX / DELAY (bytes 59..66) always UPPER's, the one chain's. both: also the other part */
static int fx_byte(uint32_t p) { return p >= 59u && p <= 66u; }
static uint32_t ui_part(const mv_engine_t *e, uint32_t p, int *both)
{
    uint32_t panel = ui_self ? ui_self->panel : MV_UI_UPPER;
    *both = 0;
    if (e->perf[MV_PF_MODE] == MV_KEY_SINGLE || fx_byte(p)) return MV_PART_UP;
    if (panel == MV_UI_BOTH) { *both = 1; return MV_PART_UP; }
    return panel == MV_UI_LOWER ? MV_PART_LO : MV_PART_UP;
}
/* CLIP: the name to edit from the clip chosen: its own, or CLIPnn when it is empty */
static void clip_name_from(mv_ui_t *u)
{
    uint32_t i, k = u->cl_sel;
    if (k >= MV_CLIP_N) return;                 /* (a factory clip: its own name shows; the edited one is kept) */
    if (u->clips && u->clips->dir[k].used) {
        for (i = 0; i < MV_CLIP_NAME; i++) u->cl_name[i] = u->clips->dir[k].name[i];
        return;
    }
    for (i = 0; i < 4u; i++) u->cl_name[i] = "CLIP"[i];
    u->cl_name[4] = (char)('0' + (k + 1u) / 10u); u->cl_name[5] = (char)('0' + (k + 1u) % 10u);
}

uint32_t mv_ui_track(const mv_ui_t *u, const mv_engine_t *e)
{
    return e->perf[MV_PF_MODE] != MV_KEY_SINGLE && u->panel == MV_UI_LOWER ? MV_PART_LO : MV_PART_UP;
}
static const mv_patch_t *ui_patch(const mv_engine_t *e, uint32_t p)   /* what a column shows */
{
    int both;
    return ui_part(e, p, &both) == MV_PART_LO ? &e->lower : &e->patch;
}

/* the section buttons (a list: the board's button ids differ, FM-1 0..13, SMK-37 0..17) */
static const uint8_t SECTION_BTN[6] = {BTN_LFO, BTN_EDIT, BTN_ENV, BTN_SEL, BTN_FX, BTN_GLO};
static const char *const SECTION_NAME[6] = {"LFO", "EDIT", "ENV", "SEL", "FX", "GLO"};

static const char *btn_name(uint32_t b)
{
    uint32_t i;
    for (i = 0; i < 6u; i++) if (SECTION_BTN[i] == b) return SECTION_NAME[i];
    return b == BTN_ARP ? "ARP" : b == BTN_SAVE ? "SAVE" : b == BTN_HOME ? "HOME" : b == BTN_SEQ ? "SEQ" : "";
}

/* ---- what a column shows */

/* the label: OSC CTRL1 / CTRL2 take the wave's own names (the JE-8086's), a few read better spelled out than the
 * table's 7-character forms, the rest are the table's (mv_params.h) */
static const char *col_label(const mv_engine_t *e, uint32_t p)
{
    /* (then JT-80x0's: SINE, OSC1 7 / OSC2 4: no shape, CTRL1 / CTRL2 unused; WT, OSC1 8 / OSC2 5: SCAN, LFO1 -> SCAN;
     * AJSAW, OSC1 9: PW/PWM, PWM RATE (the Alpha Juno's own PWM LFO; 0: PW/PWM is the width), Kris 11 Dec; HYPERSAW, OSC1 10:
     * SPREAD, DENSITY, Kris 11 Dec) */
    static const char *const C1A[11] = {"DETUNE", "OFFSET", "CUTOFF", "HARMON", "PW", "SHAPE", "SHAPE", "-", "SCAN", "PW/PWM",
                                        "SPREAD"};
    static const char *const C1B[11] = {"MIX", "LFO1", "RESO", "FEEDBK", "PWM", "LFO1", "LFO1", "-", "LFO1", "RATE", "DENSITY"};
    static const char *const C2A[6] = {"PW", "SHAPE", "SHAPE", "CUTOFF", "-", "SCAN"};
    static const char *const C2B[6] = {"PWM", "LFO1", "LFO1", "RESO", "-", "LFO1"};
    const uint8_t *b = ui_patch(e, p)->b;
    switch (p) {
    case P_PF + MV_PF_MODE: return "MODE";
    case P_PF + MV_PF_SPLIT: return "SPLIT";
    case P_PF + MV_PF_BAL: return "BALANCE";
    case P_PF + MV_PF_VSPLIT: return "VOICES";
    case P_PF + MV_PF_ARP: return "ARP";
    case P_PF + MV_PF_CHLO: return "CH LO";
    case P_PF + MV_PF_CHUP: return "CH UP";
    case P_PANEL: return "PANEL";
    case P_LSYNC: return "SYNC 1";
    case P_GLIDE: return "GLIDE";
    case P_CSYNC: case P_DSYNC: return "SYNC";
    case P_MIDICH: return "MIDI CH";
    case P_VOICES: return "VOICES";
    case P_RV + MV_RV_LEVEL: return "LEVEL";
    case P_RV + MV_RV_SIZE: return "SIZE";
    case P_RV + MV_RV_HIDAMP: return "HI DAMP";
    case P_RV + MV_RV_LODAMP: return "LO DAMP";
    case P_RV + MV_RV_LOWPASS: return "LOWPASS";
    case P_RV + MV_RV_HIPASS: return "HIPASS";
    case P_RV + MV_RV_FREEZE: return "FREEZE";
    case P_TEMPO: return "TEMPO";
    case P_OUTG: return "OUTGAIN";
    case P_LOCAL: return "LOCAL";
    case P_CLKSRC: return "CLK IN";
    case P_CHMODE: return "CH MODE";
    case P_GCHLO: return "LO CH";
    case P_GCHUP: return "UP CH";
    case P_NOTEIN: return "NOTE IN";
    case P_CLKOUT: return "CLK OUT";
    case P_BT: return "BT MIDI";
    case P_TOUCH: return "TOUCH";
    case P_VCURVE: return "CURVE";
    case P_PSENS: return "SENS";
    case P_PVELO: return "VELO SW";
    case P_PGMEM: return "LAST PG";
#if defined(MV_USB_HOST) && MV_USB_HOST
    case P_USB: return "USBHOST";
#endif
    case P_SV + 0: return "TO";
    case P_SV + 1: return "CURSOR";
    case P_SV + 2: return "CHAR";
    case P_SV + 3: return "MODE";
    case P_ARP + MV_ARP_MODE: return "MODE";
    case P_ARP + MV_ARP_RATE: return "RATE";
    case P_ARP + MV_ARP_OCT: return "OCTAVE";
    case P_ARP + MV_ARP_GATE: return "GATE";
    case P_ARP + MV_ARP_HOLD: return "HOLD";
    case P_ARP + MV_ARP_SWING: return "SWING";
    case P_ARP + MV_ARP_CHANCE: return "CHANCE";
    case P_ARP + MV_ARP_ORDER: return "ORDER";
    case P_ARPSYNC: return "SYNC";
    case P_SQLEN: return "LENGTH";
    case P_SQ + MV_SQ_QUANT: return "QUANT";
    case P_SQ + MV_SQ_MUTELO: return "MUTE L";
    case P_SQ + MV_SQ_MUTEUP: return "MUTE U";
    case P_SQBAR: return "BAR";
    case P_SQPITCH: return "PITCH";
    case P_SQ + MV_SQ_XPOSE: return "TRANSP";
    case P_SQROOT: return "ROOT";
    case P_SQE + 0: return "CURSOR";
    case P_SQE + 1: return "PITCH";
    case P_SQE + 2: return "MOVE";
    case P_SQE + 3: return "LENGTH";
    case P_LK + 0: return "UPPER";
    case P_LK + 1: return "LOWER";
    case P_LK + 2: return "TARGET";
    case P_LK + 3: return "ACTION";
    case P_CK + MV_CK_MODE: return "CLICK";
    case P_CK + MV_CK_LEVEL: return "LEVEL";
    case P_CK + MV_CK_COUNT: return "COUNT";
    case P_CK + MV_CK_GDEPTH: return "GDEPTH";
    case P_CL + 0: return "CLIP";
    case P_CL + 1: return "CURSOR";
    case P_CL + 2: return "CHAR";
    case P_CL + 3: return "MODE";
#if BOARD_SMK37
    case P_FD + 0: return "FADER 1";
    case P_FD + 1: return "FADER 2";
    case P_FD + 2: return "FADER 3";
    case P_FD + 3: return "FADER 4";
#endif
#if MV_UI_KIT
    case P_THEME: return "THEME";
    case P_COLOUR: return "COLOUR";
#endif
    case 31: return C1A[b[30] < 11u ? b[30] : 5u];
    case 32: return C1B[b[30] < 11u ? b[30] : 5u];
    case 37: return C2A[b[33] < 6u ? b[33] : 1u];
    case 38: return C2B[b[33] < 6u ? b[33] : 1u];
    case 16: case 19: return p == 16u ? "WAVE" : "RATE 2";
    case 17: return "RATE 1";
    case 20: return "DEPTH>";
    case 22: return "X-MOD";
    case 24: return "DEST";
    case 25: return "P.LFO1";
    case 26: return "P.LFO2";
    case 43: return "KEY FLW";
    case 46: return "ENV DEP";
    case 58: return "PAN";
    case 67: return "BEND +";
    case 68: return "BEND -";
    case 70: return "TIME";
    case 244: return "DETUNE";
    default: return IS_PATCH(p) ? MV_PARAMS[MV_PARAM_AT[p]].label : "";
    }
}

/* short names for the choices (7 characters or fewer: one column); 0 = a number. The table's own lists
 * (MV_N_...) are for SysEx / logs and longer than a column */
/* a WT column in use (else "-", as CTRL's): TABLE, WARP, AMOUNT (OSC1 246 236 237, OSC2 247 238 239) while its
 * oscillator's WAVE is WT; PHASE (241) while either is; RAND (242) while either is and PHASE is not FREE. Any other
 * column: 1 */
static int wt_table_on(const mv_engine_t *e, uint32_t p)
{
    const uint8_t *b;
    uint32_t t1, t2;
    if (p != 246u && p != 247u && !(p >= 236u && p <= 239u) && p != 241u && p != 242u) return 1;
    b = ui_patch(e, p)->b;
    t1 = b[30] == MV_OSC1_WT; t2 = b[33] == MV_OSC2_WT;
    if (p == 246u || p == 236u || p == 237u) return (int)t1;
    if (p == 247u || p == 238u || p == 239u) return (int)t2;
    return (t1 || t2) && (p == 241u || b[241] != 0u);
}

/* hiding what is not in use (Kris 19 Dec 2026: claude/jt80x0-hide-unused-items-proposal-2026-12-19.md, 1a 2a 3a 4a).
 * col_p: a column as shown: a WT column off its WT is no column (no label, no knob, its knob dead: 2a); else the
 * table's. page_on: a page whose first column is no column is not stepped to (OSC 1 2/2, OSC 2 2/3 off WT: 1a); one
 * already shown stays until it is left (4a). page_sub: a page's place among its group's pages shown, and their count
 * (the header's "1/2": 3a); a group is the table's run of pages sub 0..nsub-1, the page itself always counted */
static uint32_t col_p(const mv_engine_t *e, const ui_page_t *pg, uint32_t k)
{
    const uint32_t p = pg->p[k];
    return IS_PATCH(p) && !wt_table_on(e, p) ? P_NONE : p;
}
static int page_on(const mv_engine_t *e, uint32_t i)
{
    return i < NPAGES && (PAGES[i].p[0] == P_NONE || col_p(e, &PAGES[i], 0) != P_NONE);
}
static uint32_t page_sub(const mv_engine_t *e, const ui_page_t *pg, uint32_t *n)
{
    const uint32_t pi = (uint32_t)(pg - PAGES), s = pi - pg->sub;
    uint32_t j, i = 0;
    *n = 0;
    for (j = s; j < s + pg->nsub && j < NPAGES; j++)
        if (j == pi || page_on(e, j)) { if (j == pi) i = *n; (*n)++; }
    return i;
}

static const char *choice_name(uint32_t p, uint32_t v)
{
    static const char *const OFFON[2] = {"OFF", "ON"};
    static const char *const LW[4] = {"TRI", "SAW", "SQR", "RANDOM"};
    static const char *const DEST[3] = {"OSC1+2", "OSC2", "X-MOD"};
    static const char *const DSEL[3] = {"PITCH", "FILTER", "AMP"};
    static const char *const W1[11] = {"SSAW", "TRIMOD", "NOISE", "FBK", "SQR", "SAW", "TRI", "SINE", "WT", "AJSAW",
                                       "HYPSAW"};
    static const char *const W2[6] = {"SQR", "SAW", "TRI", "NOISE", "SINE", "WT"};   /* (SINE, WT: JT-80x0's) */
    static const char *const FT[7] = {"HPF", "BPF", "LPF", "SH-101", "MOOG", "DIODE", "MS-20"};   /* 3..6: JT-80x0's
                                                                                  * own (mv_fltx.h) */
    static const char *const SL[2] = {"-12", "-24"};
    static const char *const PAN[3] = {"OFF", "AUTO", "MANUAL"};
    static const char *const GAIN[3] = {"0dB", "+6dB", "+12dB"};
    static const char *const MFX[13] = {"SC SLW", "SC MID", "SC FST", "SC CLR", "FL SLOW", "FL DEEP", "FL FAST",
                                        "DEEP PH", "JET PH", "TWIST", "FREEZE1", "FREEZE2", "DIST"};
    static const char *const DLY[5] = {"PAN L>R", "PAN R>L", "PAN SHT", "MONO S", "MONO L"};
    static const char *const AMODE[MV_AM_N] = {"UP", "DN", "UPDN", "RND", "ORD", "REPEAT", "DNUP", "UP+8", "CONV",
                                               "DIVG", "PINKY", "THUMB", "WALK", "CHORD"};   /* (Skiff's N_AMODE) */
    static const char *const ARATE[MV_ARP_NRATE] = {"1/4", "1/8", "1/16", "1/32", "8T", "16T", "1/2", "1/1", "2BAR",
                                                    "4BAR"};                                   /* (Skiff's N_DIV) */
    static const char *const AORDER[2] = {"NOTE", "PLAYED"};
    static const char *const ASYNC[2] = {"KEY", "BEAT"};
    static const char *const SVMODE[4] = {"WRITE", "SWAP", "FACTORY", "INIT"};
    static const char *const KMODE[3] = {"SINGLE", "DUAL", "SPLIT"};
    static const char *const PANEL[3] = {"UPPER", "LOWER", "BOTH"};
    static const char *const ARPP[4] = {"AUTO", "UPPER", "LOWER", "BOTH"};
    static const char *const SQQ[MV_SQQ_N] = {"OFF", "1/16", "1/8", "1/16T", "1/8T"};
    static const char *const SQX[MV_SQX_N] = {"OFF", "LOWER", "UPPER", "BOTH"};   /* TRANSPOSE: its tracks */
    static const char *const CLM[2] = {"LOAD", "SAVE"};
    static const char *const CKM[MV_CKM_N] = {"OFF", "REC", "ON"};   /* CLICK: never, recording, running */
    static const char *const CKC[2] = {"OFF", "1 BAR"};             /* COUNT-IN */
    static const char *const CSRC[MV_CLK_N] = {"AUTO", "OFF", "USB", "TRS", "BLE"};   /* CLK IN (mv_ui.h MV_CLK_*) */
    static const char *const NIN[MV_IN_N] = {"ALL", "USB", "TRS", "BLE"};             /* NOTE IN (MV_IN_*) */
    static const char *const OUTG[MV_OUTG_N] = {"0dB", "+3dB", "+6dB"};                   /* OUT GAIN (MV_OUTG_*) */
    static const char *const CHM[2] = {"PERF", "GLOBAL"};                            /* CH MODE (MV_CHM_*) */
    static const char *const GLIDE[MV_GLIDE_N] = {"LAST", "CHORD"};   /* GLIDE MODE */
    static const char *const LKT[MV_LT_N] = {"OWN", "UP>BOTH", "LO>BOTH"};   /* SEQ LINK's TARGET */
    static const char *const SYNC[MV_CSYNC_N] = {"OFF", "1/16", "1/8T", "1/16.", "1/8", "1/4T", "1/8.", "1/4",
                                                 "1/2T", "1/4.", "1/2", "1/1T", "1/2.", "1/1", "2/1T", "1/1.",
                                                 "2/1", "3 MEAS", "4 MEAS", "5 MEAS", "6 MEAS", "7 MEAS",
                                                 "8 MEAS", "LFO1"};   /* (the JE's lFO1Sync, short: . = dotted; DELAY
                                                   SYNC is its first MV_DSYNC_N, CHORUS SYNC RATE all of it) */
    switch (p) {
    case 16: return LW[v & 3u];
    case 20: return DSEL[v < 3u ? v : 0u];
    case 24: return DEST[v < 3u ? v : 0u];
    case 30: return W1[v < 11u ? v : 0u];
    case 246: case 247:                         /* TABLE: the bank's name (tools/wt/wt.txt) */
    case 236: case 238: case 241: {             /* WT's WARP, PHASE (FREE, 0 .. 357): the table's names (Kris 11 Dec) */
        const mv_param_t *d = &MV_PARAMS[MV_PARAM_AT[p]];
        return d->names[v <= (uint32_t)d->max ? v : 0u];
    }
    case 33: return W2[v < 7u ? v : 0u];
    case 39: return FT[v < 7u ? v : 2u];
    case 40: return SL[v & 1u];
    case 58: return PAN[v < 3u ? v : 0u];
    case 245: return GAIN[v < 3u ? v : 0u];
    case 61: return MFX[v < 13u ? v : 0u];
    case 63: return DLY[v < 5u ? v : 0u];
    case 21: case 34: case 69: case 71: case 72: case 243: case P_RV + MV_RV_FREEZE: case P_ARP + MV_ARP_HOLD:
    case P_SQ + MV_SQ_MUTELO: case P_SQ + MV_SQ_MUTEUP:
        return OFFON[v & 1u];
    case P_SQ + MV_SQ_QUANT: return SQQ[v < MV_SQQ_N ? v : MV_SQQ_16];
    case P_SQ + MV_SQ_XPOSE: return SQX[v < MV_SQX_N ? v : 0u];
    case P_CL + 3: return CLM[v & 1u];
    case P_CK + MV_CK_MODE: return CKM[v < MV_CKM_N ? v : 0u];
    case P_CK + MV_CK_COUNT: return CKC[v & 1u];
    case P_LOCAL: return OFFON[v & 1u];         /* (v: midi_bit's, 1 ON; the bit kept is LOCAL OFF) */
    case P_CLKSRC: return CSRC[v < MV_CLK_N ? v : 0u];
    case P_NOTEIN: return NIN[v < MV_IN_N ? v : 0u];
    case P_CHMODE: return CHM[v & 1u];
    case P_CLKOUT: return OFFON[v & 1u];
    case P_BT: return OFFON[v & 1u];            /* (v: midi_bit's, 1 ON; the bit kept is BLUETOOTH OFF) */
    case P_TOUCH: return OFFON[v & 1u];
    case P_PGMEM: return OFFON[v & 1u];
    case P_PVELO: return v & 1u ? "PATCH" : "OFF";   /* (PATCH: each patch's own VELO SW decides) */
    case P_OUTG: return OUTG[v < MV_OUTG_N ? v : MV_OUTG_0DB];
    case P_ARP + MV_ARP_MODE: return AMODE[v < MV_AM_N ? v : 0u];
    case P_ARP + MV_ARP_RATE: return ARATE[v < MV_ARP_NRATE ? v : 2u];
    case P_ARP + MV_ARP_ORDER: return AORDER[v & 1u];
    case P_ARPSYNC: return ASYNC[v & 1u];
    case P_SV + 3: return SVMODE[v < 4u ? v : 0u];
    case P_PF + MV_PF_MODE: return KMODE[v < 3u ? v : 0u];
    case P_PF + MV_PF_VSPLIT: {                 /* LOWER + UPPER of the voices there are now (mv_vsplit_lo) */
        static char vsp[8];
        const uint32_t n = mv_nv_avail(), lo = mv_vsplit_lo(v < 7u ? v : 3u, n);
        char *q = vsp;
        if (lo > 9u) *q++ = (char)('0' + lo / 10u);
        *q++ = (char)('0' + lo % 10u); *q++ = '+';
        if (n - lo > 9u) *q++ = (char)('0' + (n - lo) / 10u);
        *q++ = (char)('0' + (n - lo) % 10u); *q = 0;
        return vsp;
    }
    case P_PF + MV_PF_ARP: return ARPP[v & 3u];
    case P_PANEL: return PANEL[v < 3u ? v : 0u];
    case P_LSYNC: return SYNC[v < MV_LFO1_SYNC_N ? v : 0u];
    case P_GLIDE: return GLIDE[v == MV_GLIDE_CHORD];
    case P_LK + 2: return LKT[v < MV_LT_N ? v : 0u];
    case P_LK + 3: return v ? "LOAD" : "STORE";
    case P_DSYNC: return SYNC[v < MV_DSYNC_N ? v : 0u];
    case P_CSYNC: return SYNC[v < MV_CSYNC_N ? v : 0u];
#if MV_UI_KIT
    case P_THEME: return kit_theme_name(v);
    case P_COLOUR: return v ? "BY TYPE" : "THEME";   /* BY TYPE: the colour of the name's category (LEAD, PAD ..) */
#endif
    default: return 0;
    }
}

#define BAR_NONE 0u                             /* a choice: just the value (decision 4) */
#define BAR_UP 1u                               /* a number: filled from the bottom */
#define BAR_MID 2u                              /* a signed number: from the middle line */

static void copy7(char *s, const char *a)
{
    uint32_t i = 0;
    while (a[i] && i < 7u) { s[i] = a[i]; i++; }
    s[i] = 0;
}

/* a number into s (+ in front of a signed positive) */
static void num(char *s, int32_t v, int sign)
{
    char t[8];
    uint32_t n = 0, a = (uint32_t)(v < 0 ? -v : v), i = 0;
    do { t[n++] = (char)('0' + a % 10u); a /= 10u; } while (a && n < 6u);
    if (v < 0) s[i++] = '-';
    else if (sign && v > 0) s[i++] = '+';
    while (n) s[i++] = t[--n];
    s[i] = 0;
}

/* the MIDI page: a parameter's bit in mv_ui_t.midi, and its value as shown, 0 / 1. LOCAL and BT MIDI keep OFF bits
 * (0 = ON, as every record from before), so their value is the bit inverted: 1 ON, as CLK OUT's (Kris 3 Dec, C1: a
 * turn right is ON on every switch of the page) */
static uint32_t midi_mask(uint32_t p)
{
    return p == P_LOCAL ? MV_MIDI_LOCALOFF : p == P_BT ? MV_MIDI_BTOFF : MV_MIDI_CLKOUT;
}
static uint32_t midi_inv(uint32_t p) { return p == P_LOCAL || p == P_BT; }
static uint32_t midi_bit(uint32_t midi, uint32_t p) { return (midi & midi_mask(p) ? 1u : 0u) ^ midi_inv(p); }

/* the value as text (s: 8 chars), *mode BAR_..., *fill 0..1000 (BAR_UP) or -1000..1000 (BAR_MID) */
static void col_value(const mv_engine_t *e, uint32_t p, uint32_t midi_ch, char *s, uint32_t *mode, int32_t *fill)
{
    const mv_param_t *d;
    const char *c;
    int32_t v;
    *mode = BAR_NONE; *fill = 0;
    if (p == P_MIDICH) {                        /* 0 = OMNI: in on all, out on 1 */
        if (midi_ch) num(s, (int32_t)midi_ch, 0); else copy7(s, "OMNI");
        return;
    }
    if (p == P_VOICES) {
        num(s, (int32_t)e->nv, 0);
        *mode = BAR_UP; *fill = (int32_t)e->nv * 1000 / (int32_t)MV_NV;
        return;
    }
    if (p == P_PANEL) { copy7(s, choice_name(p, ui_self ? ui_self->panel : 0u)); return; }
#if BOARD_SMK37
    if (p >= P_FD && p < P_FD + 4u) {           /* FADERS: the parameter's label ("-": nothing) */
        const uint32_t q = ui_self ? mv_ui_fd_param(ui_self, p - P_FD) : P_NONE;
        copy7(s, q == P_NONE ? "-" : q >= P_RV && q < P_RV + MV_RV_N ? (q == P_RV + MV_RV_LEVEL ? "REVERB" : col_label(e, q))
                                                                    : col_label(e, q));
        return;
    }
#endif
    if (p == P_BT && ui_self && !(ui_self->midi & MV_MIDI_BTOFF) && fk_ble_state() == FK_BLE_LINKED) {
        copy7(s, "LINKED");                     /* (ON, and a computer connected with MIDI on) */
        return;
    }
    if (IS_MIDI(p)) { copy7(s, choice_name(p, midi_bit(ui_self ? ui_self->midi : 0u, p))); return; }   /* MIDI page */
    if (p == P_GCHLO || p == P_GCHUP) {         /* MIDI 1/2: a locked channel, 1..16 or OFF */
        const uint32_t c = ui_self ? (p == P_GCHLO ? ui_self->chlo : ui_self->chup) : 1u;
        if (c >= 1u && c <= 16u) num(s, (int32_t)c, 0); else copy7(s, "OFF");
        return;
    }
    if (IS_MIDI2(p)) {                          /* MIDI 1/2, 2/2: CH MODE, NOTE IN, CLK IN */
        const mv_ui_t *u = ui_self;
        copy7(s, choice_name(p, !u ? 0u : p == P_CHMODE ? u->chmode : p == P_NOTEIN ? u->notein : u->clkin));
        return;
    }
    if (p == P_TOUCH || p == P_PVELO) {         /* KEYS */
        copy7(s, choice_name(p, ui_self ? (p == P_TOUCH ? ui_self->touch : ui_self->pvelo) : 0u));
        return;
    }
    if (p == P_PGMEM) { copy7(s, choice_name(p, ui_self ? ui_self->pgmem : 0u)); return; }   /* LAST PG */
#if defined(MV_USB_HOST) && MV_USB_HOST
    if (p == P_USB) { copy7(s, usb_word()); return; }
#endif
    if (p == P_VCURVE || p == P_PSENS) {
        v = ui_self ? (p == P_VCURVE ? ui_self->vcurve : ui_self->psens) : 0;
        num(s, v, 1);
        *mode = BAR_MID; *fill = v * 200;       /* (-5..+5 over the bar's -1000..1000) */
        return;
    }
#if MV_UI_KIT
    if (p == P_THEME) { copy7(s, choice_name(p, ui_self ? ui_self->theme : 0u)); return; }
    if (p == P_COLOUR) { copy7(s, choice_name(p, ui_self ? ui_self->colour : 0u)); return; }
#endif
    if (p == P_LSYNC || p == 17u) {             /* LFO1 SYNC of the part edited; RATE 1 shows it in place of the
                                                   number while that part is synced (the JP ignores RATE then) */
        int both;
        uint32_t sy = e->perf[MV_PF_SYNC(ui_part(e, p, &both))];
        if (p == P_LSYNC || sy) { copy7(s, choice_name(P_LSYNC, sy)); return; }
    }
    if (p == P_GLIDE) {                         /* GLIDE MODE of the part edited */
        int both;
        copy7(s, choice_name(P_GLIDE, e->perf[MV_PF_GLIDE(ui_part(e, p, &both))]));
        return;
    }
    if (p == P_CSYNC) { copy7(s, choice_name(p, e->perf[MV_PF_CSYNUP])); return; }
    if (p == P_DSYNC || p == 64u) {             /* DELAY SYNC; TIME shows it in place of its number while synced */
        uint32_t sy = e->perf[MV_PF_DSYNUP];
        if (p == P_DSYNC || sy) { copy7(s, choice_name(P_DSYNC, sy)); return; }
    }
    if (p >= P_PF && p < P_PF + MV_PF_N) {      /* PERFORM: the program's performance bytes */
        static const char *const NN[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
        uint32_t k = p - P_PF, pv = e->perf[k];
        if ((c = choice_name(p, pv)) != 0) { copy7(s, c); return; }
        if (k == MV_PF_SPLIT) {                 /* the split as a note name: C4 = 60 */
            uint32_t i = 0;
            for (c = NN[pv % 12u]; *c; c++) s[i++] = *c;
            if (pv < 12u) s[i++] = '-', s[i++] = '1';
            else s[i++] = (char)('0' + pv / 12u - 1u);
            s[i] = 0;
            return;
        }
        if ((k == MV_PF_CHLO || k == MV_PF_CHUP) && ui_self && ui_self->chmode == MV_CHM_GLOBAL) {
            copy7(s, "LOCKED");                 /* (CH MODE GLOBAL: MIDI 1/2's channels rule, not the program's) */
            return;
        }
        if ((k == MV_PF_CHLO || k == MV_PF_CHUP) && !pv) { copy7(s, "GLOBAL"); return; }
        num(s, (int32_t)pv, 0);
        if (k == MV_PF_BAL) { *mode = BAR_MID; *fill = ((int32_t)pv - 64) * 1000 / 64; }
        return;
    }
    if (p >= P_SV && p < P_SV + 4u) {           /* SAVE: values only (the page's two lines show the names) */
        const mv_ui_t *u = ui_self;
        uint32_t c;
        if (p == P_SV + 0u) num(s, u->sv_to + 1, 0);
        else if (p == P_SV + 1u) num(s, u->sv_pos + 1, 0);
        else if (p == P_SV + 2u) {              /* the character under the cursor; a space shown as SPC */
            c = e->patch.b[u->sv_pos % MV_PROG_NAME];
            if (c == ' ') copy7(s, "SPC"); else { s[0] = (char)c; s[1] = 0; }
        } else copy7(s, choice_name(p, u->sv_mode));
        return;
    }
    if (p == P_SQLEN) {                         /* SEQ LENGTH: the selected track's (BOTH: UPPER's shown) */
        int both;
        uint32_t v = e->seqb[MV_SQ_LEN(ui_part(e, 0u, &both))], i = 0;   /* (Kris 7 Nov, 2a) 1..32 bars: "12 BAR" */
        if (v >= 10u) s[i++] = (char)('0' + v / 10u);
        s[i++] = (char)('0' + v % 10u);
        s[i++] = ' '; s[i++] = 'B'; s[i++] = 'A'; s[i++] = 'R'; s[i] = 0;
        return;
    }
    if (p >= P_SQ && p < P_SQ + MV_SQ_N) { copy7(s, choice_name(p, e->seqb[p - P_SQ])); return; }   /* (all choices) */
    if (p >= P_CK && p < P_CK + MV_CK_N) {      /* CLICK: CLICK, COUNT choices; LEVEL a bar */
        v = e->ckb[p - P_CK];
        if ((c = choice_name(p, (uint32_t)v)) != 0) { copy7(s, c); return; }
        num(s, v, 0);
        *mode = BAR_UP; *fill = v * 1000 / 127;
        return;
    }
    if (p >= P_CL && p < P_CL + 4u) {           /* CLIP: values only (the page's two lines show the names) */
        const mv_ui_t *u = ui_self;
        if (!u) { s[0] = 0; return; }
        if (p == P_CL + 0u) {                   /* 1..16, then the PATTERN clips P1 .., the factory ones F1 .. */
            uint32_t k;
            const char tag = mv_clip_tag(u->cl_sel, &k);
            if (!tag) num(s, (int32_t)k, 0);
            else { s[0] = tag; num(s + 1, (int32_t)k, 0); }
        }
        else if (p == P_CL + 1u) num(s, u->cl_pos + 1, 0);
        else if (p == P_CL + 2u) {              /* the character under the cursor; a space shown as SPC */
            char ch = u->cl_name[u->cl_pos % MV_CLIP_NAME];
            if (ch == ' ') copy7(s, "SPC"); else { s[0] = ch; s[1] = 0; }
        } else copy7(s, choice_name(p, u->cl_mode));
        return;
    }
    if (p >= P_SQE && p < P_SQE + 4u) { copy7(s, "+/-"); return; }
    if (p == P_LK + 0u || p == P_LK + 1u) {    /* SEQ LINK: a clip as CLIP shows it (NONE, 1..16, P1 .., F1 ..) */
        const uint32_t v = ui_self ? (p == P_LK + 0u ? ui_self->lk_up : ui_self->lk_lo) : 0u;
        uint32_t k;
        char tag;
        if (!v) { copy7(s, "NONE"); return; }
        tag = mv_clip_tag(v - 1u, &k);
        if (!tag) num(s, (int32_t)k, 0);
        else { s[0] = tag; num(s + 1, (int32_t)k, 0); }
        return;
    }
    if (p == P_LK + 2u || p == P_LK + 3u) {
        copy7(s, choice_name(p, ui_self ? (p == P_LK + 2u ? ui_self->lk_tg : ui_self->lk_act) : 0u));
        return;
    }   /* (SEQ EDIT: turns, not values; the roll's
                                                   foot line says what they did) */
    if (p == P_SQBAR) { num(s, (int32_t)(ui_self ? ui_self->roll_bar : 0u) + 1, 0); return; }   /* (the ROLL page
                                                   draws its own: these are for the edit line's and dump's sake) */
    if (p == P_SQPITCH) { num(s, ui_self ? ui_self->roll_lo : 0, 0); return; }
    if (p == P_SQROOT) {
        uint32_t r = e->seq.t[ui_self ? mv_ui_track(ui_self, e) : 0u].root;
        if (r == MV_SEQ_NOROOT) copy7(s, "-"); else num(s, (int32_t)r, 0);
        return;
    }
    if (p == P_OUTG) { copy7(s, choice_name(p, e->outg)); return; }   /* OUT GAIN */
    if (p == P_ARPSYNC) { copy7(s, choice_name(p, e->arpsync)); return; }   /* ARP SYNC */
    if (p == P_TEMPO) {                         /* BPM (the MIDI clock's, when one comes, rules the arp) */
        num(s, e->tempo, 0);
        *mode = BAR_UP; *fill = (e->tempo - TEMPO_MIN) * 1000 / (TEMPO_MAX - TEMPO_MIN);
        return;
    }
    if (p >= P_ARP && p < P_ARP + MV_ARP_N) {   /* ARP: choices by name, numbers with a bar over their range */
        uint32_t k = p - P_ARP, av = e->arpb[k];
        if ((c = choice_name(p, av)) != 0) { copy7(s, c); return; }
        num(s, (int32_t)av, 0);
        *mode = BAR_UP;
        *fill = MV_ARP_MAX[k] > MV_ARP_MIN[k] ? ((int32_t)av - MV_ARP_MIN[k]) * 1000 / (MV_ARP_MAX[k] - MV_ARP_MIN[k]) : 0;
        return;
    }
    if (p >= P_RV && p < P_RV + MV_RV_N) {      /* REVERB: 0..127, FREEZE OFF / ON */
        uint32_t rv = e->rvb[p - P_RV];
        if ((c = choice_name(p, rv)) != 0) { copy7(s, c); return; }
        num(s, (int32_t)rv, 0);
        *mode = BAR_UP; *fill = (int32_t)rv * 1000 / 127;
        return;
    }
    d = &MV_PARAMS[MV_PARAM_AT[p]];
    v = mv_param_get(ui_patch(e, p), MV_PARAM_AT[p]);
    if (!wt_table_on(e, p)) { copy7(s, "-"); return; }   /* a WT column with its WAVE not WT: unused, as CTRL's "-" */
#if MV_FLT_X
    /* SLOPE on MS-20 (FILTER TYPE 6, Kris 11 Dec): its -24 position is one more pole after the 2-pole, 18 dB */
    if (p == 40u && v == 1 && ui_patch(e, 39u)->b[39] == MV_FLTX_MS20) { copy7(s, "-18"); return; }
#endif
    if ((c = choice_name(p, (uint32_t)v)) != 0) { copy7(s, c); return; }
    if (d->disp == MV_D_SIGNED || d->disp == MV_D_CENT || d->disp == MV_D_RANGE) {
        int32_t up = d->max - d->centre, dn = d->centre - d->min, span = up > dn ? up : dn;
        if (d->disp == MV_D_RANGE && (v == d->min || v == d->max))   /* OSC2 RANGE's ends: WIDE */
            copy7(s, v == d->min ? "-WIDE" : "+WIDE");
        else
            num(s, v - d->centre, 1);
        *mode = BAR_MID; *fill = span ? (v - (int32_t)d->centre) * 1000 / span : 0;
        return;
    }
    num(s, v, 0);
    *mode = BAR_UP; *fill = d->max > d->min ? (v - d->min) * 1000 / (d->max - d->min) : 0;
}

uint32_t mv_ui_button(const mv_ui_t *u) { return PAGES[u->page].btn; }
int mv_ui_roll(const mv_ui_t *u) { return PAGES[u->page].p[0] == P_SQBAR || PAGES[u->page].p[0] == P_SQE; }
int mv_ui_edit(const mv_ui_t *u) { return PAGES[u->page].p[0] == P_SQE; }
int mv_ui_legend(const mv_ui_t *u)
{
    return PAGES[u->page].p[0] == P_SQE && u->sel_down && !u->sel_knob && fm1_ms - u->sel_t >= MV_UI_LEGEND_MS;
}
int mv_ui_leave_edit(mv_ui_t *u)                /* SEQ EDIT to the roll (Kris 17 Dec: a program change; the keys play
                                                   again instead of entering notes into the clip just loaded) */
{
    uint32_t i, c;
    if (PAGES[u->page].p[0] != P_SQE) return 0;
    for (i = 0; i < NPAGES && PAGES[i].p[0] != P_SQBAR; i++) {}
    if (i >= NPAGES) return 0;
    u->page = (uint8_t)i;                       /* (as mv_ui_input does when a button moves the page) */
    u->redraw = 1; u->last = 0xFF; u->roll_fit = 1;
    u->sel_down = 0; u->play_down = 0;
    for (c = 0; c < 4u; c++) (void)fm1_enc_take(ENC_KNOB1 + c);
    return 1;
}
void mv_ui_set_links(mv_ui_t *u, const mv_links_t *L) { u->links = L; u->lk_prog = 0xFF; }
void mv_ui_message(mv_ui_t *u, const char *a, const char *b, const char *c)
{
    u->ovl_a = a; u->ovl_b = b; u->ovl_c = c; u->ovl_disc = 0;
    u->ovl = MV_OV_MSG; u->ovl_t = fm1_ms; u->drawn_ovl = ~0u; u->redraw = 1;
}
/* SEQ LINK: the page's values from program u->cur's links */
static void lk_from(mv_ui_t *u)
{
    const mv_link_t *k;
    int32_t c;
    u->lk_prog = u->cur;
#if MV_SEQ
    if (!u->links || u->cur >= MV_LINK_MAXP) { u->lk_up = u->lk_lo = 0; u->lk_tg = MV_LT_OWN; return; }
    k = &u->links->l[u->cur];
    c = mv_link_clip(k->up); u->lk_up = (uint8_t)(c < 0 ? 0 : c + 1);
    c = mv_link_clip(k->lo); u->lk_lo = (uint8_t)(c < 0 ? 0 : c + 1);
    u->lk_tg = k->tg < MV_LT_N ? k->tg : MV_LT_OWN;
#else
    (void)k; (void)c;                           /* (no sequencer: no links) */
#endif
}
void mv_ui_set_sed(mv_ui_t *u, const mv_sed_t *s) { u->sed = s; }
int mv_ui_clip_page(const mv_ui_t *u) { return PAGES[u->page].p[0] == P_CL; }
void mv_ui_set_clips(mv_ui_t *u, const mv_clip_t *c) { u->clips = c; clip_name_from(u); }
int mv_ui_debug(const mv_ui_t *u) { return PAGES[u->page].p[0] == P_DEBUG; }

int mv_ui_split_learn(const mv_ui_t *u)
{
    return !u->learned && u->last < 4u && PAGES[u->page].p[u->last] == P_PF + MV_PF_SPLIT && fm1_ms - u->t_touch < 3000u;
}
void mv_ui_learned(mv_ui_t *u) { u->t_touch = fm1_ms; u->learned = 1; }   /* one key: the next ones play again */

/* ---- input */

void mv_ui_init(mv_ui_t *u, const mv_prog_t *prog)
{
    uint32_t k;
    ui_self = u;
    u->prog = prog; u->cur = 0; u->sv_to = 0; u->sv_pos = 0; u->sv_mode = 0; u->act = MV_SV_NONE; u->act_to = 0;
    u->drawn_sv = ~0u; u->arp_down = 0; u->arp_did = 0; u->arp_t = 0;
    for (k = 0; k < 8u; k++) u->sec_pg[k] = 0;   /* (every section: its first page) */
    u->pgmem = 0;                               /* LAST PG OFF until the settings load it */
    u->page = 0; u->last = 0xFF; u->redraw = 1; u->t_touch = 0; u->drawn_line = ~0u;
    u->clk_ext = 0; u->t_tempo = 0;            /* SELECT: TEMPO until a clock comes */
    mv_accel_reset(&u->acc_tempo);
    u->panel = MV_UI_UPPER; u->drawn_tag = 0; u->learned = 0;
    u->ovl = MV_OV_NONE; u->ovl_t = 0; u->drawn_ovl = ~0u; u->ovl_track = MV_PART_UP; u->ovl_clr = 0;
    u->oct_held = 0; u->oct_undo = 0; u->rec_t = 0; u->rec_down = 0; u->rec_did = 0;
    u->roll_bar = 0; u->roll_lo = 48; u->roll_fit = 1;
    u->links = 0; u->lk_up = u->lk_lo = 0; u->lk_tg = 0; u->lk_act = MV_LK_STORE; u->lk_prog = 0xFF; u->lk_go = 0;
    u->lk_msg = MV_LKM_NONE; u->lk_msg_t = 0; u->ovl_a = u->ovl_b = u->ovl_c = "";
    u->sed = 0; u->se_d[0] = u->se_d[1] = u->se_d[2] = u->se_d[3] = 0; u->se_ds[0] = u->se_ds[1] = 0;
    u->se_slide = u->se_del = u->se_undo = 0; u->sel_down = u->sel_used = 0; u->play_down = u->play_used = 0;
    u->clips = 0; u->cl_sel = 0; u->cl_pos = 0; u->cl_mode = MV_CL_LOAD; u->cl_act = 0; u->cl_msg = MV_CLM_NONE;
    u->cl_msg_t = 0;
    u->midi = 0;                                /* MIDI page: today's behaviour until the settings load it */
    u->chmode = MV_CHM_PERF; u->chlo = MV_CH_DEF_LO; u->chup = MV_CH_DEF_UP;   /* MIDI 1/2, 2/2 (Kris 14 Dec): the */
    u->notein = MV_IN_ALL; u->clkin = MV_CLK_AUTO;   /* behaviour before, until the settings load them */
#if MV_UI_KIT
    u->theme = 0; u->colour = 0;                /* GLOBAL 2/2: AMBER, THEME until the settings load them */
#endif
    for (k = 0; k < MV_CLIP_NAME; k++) u->cl_name[k] = "CLIP01"[k];
    for (k = 0; k < 4u; k++) { mv_accel_reset(&u->acc[k]); u->drawn[k] = ~0u; }
}

/* a part's MIDI channel out (0..15): its CH UP / CH LO, or out_ch (the global one) where that is GLOBAL (0) */
static uint32_t part_out_ch(const mv_engine_t *e, uint32_t part, uint32_t out_ch)
{
    uint32_t c = ui_self ? mv_ui_part_chan(ui_self, e->perf, part == MV_PART_LO)
                         : e->perf[part == MV_PART_LO ? MV_PF_CHLO : MV_PF_CHUP];   /* (CH MODE: Kris 14 Dec) */
    return c && c != MV_CH_OFF ? c - 1u : out_ch;   /* (OFF: the global one, as the keys) */
}

/* a column's value moved by step (detents, signed): clamp, store, send the CC (decision 5). Returns
 * MV_UI_SETTING for the MIDI channel */
static uint32_t edit_p(mv_ui_t *u, mv_engine_t *e, uint32_t p, int32_t step, uint8_t *midi_ch, uint32_t out_ch);
static uint32_t edit(mv_ui_t *u, mv_engine_t *e, uint32_t col, int32_t step, uint8_t *midi_ch, uint32_t out_ch)
{
    uint32_t p = col_p(e, &PAGES[u->page], col);
    if (p == P_NONE || p == P_DEBUG) return 0;   /* (DEBUG: nothing to edit; a column not in use: nothing, 2a) */
    u->last = (uint8_t)col; u->t_touch = fm1_ms; u->learned = 0;   /* (a touch of SPLIT: its key learn again) */
    return edit_p(u, e, p, step, midi_ch, out_ch);
}
/* parameter p moved by step: what a knob does (edit), and a fader (mv_ui_set127), which leaves the column alone */
static uint32_t edit_p(mv_ui_t *u, mv_engine_t *e, uint32_t p, int32_t step, uint8_t *midi_ch, uint32_t out_ch)
{
#if BOARD_SMK37
    if (p >= P_FD && p < P_FD + 4u) {           /* FADERS: fader p - P_FD of the bank shown, through the list
                                                   (left of the first: nothing); kept in flash */
        const uint32_t f = p - P_FD, was = mv_fd_code(u->fad, u->fbank, f);
        int32_t i = fd_index(fd_p_of(was)), top = 0;
        uint32_t now;
        while (fd_nth(top) != P_NONE) top++;    /* the list's length */
        i = mv_clamp(i + step, -1, top - 1);
        now = i < 0 ? MV_FD_EMPTY : fd_code_of(fd_nth(i));
        if (now == was) return 0;
        u->fad[(u->fbank % MV_FD_NB) * 4u + f] = (uint8_t)now;
        return MV_UI_SETTING;
    }
#endif
    if (p == P_MIDICH) {
        uint8_t c = (uint8_t)mv_clamp((int32_t)*midi_ch + step, 0, 16);
        if (c == *midi_ch) return 0;
        *midi_ch = c;
        return MV_UI_SETTING;
    }
    if (p == P_VOICES) { e->nv = (uint32_t)mv_clamp((int32_t)e->nv + step, 1, (int32_t)MV_NV); return 0; }
#if defined(MV_USB_HOST) && MV_USB_HOST
    if (p == P_USB) {                           /* USBHOST: a turn right ON, left OFF; not kept */
        if (usb_host != (step > 0)) { usb_host = step > 0; usb_bad = 0; plat_usb_host(usb_host); }
        return 0;
    }
#endif
    if (p == P_TOUCH || p == P_PVELO || p == P_PGMEM) {   /* KEYS, LAST PG: a turn right ON, left OFF; kept in flash */
        uint8_t *b = p == P_TOUCH ? &u->touch : p == P_PVELO ? &u->pvelo : &u->pgmem, was = *b;
        *b = step > 0;
        return *b != was ? MV_UI_SETTING : 0u;
    }
    if (p == P_VCURVE || p == P_PSENS) {        /* KEYS: -5..+5 */
        int8_t *b = p == P_VCURVE ? &u->vcurve : &u->psens, was = *b;
        *b = (int8_t)mv_clamp((int32_t)*b + step, -5, 5);
        return *b != was ? MV_UI_SETTING : 0u;
    }
    if (p == P_CHMODE || p == P_GCHLO || p == P_GCHUP || p == P_NOTEIN || p == P_CLKSRC) {   /* MIDI 1/2, 2/2
                                                   (Kris 14 Dec): kept in flash */
        uint8_t *b = p == P_CHMODE ? &u->chmode : p == P_GCHLO ? &u->chlo : p == P_GCHUP ? &u->chup
                   : p == P_NOTEIN ? &u->notein : &u->clkin, was = *b;
        const int32_t lo = p == P_GCHLO || p == P_GCHUP ? 1 : 0;
        const int32_t hi = p == P_CHMODE ? MV_CHM_GLOBAL : p == P_NOTEIN ? (int32_t)MV_IN_N - 1
                         : p == P_CLKSRC ? (int32_t)MV_CLK_N - 1 : (int32_t)MV_CH_OFF;   /* (1..16, then OFF) */
        *b = (uint8_t)mv_clamp((int32_t)*b + step, lo, hi);
        return *b != was ? MV_UI_SETTING : 0u;
    }
    if ((p == P_PF + MV_PF_CHLO || p == P_PF + MV_PF_CHUP) && u->chmode == MV_CHM_GLOBAL)
        return 0;                               /* PERFORM's channels while CH MODE is GLOBAL: LOCKED, not edited */
    if (IS_MIDI(p)) {                           /* MIDI page: a turn right sets the value (ON, INT), left clears it;
                                                   kept in flash (LOCAL: until the power goes) */
        uint32_t m = midi_mask(p), was = u->midi, set = (step > 0) ^ midi_inv(p);
        u->midi = (uint8_t)(set ? u->midi | m : u->midi & ~m);
        return u->midi != was ? MV_UI_SETTING : 0u;
    }
    if (p == P_PANEL) { u->panel = (uint8_t)mv_clamp((int32_t)u->panel + step, 0, MV_UI_BOTH); return 0; }
#if MV_UI_KIT
    if (p == P_THEME || p == P_COLOUR) {        /* GLOBAL 2/2: the screen's look, kept in flash */
        uint8_t *b = p == P_THEME ? &u->theme : &u->colour, was = *b;
        *b = (uint8_t)mv_clamp((int32_t)*b + step, 0, p == P_THEME ? (int32_t)KIT_NTHEME - 1 : 1);
        return *b != was ? MV_UI_SETTING : 0u;
    }
#endif
    if (p == P_LSYNC) {                         /* into the program, the part PANEL says (BOTH: each by the step) */
        int both;
        uint32_t k = MV_PF_SYNC(ui_part(e, p, &both));
        e->perf[k] = (uint8_t)mv_clamp((int32_t)e->perf[k] + step, 0, (int32_t)MV_LFO1_SYNC_N - 1);
        if (both)
            e->perf[MV_PF_SYNCLO] = (uint8_t)mv_clamp((int32_t)e->perf[MV_PF_SYNCLO] + step, 0, (int32_t)MV_LFO1_SYNC_N - 1);
        return 0;
    }
    if (p == P_GLIDE) {                         /* into the program, the part PANEL says (BOTH: each by the step) */
        int both;
        uint32_t k = MV_PF_GLIDE(ui_part(e, p, &both));
        e->perf[k] = (uint8_t)mv_clamp((int32_t)e->perf[k] + step, 0, (int32_t)MV_GLIDE_N - 1);
        if (both)
            e->perf[MV_PF_GLIDELO] = (uint8_t)mv_clamp((int32_t)e->perf[MV_PF_GLIDELO] + step, 0, (int32_t)MV_GLIDE_N - 1);
        return 0;
    }
    if (p == P_CSYNC || p == P_DSYNC) {         /* into the program, UPPER's (the FX are UPPER's) */
        uint32_t k = p == P_CSYNC ? MV_PF_CSYNUP : MV_PF_DSYNUP;
        int32_t top = (int32_t)(p == P_CSYNC ? MV_CSYNC_N : MV_DSYNC_N) - 1;
        e->perf[k] = (uint8_t)mv_clamp((int32_t)e->perf[k] + step, 0, top);
        return 0;
    }
    if (p >= P_PF && p < P_PF + MV_PF_N) {      /* PERFORM: into the program (SAVE keeps it; not sent: no JP CC) */
        static const uint8_t TOP[MV_PF_N] = {2, 127, 127, 6, 16, 16, 3, MV_LFO1_SYNC_N - 1u, MV_LFO1_SYNC_N - 1u,
                                             MV_DSYNC_N - 1u, MV_DSYNC_N - 1u, MV_CSYNC_N - 1u, MV_CSYNC_N - 1u,
                                             MV_GLIDE_N - 1u, MV_GLIDE_N - 1u};
        uint32_t k = p - P_PF;
        e->perf[k] = (uint8_t)mv_clamp((int32_t)e->perf[k] + step, 0, TOP[k]);
        return 0;
    }
    if (p >= P_SV && p < P_SV + 4u) {           /* SAVE: the target, the cursor, the character, the mode */
        if (p == P_SV + 0u) u->sv_to = (uint8_t)mv_clamp((int32_t)u->sv_to + step, 0, MV_NPROG - 1);
        else if (p == P_SV + 1u) u->sv_pos = (uint8_t)mv_clamp((int32_t)u->sv_pos + step, 0, MV_PROG_NAME - 1u);
        else if (p == P_SV + 2u) {              /* ASCII 32..125, as the JP's names; the patch shows edited (*) */
            uint8_t *c = &e->patch.b[u->sv_pos % MV_PROG_NAME];
            *c = (uint8_t)mv_clamp((int32_t)*c + step, 32, 125);
        } else u->sv_mode = (uint8_t)mv_clamp((int32_t)u->sv_mode + step, 0, 3);   /* (3 INIT) */
        return 0;
    }
    if (p == P_SQLEN) {                         /* SEQ LENGTH, the selected track's (BOTH: each by the step) */
        int both;
        uint32_t k = MV_SQ_LEN(ui_part(e, 0u, &both)), was = e->seqb[k];
        e->seqb[k] = (uint8_t)mv_clamp((int32_t)was + step, MV_SQ_MIN[k], MV_SQ_MAX[k]);
        if (both)
            e->seqb[MV_SQ_LENLO] = (uint8_t)mv_clamp((int32_t)e->seqb[MV_SQ_LENLO] + step, MV_SQ_MIN[MV_SQ_LENLO], MV_SQ_MAX[MV_SQ_LENLO]);
        return MV_UI_SETTING;
    }
    if (p >= P_CL && p < P_CL + 4u) {           /* CLIP: the clip (its name comes with it), the cursor, a character,
                                                   the mode */
        if (p == P_CL + 0u) {
            uint32_t was = u->cl_sel;
            u->cl_sel = (uint8_t)mv_clamp((int32_t)u->cl_sel + step, 0, (int32_t)MV_CLIP_ALL - 1);
            if (u->cl_sel != was) clip_name_from(u);
        } else if (p == P_CL + 1u) u->cl_pos = (uint8_t)mv_clamp((int32_t)u->cl_pos + step, 0, MV_CLIP_NAME - 1u);
        else if (p == P_CL + 2u) {              /* ASCII 32..125, as the program names */
            char *ch = &u->cl_name[u->cl_pos % MV_CLIP_NAME];
            *ch = (char)mv_clamp((int32_t)*ch + step, 32, 125);
        } else u->cl_mode = (uint8_t)mv_clamp((int32_t)u->cl_mode + step, 0, 1);
        return 0;
    }
    if (p == P_SQBAR) {                         /* ROLL: the bar shown while stopped, within the track's loop */
        uint32_t nb = mv_seq_len(e->seqb, mv_ui_track(u, e)) / MV_SEQ_BAR;
        u->roll_bar = (uint8_t)mv_clamp((int32_t)u->roll_bar + step, 0, (int32_t)nb - 1);
        return 0;
    }
    if (p == P_SQPITCH) {                       /* ROLL: the rows (fitting stops until the page opens again) */
        u->roll_lo = (uint8_t)mv_clamp((int32_t)u->roll_lo + step, 0, 128 - (int32_t)MV_ROLL_ROWS);
        u->roll_fit = 0;
        return 0;
    }
    if (p >= P_LK && p < P_LK + 4u) {           /* SEQ LINK: the page's own values (SAVE stores or loads them) */
        if (p == P_LK + 0u) u->lk_up = (uint8_t)mv_clamp((int32_t)u->lk_up + step, 0, (int32_t)MV_CLIP_ALL);
        else if (p == P_LK + 1u) u->lk_lo = (uint8_t)mv_clamp((int32_t)u->lk_lo + step, 0, (int32_t)MV_CLIP_ALL);
        else if (p == P_LK + 2u) u->lk_tg = (uint8_t)mv_clamp((int32_t)u->lk_tg + step, 0, (int32_t)MV_LT_N - 1);
        else u->lk_act = (uint8_t)mv_clamp((int32_t)u->lk_act + step, 0, 1);
        u->lk_msg = MV_LKM_NONE;
        return 0;
    }
    if (p == P_SQROOT) {                        /* ROLL: ROOT of the selected track (a byte the ISR reads; none yet:
                                                   from C4). RAM, with the notes: not a setting */
        mv_seq_track_t *T = &e->seq.t[mv_ui_track(u, e)];
        int32_t r = T->root == MV_SEQ_NOROOT ? 60 : T->root;
        T->root = (uint8_t)mv_clamp(r + step, 0, 127);
        return 0;
    }
    if (p >= P_CK && p < P_CK + MV_CK_N) {      /* CLICK: the metronome's, global, kept in flash */
        uint32_t k = p - P_CK;
        int32_t v0 = e->ckb[k], v = mv_clamp(v0 + step, MV_CK_MIN[k], MV_CK_MAX[k]);
        if (v == v0) return 0;
        e->ckb[k] = (uint8_t)v;
        return MV_UI_SETTING;
    }
    if (p >= P_SQ && p < P_SQ + MV_SQ_N) {      /* SEQ: QUANT, MUTE, TRANSPOSE: global, kept in flash */
        uint32_t k = p - P_SQ;
        int32_t v0 = e->seqb[k], v = mv_clamp(v0 + step, MV_SQ_MIN[k], MV_SQ_MAX[k]);
        if (v == v0) return 0;
        e->seqb[k] = (uint8_t)v;
        return MV_UI_SETTING;
    }
    if (p == P_ARPSYNC) {                       /* ARP SYNC: a turn right BEAT, left KEY; global, kept in flash */
        const uint8_t v = (uint8_t)mv_clamp((int32_t)e->arpsync + step, 0, 1);
        if (v == e->arpsync) return 0;
        e->arpsync = v;
        return MV_UI_SETTING;
    }
    if (p == P_OUTG) {                          /* OUT GAIN: global, kept in flash */
        int32_t v0 = e->outg, v = mv_clamp(v0 + step, 0, (int32_t)MV_OUTG_N - 1);
        if (v == v0) return 0;
        e->outg = (uint8_t)v;
        return MV_UI_SETTING;
    }
    if (p == P_TEMPO) {                         /* global, kept in flash */
        int32_t v0 = e->tempo, v = mv_clamp(v0 + step, TEMPO_MIN, TEMPO_MAX);
        if (v == v0) return 0;
        e->tempo = (uint8_t)v;
        return MV_UI_SETTING;
    }
    if (p >= P_ARP && p < P_ARP + MV_ARP_N) {   /* ARP: global, kept in flash (no JP CC: not sent) */
        uint32_t k = p - P_ARP;
        int32_t v0 = e->arpb[k], v = mv_clamp(v0 + step, MV_ARP_MIN[k], MV_ARP_MAX[k]);
        if (v == v0) return 0;
        e->arpb[k] = (uint8_t)v;
        return MV_UI_SETTING;
    }
    if (p >= P_RV && p < P_RV + MV_RV_N) {      /* REVERB: global, kept in flash (no JP CC: not sent) */
        int32_t top = p == P_RV + MV_RV_FREEZE ? 1 : 127, v0 = e->rvb[p - P_RV], v = mv_clamp(v0 + step, 0, top);
        if (v == v0) return 0;
        e->rvb[p - P_RV] = (uint8_t)v;
        return MV_UI_SETTING;
    }
    {   /* a patch byte, in the part PANEL says (BOTH: each part moved by the same step, from where it is) */
        uint32_t id = MV_PARAM_AT[p];
        const mv_param_t *d = &MV_PARAMS[id];
        int both;
        mv_patch_t *t = ui_part(e, p, &both) == MV_PART_LO ? &e->lower : &e->patch;
        int32_t v0 = mv_param_get(t, id), v = mv_clamp(v0 + step, d->min, d->max);
        if (both) mv_param_set(&e->lower, id, mv_clamp(mv_param_get(&e->lower, id) + step, d->min, d->max));
        if (v == v0) return 0;                  /* at an end: nothing to send */
        mv_param_set(t, id, v);
#if MV_SEQ
        if (d->cc != MV_NONE) {                 /* the sequencer (automation, Kris 20 Nov): recorded into an armed
                                                   track, else it takes the CC over from the playback until bar 1 */
            (void)mv_engine_knob(e, t == &e->lower ? MV_PART_LO : MV_PART_UP, d->cc, mv_cc_value(id, v));
            if (both) (void)mv_engine_knob(e, MV_PART_LO, d->cc, mv_cc_value(id, mv_param_get(&e->lower, id)));
        }
#endif
        if (d->cc != MV_NONE) {                 /* out on the edited part's channel (Kris 7 Nov, 3a: CH UP / CH LO,
                                                   or out_ch where it is GLOBAL); BOTH: LOWER's too, on its own
                                                   channel when that differs (one channel: once) */
            uint32_t cu = part_out_ch(e, t == &e->lower ? MV_PART_LO : MV_PART_UP, out_ch);
            midi_send(0xB0u | cu, d->cc, mv_cc_value(id, v));
            if (both) {
                uint32_t cl = part_out_ch(e, MV_PART_LO, out_ch);
                if (cl != cu) midi_send(0xB0u | cl, d->cc, mv_cc_value(id, mv_param_get(&e->lower, id)));
            }
        }
    }
    return 0;
}

#if BOARD_SMK37
/* ---- the faders (mv_ui.h) */
static int32_t fd_lo(uint32_t p) { return IS_PATCH(p) ? MV_PARAMS[MV_PARAM_AT[p]].min : 0; }
static int32_t fd_hi(uint32_t p)
{
    return IS_PATCH(p) ? MV_PARAMS[MV_PARAM_AT[p]].max : p == P_RV + MV_RV_FREEZE ? 1 : 127;
}
static int32_t fd_now(const mv_engine_t *e, uint32_t p)   /* the parameter's own value (the part PANEL says) */
{
    int both;
    if (IS_PATCH(p))
        return mv_param_get(ui_part(e, p, &both) == MV_PART_LO ? &e->lower : &e->patch, MV_PARAM_AT[p]);
    return p >= P_RV && p < P_RV + MV_RV_N ? e->rvb[p - P_RV] : 0;
}
uint32_t mv_ui_get127(const mv_engine_t *e, uint32_t p)
{
    const int32_t lo = fd_lo(p), span = fd_hi(p) - lo;
    if (!fd_ok(p) || span <= 0) return 0;
    return (uint32_t)(((fd_now(e, p) - lo) * 127 + span / 2) / span);
}
uint32_t mv_ui_set127(mv_ui_t *u, mv_engine_t *e, uint32_t p, uint32_t v, uint8_t *midi_ch, uint32_t out_ch)
{
    const int32_t lo = fd_lo(p), span = fd_hi(p) - lo;
    int32_t to;
    if (!fd_ok(p) || span <= 0) return 0;
    to = lo + ((int32_t)(v > 127u ? 127u : v) * span + 63) / 127;
    return to != fd_now(e, p) ? edit_p(u, e, p, to - fd_now(e, p), midi_ch, out_ch) : 0u;
}
void mv_ui_fd_name(const mv_engine_t *e, uint32_t p, char *s, uint32_t n)
{
    uint32_t j, c, k = 0;
    const char *a = "", *b;
    if (!n) return;
    if (!fd_ok(p)) { s[0] = n > 1u ? '-' : 0; if (n > 1u) s[1] = 0; return; }
    static const char *const LONG[6] = {"FILTER ENV", "AMP ENV", "PITCH ENV", "OSC COMMON", "MULTI-FX", "PLAY MODE"};
    static const char *const SHORT[6] = {"F.ENV", "A.ENV", "P.ENV", "OSC", "M-FX", "PLAY"};
    for (j = 1; j < NPAGES && !*a; j++)
        for (c = 0; c < 4u; c++) if (PAGES[j].p[c] == p) { a = PAGES[j].title; break; }
    for (j = 0; j < 6u; j++) {                  /* (a row of the faders' card: the section short) */
        const char *x = LONG[j], *y = a;
        while (*x && *x == *y) x++, y++;
        if (!*x && !*y) { a = SHORT[j]; break; }
    }
    b = col_label(e, p);
    while (*a && k + 1u < n) s[k++] = *a++;
    if (k + 1u < n) s[k++] = ' ';
    while (*b && k + 1u < n) s[k++] = *b++;
    s[k] = 0;
}
#endif

/* a section's slot in mv_ui_t.sec_pg and its place in ALGORITHM's walk: LFO EDIT ENV SEL FX GLO (0..5), ARP 6, SEQ 7;
 * -1 for the rest (HOME, SAVE) */
static int32_t ui_sec_slot(uint32_t b)
{
    uint32_t i;
    for (i = 0; i < 6u; i++) if (SECTION_BTN[i] == b) return (int32_t)i;
    return b == BTN_ARP ? 6 : b == BTN_SEQ ? 7 : -1;
}

/* the next page with button b after the one shown (looping), or, when another section is shown, b's first page; with
 * GLOBAL 2/2 LAST PG ON, the page last shown in b's section (Kris 18 Dec: claude/jt80x0-nav-walk-memory-proposal-
 * 2026-12-18.md 3a, then a global option, default OFF) */
static uint32_t next_page(const mv_ui_t *u, const mv_engine_t *e, uint32_t page, uint32_t b)
{
    uint32_t i;                                 /* (pages not in use are passed over: page_on) */
    if (PAGES[page].btn != b) {
        const int32_t s = ui_sec_slot(b);
        if (s >= 0 && u->pgmem) {
            const uint32_t m = u->sec_pg[s];
            if (m && m < NPAGES && PAGES[m].btn == b && page_on(e, m)) return m;
        }
        for (i = 1; i < NPAGES; i++) if (PAGES[i].btn == b && page_on(e, i)) return i;
        return page;
    }
    for (i = 1; i < NPAGES; i++)
        if (PAGES[(page + i) % NPAGES].btn == b && page_on(e, (page + i) % NPAGES)) return (page + i) % NPAGES;
    return page;
}

/* ALGORITHM's walk (Kris 18 Dec, 1a 2a): button by button in ui_sec_slot's order, the table's order within a
 * button, HOME between the ends, SAVE left out (it has its own button). The order is worked out on each step: a
 * page's key is slot x NPAGES + its index; no table is kept */
static int32_t walk_key(uint32_t page)          /* -1: HOME; SAVE (not walked): past the last page */
{
    int32_t s;
    if (!page) return -1;
    s = ui_sec_slot(PAGES[page].btn);
    return s < 0 ? 8 * (int32_t)NPAGES : s * (int32_t)NPAGES + (int32_t)page;
}
static uint32_t walk_step(const mv_engine_t *e, uint32_t page, int32_t up)   /* the page after (up) or before the one
                                                   shown (pages not in use passed over: page_on) */
{
    const int32_t cur = walk_key(page);
    int32_t best = up ? 0x7FFFFFFF : -1;
    uint32_t i, to = 0;                         /* (none further: HOME) */
    for (i = 1; i < NPAGES; i++) {
        const int32_t s = ui_sec_slot(PAGES[i].btn), k = s * (int32_t)NPAGES + (int32_t)i;
        if (s < 0 || !page_on(e, i)) continue;  /* (SAVE; a page not in use) */
        if (up ? (k > cur && k < best) : ((cur < 0 || k < cur) && k > best)) { best = k; to = i; }
    }
    return to;
}

static uint32_t page_of(uint32_t b)            /* the first page of button b (0 = none) */
{
    uint32_t i;
    for (i = 1; i < NPAGES; i++) if (PAGES[i].btn == b) return i;
    return 0;
}

/* an overlay closed: the page (or HOME) under it drawn again */
static uint32_t ovl_close(mv_ui_t *u)
{
    u->ovl = MV_OV_NONE;
    u->redraw = 1;
    return MV_UI_PAGE;
}

uint32_t mv_ui_oct(mv_ui_t *u, const mv_engine_t *e, uint32_t pressed, uint32_t released, uint8_t *oct)
{
    const uint32_t DN = 1u << BTN_OCT_DOWN, UP = 1u << BTN_OCT_UP;
    uint32_t r = 0, p = (pressed & DN ? 1u : 0u) | (pressed & UP ? 2u : 0u);
    int single = e->perf[MV_PF_MODE] == MV_KEY_SINGLE;
    if (u->ovl == MV_OV_PART && (pressed & ~(DN | UP))) r |= ovl_close(u);   /* another button: closed */
    if (p) {
        uint32_t held = u->oct_held | p;
        if (u->ovl == MV_OV_PART) {             /* PART SELECT: OCT- LOWER, OCT+ UPPER, both BOTH */
            if (!single) u->panel = (uint8_t)(held == 3u ? MV_UI_BOTH : p & 1u ? MV_UI_LOWER : MV_UI_UPPER);
            u->ovl_t = fm1_ms;
        } else if (held == 3u && MV_PARTS == 2) {   /* the other one while the first is held: PART SELECT opens (one
                                                   part: none; each press steps the octave) */
            if (p != 3u && u->oct_undo) {       /* the first press's octave step undone (both at once: none made) */
                *oct = (uint8_t)(int8_t)((int8_t)*oct - u->oct_undo);
                r |= MV_UI_SETTING;
            }
            u->ovl = MV_OV_PART; u->ovl_t = fm1_ms; u->drawn_ovl = ~0u;
            r |= MV_UI_PAGE;
        } else {                                /* one: the octave at once (-2 .. +2), the step kept for an undo */
            int32_t o = (int8_t)*oct, n = mv_clamp(o + (p & 1u ? -1 : 1), -2, 2);
            u->oct_undo = (int8_t)(n - o);
            if (n != o) { *oct = (uint8_t)(int8_t)n; r |= MV_UI_SETTING; }
        }
        u->oct_held = (uint8_t)held;
    }
    u->oct_held &= (uint8_t)~((released & DN ? 1u : 0u) | (released & UP ? 2u : 0u));
    if (!u->oct_held) u->oct_undo = 0;          /* (both up: the next press is a new one) */
    if (u->ovl == MV_OV_PART && !u->oct_held && fm1_ms - u->ovl_t >= 2000u) r |= ovl_close(u);   /* 2 s: closed */
    return r;
}

uint32_t mv_ui_input(mv_ui_t *u, mv_engine_t *e, uint32_t pressed, uint32_t released, uint8_t *midi_ch,
                     uint32_t out_ch)
{
    uint32_t k, old = u->page, r = 0;
    int32_t d;
    {                                           /* the page shown, whichever way it came (a button, ALGORITHM, a program
                                                   change leaving SEQ EDIT): its section's button opens there again */
        const int32_t s = ui_sec_slot(PAGES[u->page].btn);
        if (s >= 0 && u->page) u->sec_pg[s] = (uint8_t)u->page;
    }
    if (u->ovl == MV_OV_CLEAR && ((pressed & ~(1u << BTN_REC)) || fm1_ms - u->ovl_t >= 3000u))
        r |= ovl_close(u);                      /* the CLEAR question: another button, or 3 s: kept */
    if (u->ovl == MV_OV_LONG && (pressed || fm1_ms - u->ovl_t >= 2000u))
        r |= ovl_close(u);                      /* REC refused: any button, or 2 s */
    if (u->ovl == MV_OV_MSG && u->ovl_disc && (pressed >> BTN_REC & 1u)) {   /* KEPT: REC discards (Kris 17 Dec) */
        u->lk_discard = 1;
        pressed &= ~(1u << BTN_REC);            /* (nothing armed, no CLEAR question) */
        r |= ovl_close(u);
    }
    if (u->ovl == MV_OV_MSG && (pressed || fm1_ms - u->ovl_t >= (u->ovl_disc ? 3000u : 2500u)))
        r |= ovl_close(u);                      /* a message: any button, or 2.5 s */
    if (PAGES[u->page].p[0] == P_LK && u->lk_prog != u->cur) lk_from(u);   /* (SEQ LINK: another program) */
#if MV_SEQ
    /* PLAY (Kris 6 Nov): the transport, both tracks from bar 1; stopping disarms (the ISR ends the notes) */
    {   /* (SEQ EDIT, Kris 16 Dec: PLAY is held as a modifier there, PLAY + K1 = SLIDE; it acts on its release when
         * it modified nothing) */
        int go = 0;
        if (pressed >> BTN_PLAY & 1u) {
            if (PAGES[u->page].p[0] == P_SQE) { u->play_down = 1; u->play_used = 0; }
            else go = 1;
        }
        if ((released >> BTN_PLAY & 1u) && u->play_down) { go = !u->play_used; u->play_down = 0; }
        if (go) {
            e->seq_ext = 0;                     /* (the panel's start: free, on TEMPO or the clock's tempo) */
            if (e->seq_run) { e->seq_run = 0; e->seq_arm = 0; }
            else e->seq_run = 1;
        }
    }
    /* REC: a tap arms / disarms the selected track (and starts the transport); held 1 s: CLEAR it? (REC: yes) */
    if (pressed >> BTN_REC & 1u) {
        u->rec_down = 1; u->rec_did = 0; u->rec_t = fm1_ms;
        if (u->ovl == MV_OV_CLEAR) {            /* yes: that track emptied (its notes end) */
            const uint8_t what = (uint8_t)(MV_SQC_ALL + u->ovl_clr % 3u);   /* ALL / NOTES / AUTO */
            if (u->ovl_track == 2u) e->seq_clear[0] = e->seq_clear[1] = what;   /* BOTH (Kris 17 Dec) */
            else e->seq_clear[u->ovl_track & 1u] = what;
            u->rec_did = 1;
            r |= ovl_close(u);
        }
    }
    if (u->rec_down && !u->rec_did && fm1_ms - u->rec_t >= 1000u) {
        u->rec_did = 1;
        u->ovl = MV_OV_CLEAR; u->ovl_t = fm1_ms; u->drawn_ovl = ~0u;
        u->ovl_track = (uint8_t)(u->panel == MV_UI_BOTH && e->perf[MV_PF_MODE] != MV_KEY_SINGLE ? 2u : mv_ui_track(u, e));
        u->ovl_clr = 0;                         /* (ALL first: as before; a knob picks NOTES or AUTO) */
        r |= MV_UI_PAGE;
    }
    if (released >> BTN_REC & 1u) {
        uint32_t t = mv_ui_track(u, e);
        if (u->rec_down && !u->rec_did && PAGES[u->page].p[0] == P_SQE) {   /* SEQ EDIT: a tap deletes (SEL held:
                                                   undo); nothing is armed from this page */
            if (u->sel_down) { u->se_undo = 1; u->sel_used = 1; } else u->se_del = 1;
        } else if (u->rec_down && !u->rec_did) {
            /* the track(s): PART SELECT's; BOTH in DUAL / SPLIT arms both (Kris 17 Dec: a split's two hands, each
             * into its part's track). (Kris 7 Nov, 1a) a factory clip over MV_SEQ_NEV events plays from flash but
             * cannot be copied to RAM to record over: refused, said */
            const uint32_t bits = u->panel == MV_UI_BOTH && e->perf[MV_PF_MODE] != MV_KEY_SINGLE ? 3u : 1u << t;
            uint32_t i, lng = 2u;
            for (i = 0; i < 2u; i++)
                if ((bits >> i & 1u) && !(e->seq_arm >> i & 1u) && e->seq.t[i].rom && e->seq.t[i].rom_n > MV_SEQ_NEV)
                    lng = i;
            if (lng < 2u) {
                u->ovl = MV_OV_LONG; u->ovl_t = fm1_ms; u->drawn_ovl = ~0u; u->ovl_track = (uint8_t)lng;
                r |= MV_UI_PAGE;
            } else {
                e->seq_arm = (uint8_t)((e->seq_arm & bits) == bits ? e->seq_arm & ~bits : e->seq_arm | bits);
                if ((e->seq_arm & bits) && !e->seq_run) { e->seq_ext = 0; e->seq_run = 1; }   /* armed: running */
            }
        }
        u->rec_down = 0;
    }
    if (pressed >> BTN_SEQ & 1u) u->page = (uint8_t)next_page(u, e, u->page, BTN_SEQ);   /* SEQ: its page */
#endif                                          /* (MV_SEQ 0: PLAY, REC and SEQ do nothing) */
    if (pressed & (1u << BTN_HOME)) u->page = 0;
    if (pressed >> BTN_SAVE & 1u) {             /* SAVE: its page (from the program playing); on it, do it */
        if (PAGES[u->page].p[0] == P_CL) {      /* (on the CLIP page: the clip's LOAD / SAVE, the page stays) */
            u->cl_act = (uint8_t)(u->cl_mode + 1u);
            r |= MV_UI_CLIP;
        } else if (PAGES[u->page].p[0] == P_LK) {   /* (on the LINK page: STORE / LOAD, the page stays) */
            u->lk_go = (uint8_t)(u->lk_act + 1u);
            r |= MV_UI_LINK;
        } else if (PAGES[u->page].btn != BTN_SAVE) {
            u->page = (uint8_t)page_of(BTN_SAVE);
            u->sv_to = u->cur; u->sv_pos = 0; u->sv_mode = 0;
        } else {
            u->act = (uint8_t)(MV_SV_WRITE + u->sv_mode); u->act_to = u->sv_to;
            if (u->act == MV_SV_INIT) {         /* INIT: the part(s) PANEL edits (SINGLE: UPPER), as the columns */
                int both;
                uint32_t part = ui_part(e, 0u, &both);
                u->act_to = (uint8_t)(both ? 2u : part);
            }
            r |= MV_UI_PROG;
            u->page = 0;                        /* done: home (the program's name and number show) */
        }
    }
    /* ARP: a tap switches the arp on / off; held 0.5 s, its pages (the next one if one is shown) */
    if (pressed >> BTN_ARP & 1u) { u->arp_down = 1; u->arp_did = 0; u->arp_t = fm1_ms; }
    if (u->arp_down && !u->arp_did && fm1_ms - u->arp_t >= 500u) {
        u->arp_did = 1;
        u->page = (uint8_t)next_page(u, e, u->page, BTN_ARP);
    }
    if (released >> BTN_ARP & 1u) {
        if (u->arp_down && !u->arp_did) { e->arpb[MV_ARP_ON] = (uint8_t)!e->arpb[MV_ARP_ON]; r |= MV_UI_SETTING; }
        u->arp_down = 0;
    }
    if (PAGES[u->page].p[0] == P_SQE && (pressed >> BTN_SEL & 1u)) {   /* SEQ EDIT: SEL held is a modifier .. */
        u->sel_down = 1; u->sel_used = 0; u->sel_knob = 0; u->sel_t = fm1_ms;
        pressed &= ~(1u << BTN_SEL);
    }
    if ((released >> BTN_SEL & 1u) && u->sel_down) {   /* .. on its release, if it modified nothing: its pages */
        if (!u->sel_used && fm1_ms - u->sel_t < MV_UI_LEGEND_MS) pressed |= 1u << BTN_SEL;   /* (held for the legend:
                                                   nothing) */
        u->sel_down = 0;
    }
    for (k = 0; k < 6u; k++)                    /* a section button: its next page (looping), or its first
                                                   (LAST PG ON: the one last shown in it) */
        if (pressed >> SECTION_BTN[k] & 1u) u->page = (uint8_t)next_page(u, e, u->page, SECTION_BTN[k]);
    if ((d = fm1_enc_take(ENC_ALGORITHM)) != 0) {   /* every page button by button, HOME between the ends */
        int32_t n = d < 0 ? -d : d;
        if (n > (int32_t)NPAGES) n = (int32_t)NPAGES;
        while (n-- > 0) u->page = (uint8_t)walk_step(e, u->page, d > 0);
    }
    if (u->page != old) {
        uint32_t c;
        u->redraw = 1; u->last = 0xFF;
        if (PAGES[u->page].p[0] == P_SQBAR || PAGES[u->page].p[0] == P_SQE) u->roll_fit = 1;   /* ROLL opened: its
                                                   rows fit the notes */
        u->sel_down = 0; u->play_down = 0;      /* (SEQ EDIT's modifiers: a new page, a new press) */
        if (PAGES[u->page].p[0] == P_LK) lk_from(u);   /* (SEQ LINK opened: the program's links) */
        for (c = 0; c < 4u; c++) (void)fm1_enc_take(ENC_KNOB1 + c);   /* nothing turned meanwhile lands here */
        return r | MV_UI_PAGE;
    }
    for (k = 0; k < 4u; k++) {                  /* KNOB1..4; a fast turn x 2 / 4 / 8 (mv_accel.h), not choices */
        uint32_t p = PAGES[u->page].p[k];
        if ((d = fm1_enc_take(ENC_KNOB1 + k)) == 0) continue;
        if (u->ovl == MV_OV_CLEAR) {            /* the CLEAR question: a knob picks what goes (ALL / NOTES / AUTO) */
            u->ovl_clr = (uint8_t)((u->ovl_clr + (d > 0 ? 1u : 2u)) % 3u);
            u->ovl_t = fm1_ms;                  /* (its 3 s start again) */
            r |= MV_UI_PAGE;
            continue;
        }
        if (u->ovl) r |= ovl_close(u);          /* a knob turned: the overlay goes, the page edits */
        if (p >= P_SQE && p < P_SQE + 4u) {     /* SEQ EDIT: gathered for the caller (no acceleration: a detent a step) */
            if (k == 0u && u->play_down) { u->se_slide = 1; u->play_used = 1; }
            else if (k < 2u && u->sel_down) { u->se_ds[k] = (int16_t)(u->se_ds[k] + d); u->sel_used = 1; u->sel_knob = 1; }
            else u->se_d[k] = (int16_t)(u->se_d[k] + d);
            u->last = (uint8_t)k; u->t_touch = fm1_ms;
            continue;
        }
        {                                       /* the speed: kept on every turn, used on numbers only (not
                                                   choices, MIDI CH or VOICES) */
            const int32_t da = mv_accel(&u->acc[k], d, fm1_ms);
            if ((IS_PATCH(p) || p == P_TEMPO || (p >= P_RV && p < P_RV + MV_RV_N) || (p >= P_ARP && p < P_ARP + MV_ARP_N))
                && !choice_name(p, 0))
                d = da;
        }
        r |= edit(u, e, k, d, midi_ch, out_ch);
    }
    if ((d = fm1_enc_take(ENC_SELECT)) != 0) {
        if (!u->clk_ext) {                      /* SELECT is TEMPO while no MIDI clock sets it (Kris 15 Nov): on every
                                                   screen, fast turns as the knobs (mv_accel.h), kept in flash as
                                                   GLOBAL TEMPO */
            const int32_t v0 = e->tempo, v = mv_clamp(v0 + mv_accel(&u->acc_tempo, d, fm1_ms), TEMPO_MIN, TEMPO_MAX);
            u->t_tempo = fm1_ms ? fm1_ms : 1u;
            if (v != v0) { e->tempo = (uint8_t)v; r |= MV_UI_SETTING; }
        } else if (u->last < 4u)                /* a clock rules the tempo: single steps on the last knob (decision 6) */
            r |= edit(u, e, u->last, d, midi_ch, out_ch);
    }
    return r;
}

/* ---- drawing: the header once a page, then a column or the edit line only when what it shows changed */

#define HEAD_H 24u                              /* the header: title, page n/m, the button that reaches it */
#define COL_Y 26u                               /* the columns: 4 x 60 px wide, 190 high (148 while the meter and
                                                   the status took the foot: they are on DEBUG now, Kris 3 Nov) */
#define COL_H 190u                              /* (a column, 60 x 190 = 11400 px, fits the canvas: CV_MAX) */
_Static_assert(60u * COL_H <= CV_MAX, "a column fits the canvas (platform.c's CV_MAX: 240 x 64 px)");
#define LINE_Y 220u                             /* the edit line: "FILTER CUTOFF 96" for 3 s (y 220-235) */

/* the part(s) a page edits in a layered program ("U", "L", "L+U"; PANEL), else 0: the pages of patch bytes
 * that are per part (not FX: the one chain; not GLO, ARP, SAVE) */
static const char *page_tag(const mv_ui_t *u, const mv_engine_t *e, const ui_page_t *pg)
{
    static const char *const TAG[3] = {"U", "L", "L+U"};
    int patch_page = pg->btn != BTN_FX && pg->btn != BTN_ARP && pg->btn != BTN_SAVE &&
                     !(pg->btn == BTN_GLO && !IS_PATCH(pg->p[0]) && pg->p[0] != P_GLIDE);   /* (PLAY MODE is the part's,
                                                   3/3 too; PERFORM, GLOBAL not) */
    return patch_page && e->perf[MV_PF_MODE] != MV_KEY_SINGLE ? TAG[u->panel % 3u] : 0;
}
static uint32_t tag_key(const mv_ui_t *u, const mv_engine_t *e, const ui_page_t *pg)
{
    const char *t = page_tag(u, e, pg);
    uint32_t n, i = page_sub(e, pg, &n);        /* (and the header's "1/2", 3a: a wave change redraws it) */
    return (t ? 1u + (uint32_t)(t[0] == 'L') + (uint32_t)(t[1] == '+') : 0u) | n << 4 | i << 8;
}

/* tag: the part(s) the page edits ("L", "U", "L+U") in a layered program, else 0 */
static void draw_header(const mv_engine_t *e, const ui_page_t *pg, const char *tag)
{
    int32_t x;
    uint32_t n, i = page_sub(e, pg, &n);        /* (counted from the pages shown, 3a) */
    cv_begin(240, HEAD_H, C_BLACK);
    x = cv_text(6, 3, &FONT_S, pg->title, C_HI);
    if (n > 1u) {
        char sub[4] = {(char)('1' + i), '/', (char)('0' + n), 0};
        x = cv_text(x + 8, 3, &FONT_S, sub, C_AMB);
    }
    if (tag) cv_text(x + 8, 3, &FONT_S, tag, C_WHITE);   /* (the part: white, it changes what the knobs edit) */
    cv_text(234 - text_w(&FONT_S, btn_name(pg->btn)), 3, &FONT_S, btn_name(pg->btn), C_DIM);
    cv_rect(0, (int32_t)HEAD_H - 2, 240, 1, C_LINE);
    cv_blit(0, 0);
}

/* FONT_L (16 x 32) has ASCII 32..95 only: no lower case ("dB" -> FONT_S) */
static int fits_large(const char *s)
{
    uint32_t i;
    for (i = 0; s[i]; i++) if (s[i] > 95 || i >= 3u) return 0;
    return 1;
}

static void draw_column(uint32_t col, const char *label, const char *val, uint32_t mode, int32_t fill, int sel)
{
    const int32_t w = 60;
    cv_begin(60, COL_H, C_BLACK);
    if (col) cv_rect(0, 4, 1, (int32_t)COL_H - 8, C_LINE);   /* a rule between the columns */
    if (*label) cv_text((w - text_w(&FONT_S, label)) / 2, 2, &FONT_S, label, sel ? C_WHITE : C_GRAY);
    if (*val) {
        const felucca_font_t *f = fits_large(val) ? &FONT_L : &FONT_S;
        cv_text((w - text_w(f, val)) / 2, f == &FONT_L ? 22 : 30, f, val, sel ? C_WHITE : C_HI);
    }
    if (mode != BAR_NONE) {                     /* the bar: an outline, filled from the bottom or the middle */
        const int32_t bx = 21, by = 62, bw = 18, bh = (int32_t)COL_H - 66, in = bh - 4;
        uint16_t c = sel ? C_HI : C_AMB;
        cv_rect(bx, by, bw, 1, C_LINE); cv_rect(bx, by + bh - 1, bw, 1, C_LINE);
        cv_rect(bx, by, 1, bh, C_LINE); cv_rect(bx + bw - 1, by, 1, bh, C_LINE);
        if (mode == BAR_UP) {
            int32_t h = fill * in / 1000;
            if (h > 0) cv_rect(bx + 2, by + 2 + in - h, bw - 4, h, c);
        } else {
            int32_t mid = by + bh / 2, h = (fill < 0 ? -fill : fill) * (in / 2) / 1000;
            cv_rect(bx + 1, mid, bw - 2, 1, C_DIM);
            if (h > 0) cv_rect(bx + 2, fill < 0 ? mid + 1 : mid - h, bw - 4, h, c);
        }
    }
    cv_blit(col * 60u, COL_Y);
}

/* a key of what a column shows (FNV-1a over the text, the bar, the highlight): redrawn only when it changes */
static uint32_t show_key(const char *a, const char *b, int32_t fill, uint32_t extra)
{
    uint32_t h = 2166136261u;
    for (; *a; a++) h = (h ^ (uint8_t)*a) * 16777619u;
    h = (h ^ 0xFFu) * 16777619u;
    for (; *b; b++) h = (h ^ (uint8_t)*b) * 16777619u;
    return (h ^ (uint32_t)fill) * 16777619u ^ extra;
}

void mv_ui_draw(mv_ui_t *u, const mv_engine_t *e, uint32_t midi_ch)
{
    const ui_page_t *pg = &PAGES[u->page];
    uint32_t k, key, mode;
    int32_t fill;
    char val[8], line[32];
    int fresh = fm1_ms - u->t_touch < 3000u;    /* the last edit is still highlighted / on the line */
    if (!u->redraw && tag_key(u, e, pg) != u->drawn_tag) {   /* the mode or PANEL moved: the header's tag */
        draw_header(e, pg, page_tag(u, e, pg));
        u->drawn_tag = tag_key(u, e, pg);
    }
    if (u->redraw) {
        draw_header(e, pg, page_tag(u, e, pg));
        u->drawn_tag = tag_key(u, e, pg);
        for (k = 0; k < 4u; k++) u->drawn[k] = ~0u;
        u->drawn_line = ~0u;
        u->redraw = 0;
    }
    if (pg->p[0] == P_DEBUG || pg->p[0] == P_SQBAR || pg->p[0] == P_SQE) return;   /* DEBUG, ROLL: the header only; mvance.c draws the
                                                   rest (mv_debug.c, mv_roll.c) */
    for (k = 0; k < 4u; k++) {
        uint32_t p = col_p(e, pg, k);           /* (a column not in use: empty, 2a) */
        int sel = fresh && u->last == k;
        const char *label = p == P_NONE ? "" : col_label(e, p);
        if (p == P_NONE) { val[0] = 0; mode = BAR_NONE; fill = 0; }
        else col_value(e, p, midi_ch, val, &mode, &fill);
        key = show_key(label, val, fill, mode << 1 | (uint32_t)sel);
        if (key != u->drawn[k]) { draw_column(k, label, val, mode, fill, sel); u->drawn[k] = key; u->drawn_sv = ~0u; }
    }
    if (pg->btn == BTN_SAVE) {                  /* the SAVE page's two lines, over the columns (a column redraw
                                                   clears them: drawn_sv is reset then) */
        static const char *const WHAT[4] = {"OVER ", "SWAP ", "RESET ", "INIT "};
        char a[32], b[32];
        const uint8_t *nm = e->patch.b, *tn;
        uint32_t i, j = 0, t = u->sv_to;
        for (i = 0; i < 5u; i++) a[j++] = "NAME "[i];   /* the name as edited, the cursor's character in [ ] */
        for (i = 0; i < MV_PROG_NAME; i++) {
            if (i == u->sv_pos) a[j++] = '[';
            a[j++] = (char)(nm[i] >= 32u && nm[i] <= 126u ? nm[i] : '?');
            if (i == u->sv_pos) a[j++] = ']';
        }
        a[j] = 0;
        tn = u->sv_mode == 2u ? MV_FACTORY[t] : mv_prog_get(u->prog, t)->b;   /* what TO holds (or will) */
        for (i = 0, j = 0; WHAT[u->sv_mode & 3u][i]; i++) b[j++] = WHAT[u->sv_mode & 3u][i];
        if (u->sv_mode == 3u) {                 /* INIT: the sound being edited, not a slot */
            int both;
            const char *w = ui_part(e, 0u, &both) == MV_PART_LO ? "LOWER" : both ? "BOTH" : "UPPER";
            for (i = 0; w[i]; i++) b[j++] = w[i];
        } else {
            b[j++] = (char)('0' + (t + 1u) / 10u); b[j++] = (char)('0' + (t + 1u) % 10u); b[j++] = ' ';
            for (i = 0; i < MV_PROG_NAME; i++) b[j++] = (char)(tn[i] >= 32u && tn[i] <= 126u ? tn[i] : '?');
        }
        b[j] = 0;
        key = show_key(a, b, 0, u->sv_mode);
        if (key != u->drawn_sv) {
            draw_text_box(0, COL_Y + 76u, 240, &FONT_S, a, C_HI, 1);
            draw_text_box(0, COL_Y + 104u, 240, &FONT_S, b, C_AMB, 1);
            u->drawn_sv = key;
        }
    }
#if MV_SEQ
    if (pg->p[0] == P_CL) {                     /* the CLIP page's two lines (as SAVE's): the name, what SAVE will do
                                                   (or what the last one came to, for 2 s) */
        static const char TRK[2] = {'U', 'L'};   /* the track letters */
        char a[32], b[40];
        const mv_clip_info_t *d = u->clips && u->cl_sel < MV_CLIP_N ? &u->clips->dir[u->cl_sel] : 0;
        const mv_fclip_t *f = mv_clip_factory(u->cl_sel);
        uint32_t i, j = 0, k = u->cl_sel + 1u, t = mv_ui_track(u, e), msg = fm1_ms - u->cl_msg_t < 2000u ? u->cl_msg : 0u;
        const char *w;
        if (f) {                                /* a factory clip: its name (not editable) */
            for (i = 0; f->name[i] && i < 16u; i++) a[j++] = f->name[i];
        } else {
            for (i = 0; i < 5u; i++) a[j++] = "NAME "[i];   /* the name as edited, the cursor's character in [ ] */
            for (i = 0; i < MV_CLIP_NAME; i++) {
                if (i == u->cl_pos) a[j++] = '[';
                a[j++] = u->cl_name[i];
                if (i == u->cl_pos) a[j++] = ']';
            }
        }
        a[j] = 0;
        j = 0;
        if (msg == MV_CLM_BUSY) w = "ANOTHER SAVE WAITS";
        else if (msg == MV_CLM_RO || (f && u->cl_mode == MV_CL_SAVE)) w = "FACTORY: LOAD ONLY";
        else if (f && !msg) w = mv_clip_tag(u->cl_sel, &i) == 'P' ? "LOAD P" : "LOAD F";
        else if (u->clips && u->clips->err) w = "WRITE FAILED";
        else if (u->clips && u->clips->pend == u->cl_sel) w = "WRITTEN AT STOP";
        else if (msg == MV_CLM_LOADED) w = "LOADED > ";
        else if (msg == MV_CLM_EMPTY) w = "EMPTY: NOTHING";
        else if (msg == MV_CLM_LONG) w = "TOO LONG TO SAVE";
        else if (msg == MV_CLM_FULL) w = "CLIP MEMORY FULL";
        else if (u->cl_mode == MV_CL_LOAD) w = d && d->used ? "LOAD " : "EMPTY ";
        else w = "SAVE ";
        for (; *w; w++) b[j++] = *w;
        if (msg == MV_CLM_LOADED) b[j++] = TRK[t];
        else if (f) {                           /* LOAD F5 > L, LOAD P3 > U (SAVE: the line above says it cannot) */
            if (!msg && u->cl_mode == MV_CL_LOAD) {
                uint32_t fk;
                (void)mv_clip_tag(u->cl_sel, &fk);
                if (fk >= 10u) b[j++] = (char)('0' + fk / 10u);
                b[j++] = (char)('0' + fk % 10u);
                b[j++] = ' '; b[j++] = '>'; b[j++] = ' '; b[j++] = TRK[t];
            }
        } else if (!msg && !(u->clips && (u->clips->err || u->clips->pend == u->cl_sel))) {
            if (u->cl_mode == MV_CL_SAVE) { b[j++] = TRK[t]; b[j++] = ' '; b[j++] = '>'; b[j++] = ' '; }
            b[j++] = (char)('0' + k / 10u); b[j++] = (char)('0' + k % 10u);
            if (d && d->used) {                 /* its name (SAVE: the one it replaces) */
                b[j++] = ' ';
                for (i = 0; i < MV_CLIP_NAME; i++) b[j++] = d->name[i];
                if (u->cl_mode == MV_CL_LOAD) { b[j++] = ' '; b[j++] = '>'; b[j++] = ' '; b[j++] = TRK[t]; }
            }
        }
        b[j] = 0;                               /* (at most 5 + 4 + 2 + 7 + 4 = 22) */
        key = show_key(a, b, (int32_t)msg, u->cl_mode);
        if (key != u->drawn_sv) {
            draw_text_box(0, COL_Y + 76u, 240, &FONT_S, a, C_HI, 1);
            draw_text_box(0, COL_Y + 104u, 240, &FONT_S, b, C_AMB, 1);
            u->drawn_sv = key;
        }
    }
#endif
    line[0] = 0;                                /* the edit line: "FILTER CUTOFF 96" */
    if (u->t_tempo && fm1_ms - u->t_tempo < 3000u && (int32_t)(u->t_tempo - u->t_touch) >= 0) {   /* SELECT's tempo */
        static const char T[] = "TEMPO ";
        uint32_t i;
        for (i = 0; T[i]; i++) line[i] = T[i];
        num(line + i, e->tempo, 0);             /* ("TEMPO 120") */
    } else if (fresh && u->last < 4u && col_p(e, pg, u->last) != P_NONE) {   /* (a column gone since: no line) */
        const char *a;
        uint32_t i = 0, p = pg->p[u->last];
        col_value(e, p, midi_ch, val, &mode, &fill);
        for (a = pg->title; *a; a++) line[i++] = *a;
        line[i++] = ' ';
        for (a = col_label(e, p); *a; a++) line[i++] = *a;
        line[i++] = ' ';
        for (a = val; *a; a++) line[i++] = *a;   /* (<= 10 + 1 + 7 + 1 + 7: fits 32) */
        line[i] = 0;
    } else if (pg->p[0] == P_TOUCH) {           /* KEYS: live, "VEL 87  CTRL 40" (to set CURVE and SENS by) */
        static const char V[] = "VEL ", C[] = "  CTRL ", O[] = "TOUCH OFF";
        uint32_t i = 0, j;
        if (!u->touch) { for (j = 0; O[j]; j++) line[i++] = O[j]; line[i] = 0; }
        else {
            for (j = 0; V[j]; j++) line[i++] = V[j];
            if (fk_touch_last_vel()) num(line + i, (int32_t)fk_touch_last_vel(), 0); else { line[i] = '-'; line[i + 1] = 0; }
            while (line[i]) i++;
            for (j = 0; C[j]; j++) line[i++] = C[j];
            num(line + i, (int32_t)e->ctl, 0);
        }
    }
    key = show_key(line, "", 0, 0);
    if (key != u->drawn_line) { draw_text_box(0, LINE_Y, 240, &FONT_S, line, C_AMB, 1); u->drawn_line = key; }
}

/* the overlay (PART SELECT, the CLEAR question): a box over the page, drawn only when what it shows changed */
void mv_ui_overlay_draw(mv_ui_t *u, const mv_engine_t *e)
{
    static const char *const PART[3] = {"UPPER", "LOWER", "BOTH"};
    const char *title, *val, *hint;
    uint32_t key;
    if (u->ovl == MV_OV_PART) {
        int single = e->perf[MV_PF_MODE] == MV_KEY_SINGLE;
        title = "PART SELECT";
        val = single ? "SINGLE" : PART[u->panel % 3u];
        hint = single ? "ONE PART ONLY" : "OCT- L  OCT+ U  BOTH L+U";
    } else if (u->ovl == MV_OV_MSG) {
        title = u->ovl_a; val = u->ovl_b; hint = u->ovl_c;
    } else if (u->ovl == MV_OV_LONG) {
        title = "TOO LONG TO RECORD";
        val = u->ovl_track == MV_PART_LO ? "LOWER" : "UPPER";
        hint = "OVER 256 NOTES: PLAY ONLY";
    } else {
        static const char *const WHAT[3][3] = {{"UPPER ALL", "UPPER NOTES", "UPPER AUTO"},
                                               {"LOWER ALL", "LOWER NOTES", "LOWER AUTO"},
                                               {"BOTH ALL", "BOTH NOTES", "BOTH AUTO"}};
        title = u->ovl_track == 2u ? "CLEAR TRACKS?" : "CLEAR TRACK?";
        val = WHAT[u->ovl_track > 2u ? 0u : u->ovl_track][u->ovl_clr % 3u];
        hint = "REC CLEARS  KNOB: WHAT";
    }
    key = show_key(title, val, (int32_t)u->ovl, 0);
    if (key == u->drawn_ovl) return;
    u->drawn_ovl = key;
    cv_begin(240, 64, C_BLACK);                 /* (FONT_L: upper case only, as these are) */
    cv_rect(0, 0, 240, 1, C_LINE); cv_rect(0, 63, 240, 1, C_LINE);
    cv_text((240 - text_w(&FONT_S, title)) / 2, 4, &FONT_S, title, C_GRAY);
    cv_text((240 - text_w(&FONT_L, val)) / 2, 26, &FONT_L, val, C_WHITE);
    cv_blit(0, 72);
    cv_begin(240, 20, C_BLACK);
    cv_text((240 - text_w(&FONT_S, hint)) / 2, 2, &FONT_S, hint, C_AMB);
    cv_blit(0, 144);
}

#ifdef DINGHY_HOST
/* ---- host only: the page table as JSON (tests/run_host.sh with MV_DUMP_PAGES=file; tools/gen_cheatsheet.py).
 * The cheat sheet is made from this, so it shows the panel exactly as the firmware has it: the pages in their
 * order, the button that reaches each, what KNOB1..4 edit, their ranges, choice names and CCs. Never in the
 * firmware (the device build has no DINGHY_HOST) */
static void dump_str(FILE *f, const char *s)
{
    fputc('"', f);
    for (; *s; s++) { if (*s == '"' || *s == '\\') fputc('\\', f); fputc(*s, f); }
    fputc('"', f);
}

/* the choice names of p over min..max, as a JSON list; 0 when p is a number */
static int dump_choices(FILE *f, uint32_t p, int32_t lo, int32_t hi)
{
    int32_t v;
    if (!choice_name(p, (uint32_t)lo)) return 0;
    fputs(", \"choices\": [", f);
    for (v = lo; v <= hi; v++) { if (v > lo) fputs(", ", f); dump_str(f, choice_name(p, (uint32_t)v)); }
    fputc(']', f);
    return 1;
}

static void mv_ui_dump(const char *path, mv_engine_t *e)
{
    static const uint8_t WAVE_OF[4] = {30, 30, 33, 33};   /* OSC1 CTRL1/2, OSC2 CTRL1/2: the wave byte their label follows */
    FILE *f = fopen(path, "w");
    uint32_t i, k, w;
    if (!f) return;
    fputs("{\"pages\": [\n", f);
    for (i = 0; i < NPAGES; i++) {              /* (HOME too: its knobs) */
        const ui_page_t *g = &PAGES[i];
        fprintf(f, "  {\"title\": "); dump_str(f, g->title);
        fprintf(f, ", \"button\": "); dump_str(f, btn_name(g->btn));
        fprintf(f, ", \"sub\": %u, \"nsub\": %u, \"knobs\": [", g->sub + 1u, g->nsub);
        for (k = 0; k < 4u; k++) {
            uint32_t p = g->p[k];
            int32_t lo = 0, hi = 127, centre = -1;
            const char *kind = "number";
            if (k) fputs(", ", f);
            if (p == P_NONE || p == P_DEBUG) { fputs("null", f); continue; }
            fprintf(f, "\n    {\"p\": %u, \"label\": ", p);
            dump_str(f, i == 0u ? HOME_LABEL[k] : col_label(e, p));
            if (IS_PATCH(p)) {
                const mv_param_t *d = &MV_PARAMS[MV_PARAM_AT[p]];
                lo = d->min; hi = d->max;
                if (d->disp == MV_D_SIGNED || d->disp == MV_D_CENT || d->disp == MV_D_RANGE) { kind = "signed"; centre = d->centre; }
                fprintf(f, ", \"byte\": %u, \"global\": false", p);
                if (d->cc != MV_NONE) fprintf(f, ", \"cc\": %u", d->cc);
                if (p == 31u || p == 32u || p == 37u || p == 38u) {   /* the label follows the wave */
                    uint32_t wb = WAVE_OF[(p == 31u ? 0u : p == 32u ? 1u : p == 37u ? 2u : 3u)];
                    uint8_t keep = e->patch.b[wb];
                    const mv_param_t *wd = &MV_PARAMS[MV_PARAM_AT[wb]];
                    fputs(", \"per_wave\": {", f);
                    for (w = wd->min; w <= wd->max; w++) {
                        e->patch.b[wb] = (uint8_t)w;
                        if (w > wd->min) fputs(", ", f);
                        dump_str(f, choice_name(wb, w)); fputs(": ", f); dump_str(f, col_label(e, p));
                    }
                    fputc('}', f);
                    e->patch.b[wb] = keep;
                }
            } else {
                fprintf(f, ", \"global\": %s", (p >= P_PF && p < P_PF + MV_PF_N) || p == P_LSYNC || p == P_GLIDE || p == P_CSYNC ||
                        p == P_DSYNC ||
                        (p >= P_SQBAR && p <= P_SQROOT) || (p >= P_SQE && p < P_SQE + 4u) || (p >= P_LK && p < P_LK + 4u) || (p >= P_CL && p < P_CL + 4u) ? "false" : "true");   /* (PERFORM, SYNC: the program's; ROLL's
                                                   view and ROOT: neither the program's nor kept) */
                if (p == P_MIDICH) { lo = 0; hi = 16; }
                else if (p == P_VOICES) { lo = 1; hi = (int32_t)MV_NV; }
                else if (p == P_TEMPO) { lo = TEMPO_MIN; hi = TEMPO_MAX; }
                else if (p == P_OUTG) { lo = 0; hi = (int32_t)MV_OUTG_N - 1; }
                else if (IS_MIDI(p)) { lo = 0; hi = 1; }
                else if (p == P_CHMODE) { lo = 0; hi = 1; }   /* MIDI 1/2, 2/2 (Kris 14 Dec) */
                else if (p == P_GCHLO || p == P_GCHUP) { lo = 1; hi = (int32_t)MV_CH_OFF; }
                else if (p == P_NOTEIN) { lo = 0; hi = (int32_t)MV_IN_N - 1; }
                else if (p == P_CLKSRC) { lo = 0; hi = (int32_t)MV_CLK_N - 1; }
                else if (p == P_TOUCH || p == P_PVELO || p == P_PGMEM || (p == P_USB_K && p != P_NONE) || p == P_ARPSYNC) { lo = 0; hi = 1; }   /* KEYS, LAST PG, ARP SYNC */
                else if (p == P_VCURVE || p == P_PSENS) { lo = -5; hi = 5; centre = 0; }
                else if (p >= P_ARP && p < P_ARP + MV_ARP_N) { lo = MV_ARP_MIN[p - P_ARP]; hi = MV_ARP_MAX[p - P_ARP]; }
                else if (p == P_RV + MV_RV_FREEZE) { lo = 0; hi = 1; }
                else if (p == P_SV + 0u) { lo = 1; hi = MV_NPROG; }
                else if (p == P_SV + 1u) { lo = 1; hi = MV_PROG_NAME; }
                else if (p == P_SV + 2u) { lo = 32; hi = 125; kind = "char"; }
                else if (p == P_SV + 3u) { lo = 0; hi = 3; }
                else if (p == P_PANEL) { lo = 0; hi = 2; }
                else if (p == P_LSYNC) { lo = 0; hi = (int32_t)MV_LFO1_SYNC_N - 1; }
                else if (p == P_GLIDE) { lo = 0; hi = (int32_t)MV_GLIDE_N - 1; }
                else if (p == P_CSYNC) { lo = 0; hi = (int32_t)MV_CSYNC_N - 1; }
                else if (p == P_DSYNC) { lo = 0; hi = (int32_t)MV_DSYNC_N - 1; }
                else if (p == P_SQLEN) { lo = 1; hi = (int32_t)MV_SEQ_MAXBAR; }
                else if (p == P_SQBAR) { lo = 1; hi = (int32_t)MV_SEQ_MAXBAR; }
                else if (p == P_SQPITCH) { lo = 0; hi = 128 - (int32_t)MV_ROLL_ROWS; }
                else if (p == P_SQROOT) { lo = 0; hi = 127; }
                else if (p >= P_SQE && p < P_SQE + 4u) { lo = -1; hi = 1; kind = "turn"; }   /* (SEQ EDIT: each detent an edit) */
                else if (p == P_LK + 0u || p == P_LK + 1u) { lo = 0; hi = MV_CLIP_N; }   /* (NONE, the user clips; then P ..) */
                else if (p == P_LK + 2u) { lo = 0; hi = (int32_t)MV_LT_N - 1; }
                else if (p == P_LK + 3u) { lo = 0; hi = 1; }
                else if (p == P_CL + 0u) { lo = 1; hi = MV_CLIP_N; }   /* (the user clips: the factory ones
                                                   are local to a build, not the public sheet's) */
                else if (p == P_CL + 1u) { lo = 1; hi = MV_CLIP_NAME; }
                else if (p == P_CL + 2u) { lo = 32; hi = 125; kind = "char"; }
                else if (p == P_CL + 3u) { lo = 0; hi = 1; }
                else if (p >= P_SQ && p < P_SQ + MV_SQ_N) { lo = MV_SQ_MIN[p - P_SQ]; hi = MV_SQ_MAX[p - P_SQ]; }
                else if (p >= P_CK && p < P_CK + MV_CK_N) { lo = MV_CK_MIN[p - P_CK]; hi = MV_CK_MAX[p - P_CK]; }
                else if (p >= P_PF && p < P_PF + MV_PF_N) {
                    static const uint8_t TOP[MV_PF_N] = {2, 127, 127, 6, 16, 16, 3, MV_LFO1_SYNC_N - 1u,
                                                         MV_LFO1_SYNC_N - 1u, MV_DSYNC_N - 1u, MV_DSYNC_N - 1u,
                                                         MV_CSYNC_N - 1u, MV_CSYNC_N - 1u, MV_GLIDE_N - 1u,
                                                         MV_GLIDE_N - 1u};
                    lo = 0; hi = TOP[p - P_PF];
                }
            }
            if (dump_choices(f, p, lo, hi)) kind = "choice";
            fprintf(f, ", \"kind\": \"%s\", \"min\": %d, \"max\": %d", kind, (int)lo, (int)hi);
            if (centre >= 0) fprintf(f, ", \"centre\": %d", (int)centre);
            fputc('}', f);
        }
        fprintf(f, "]}%s\n", i + 1u < NPAGES ? "," : "");
    }
    fprintf(f, "], \"programs\": %u, \"voices\": %u}\n", (unsigned)MV_NPROG, (unsigned)MV_NV);
    fclose(f);
}
#endif

/* ---- the simulator only (DINGHY_WEBSIM): the tiles (mv_ui.h; sim/mv_tiles.c draws them with mv_ui_draw on a copy of
 * the panel). Nothing here changes what the device or the host build does: neither defines DINGHY_WEBSIM */
#if defined(DINGHY_WEBSIM)
uint32_t mv_ui_npages(void) { return (uint32_t)NPAGES; }
int mv_ui_page_tile(uint32_t i)
{
    const ui_page_t *g;
    if (i == 0u || i >= NPAGES) return 0;       /* (HOME: mv_home.c draws it) */
    g = &PAGES[i];
    return g->btn != BTN_SAVE && g->p[0] != P_DEBUG && g->p[0] != P_SQBAR && g->p[0] != P_SQE && g->p[0] != P_CL;   /* (SAVE, CLIP: their
                                                   lines are the panel's state; ROLL, DEBUG: mvance.c draws them) */
}
const char *mv_ui_page_title(uint32_t i) { return i < NPAGES ? PAGES[i].title : ""; }
const char *mv_ui_page_btn(uint32_t i) { return i < NPAGES ? btn_name(PAGES[i].btn) : ""; }
uint32_t mv_ui_page_sub(uint32_t i) { return i < NPAGES ? (uint32_t)PAGES[i].sub | (uint32_t)PAGES[i].nsub << 8 : 0u; }

int mv_ui_goto(mv_ui_t *u, uint32_t i)
{
    uint32_t c;
    if (!mv_ui_page_tile(i)) return -1;
    if (u->page == i) return 0;
    u->page = (uint8_t)i;                       /* as mv_ui_input does when a button moves the page: */
    u->redraw = 1; u->last = 0xFF;
    for (c = 0; c < 4u; c++) (void)fm1_enc_take(ENC_KNOB1 + c);   /* nothing turned before lands on the new page */
    return 1;
}

uint32_t mv_ui_page_key(const mv_ui_t *u, const mv_engine_t *e, uint32_t i, uint32_t midi_ch)
{
    const ui_page_t *pg;
    uint32_t k, h, mode, last;
    int32_t fill;
    char val[8];
    if (i >= NPAGES) return 0;
    pg = &PAGES[i];
    /* the highlight: only on the page showing, for 3 s after an edit (as mv_ui_draw's "fresh") */
    last = i == u->page && fm1_ms - u->t_touch < 3000u ? u->last : 0xFFu;
    h = (2166136261u ^ i) * 16777619u ^ tag_key(u, e, pg);
    for (k = 0; k < 4u; k++) {                  /* the same key mv_ui_draw keeps per column */
        uint32_t p = col_p(e, pg, k);
        const char *label = p == P_NONE ? "" : col_label(e, p);
        if (p == P_NONE) { val[0] = 0; mode = BAR_NONE; fill = 0; }
        else col_value(e, p, midi_ch, val, &mode, &fill);
        h = (h ^ show_key(label, val, fill, mode << 1 | (uint32_t)(last == k))) * 16777619u;
    }
    return h;
}
#endif
