/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance panel: the JP-8080's sections as pages on the FM-1 (Kris, 1 Nov 2026: fm1-port/mvance-panel-layout-
 * proposal-2026-11-01.md, decisions 1-7).
 *
 *   pages     the JE-8086's regions, in the JP-8080's panel order: LFO (3; the third: LFO1 SYNC of the part edited,
 *             Kris 5 Nov), OSC 1, OSC 2 (2), OSC COMMON, PITCH ENV,
 *             FILTER (2), FILTER ENV, AMP, AMP ENV, TONE, MULTI-FX, DELAY, REVERB (2: LEVEL SIZE HI DAMP LO DAMP /
 *             LOWPASS HIPASS FREEZE; global settings, not the patch's, no CC), PLAY MODE (2), GLOBAL (MIDI CH,
 *             VOICES, TEMPO), MIDI, KEYS (TOUCH, CURVE, SENS, VELO SW: Kris 22 Nov) and ARP (2: global settings)
 *             (MIDI channel, voice limit: not in the patch). KNOB1..4 edit the page's 4 parameters, left to right;
 *             a spare 4th knob stays empty (decision 3)
 *   buttons   a section button steps through its pages, looping (Kris's idea): LFO, EDIT (OSC 1 > OSC 2 > OSC 2 >
 *             OSC COMMON), ENV (PITCH > FILTER > AMP), SEL (FILTER > FILTER > AMP), FX (TONE > MULTI-FX > DELAY >
 *             REVERB > REVERB: the JP's effects section and the M-vance reverb; AMP moved to SEL, Kris 1 Nov 4a;
 *             REVERB 2 Nov R4a), GLO (PLAY MODE > GLOBAL); ARP: a tap the arp on / off (lit when on), a hold its
 *             pages (ARP 1/2 MODE RATE OCTAVE GATE, 2/2 HOLD SWING CHANCE ORDER: Skiff's arp, mv_arp.h);
 *             SAVE (Kris 2 Nov: rename, reorder, edit the programs): its page: TO (the slot), CURSOR and CHAR (the
 *             name, patch bytes 0..15), MODE WRITE (the patch as edited into TO: also a copy to another slot) /
 *             SWAP (the program playing and TO trade places: the reorder) / FACTORY (TO back to the factory set's);
 *             SAVE again does it (the caller: mv_prog), any other button leaves;
 *             HOME: the home screen. ALGORITHM walks every page button by button (LFO EDIT ENV SEL FX GLO ARP
 *             SEQ, HOME between the ends; not SAVE: Kris 18 Dec). GLOBAL 2/2 LAST PG ON (default OFF): a section
 *             button opens on the page last shown in that section (after power-up the first). SELECT: single steps on the last
 *             parameter touched (decision 6)
 *   screen    the family's look (the platform's fonts and palette roles: labels grey, values bright, rules dim,
 *             the knob being turned white): a header, 4 columns of 60 px (label, value, a bar for numbers; just
 *             the value for choices, decision 4), a line with the last edit
 *   MIDI out  every edit that has a JP MODE2 CC goes out on it (decision 5), so a DAW records the panel
 *   PERFORM   (GLO, after PLAY MODE; Kris 3 Nov, layer / split) 1/2 MODE (SINGLE / DUAL / SPLIT), SPLIT (a note;
 *             touch it, then press a key: that key), BALANCE, PANEL (the part the pages edit: UPPER / LOWER /
 *             BOTH; the header shows U / L / L+U); 2/2 VOICES (LOWER + UPPER, 1+7 .. 7+1), ARP (the part(s) the
 *             arp plays: AUTO / UPPER / LOWER / BOTH), CH LO, CH UP (GLOBAL or 1..16). TONE, MULTI-FX and
 *             DELAY are the one chain: they always edit UPPER's bytes
 *   SEQ       (Kris 6 Nov, phase 1 of fm1-port/mvance-sequencer-proposal-2026-11-06.md; mv_seq.h) SEQ: its page,
 *             LENGTH (the selected track's: PANEL's part, BOTH both) · QUANT · MUTE L · MUTE U, global settings.
 *             PLAY: the transport on / off (both tracks, from bar 1). REC: a tap arms / disarms the selected track
 *             (UPPER, or LOWER when PANEL says LOWER; starts the transport when stopped), held 1 s it asks to
 *             CLEAR that track (REC again: cleared; any other button, or 3 s: kept). A knob turned meanwhile picks
 *             what goes: ALL, NOTES or AUTO (the automation points: Kris 20 Nov)
 *   ROLL      (Kris 6 Nov, phase 2) SEQ 2/2: the selected track's notes as a piano roll (mv_roll.h), one bar at a
 *             time; KNOB1 BAR (while stopped: running, it follows the playhead), KNOB2 PITCH (the rows; fitted to
 *             the notes when the page opens), KNOB3 TRANSPOSE (OFF / LOWER / UPPER / BOTH, global), KNOB4 ROOT (the
 *             selected track's)
 *   CLIP      (Kris 6 Nov, phase 3) SEQ 3/3: CLIP (1..12, with its name; then the factory clips F1, F2 .., LOAD
 *             only: Kris 7 Nov), CURSOR and CHAR (the name, 6 characters),
 *             MODE LOAD / SAVE; SAVE does it (as on the SAVE page): LOAD that clip into the selected track, or SAVE
 *             the selected track as that clip, named (written to flash at the next STOP, when nothing sounds)
 *   PART      (Kris 6 Nov, 1a / 2a) OCT- or OCT+ steps the octave at once; the other one pressed while the first is
 *             held undoes that step and opens PART SELECT: OCT- LOWER, OCT+ UPPER, both BOTH. It sets PANEL (so
 *             every page and the CCs follow) and with it the track REC acts on. Any other button, or 2 s with
 *             nothing touched, closes it. In SINGLE it shows SINGLE and changes nothing
 *
 * Main loop only (never the ISR). The patch bytes it writes are read by the engine live. It is #included into
 * mvance.c (the unity build): it draws with the platform's gfx.c and sends with platform.c's midi_send. */
#pragma once
#include <stdint.h>
#include "mv_voice.h"
#include "mv_prog.h"
#include "mv_clip.h"
#include "mv_sedit.h"
#include "mv_link.h"                           /* the programs' sequence links (Kris 16 Dec): the LINK page */                          /* SEQ EDIT (Kris 16 Dec): the page reads its cursor */
#include "mv_build.h"                           /* MV_UI_KIT: the screen kit's settings below */
#include "mv_accel.h"                           /* the knobs' acceleration by turning speed (Kris 17 Dec) */
#if BOARD_SMK37
#include "mv_fader.h"                           /* the SMK-37's faders: banks, pickup (Kris 28 Nov, #6) */
#endif

typedef struct {
    uint8_t page;                               /* 0 = HOME, else an index into the page table */
    uint8_t last;                               /* the column last touched (0..3), 0xFF none */
    uint8_t redraw;                             /* the whole page (header and columns) on the next draw */
    uint32_t t_touch;                           /* fm1_ms of the last edit (the edit line shows it for 3 s) */
    uint8_t clk_ext;                            /* the caller's: a MIDI clock sets the tempo now (SELECT steps the
                                                   last knob then; else SELECT is TEMPO: Kris 15 Nov) */
    uint32_t t_tempo;                           /* fm1_ms SELECT last turned the tempo (0 never): the readout */
    mv_accel_t acc[4];                          /* each knob's turning speed (mv_accel.h) */
    mv_accel_t acc_tempo;                       /* SELECT's, as TEMPO */
    uint32_t drawn[4];                          /* what each column shows (key of label, value, selection) */
    uint32_t drawn_line;                        /* what the edit line shows */
    uint32_t arp_t;                             /* fm1_ms the ARP button went down */
    uint8_t arp_down, arp_did;                  /* it is down; its hold has acted (opened the pages) */
    uint8_t sec_pg[8];                          /* the page last shown in each section (LFO EDIT ENV SEL FX GLO, ARP,
                                                   SEQ; 0 none yet; RAM only) .. */
    uint8_t pgmem;                              /* .. GLOBAL 2/2 LAST PG: 1 its button opens there, 0 (default) on its
                                                   first page (Kris 18 Dec). Kept in flash as KEYS' are */
    /* the programs (mv_prog): the bank (names), the program playing, and the SAVE page */
    const mv_prog_t *prog;
    uint8_t cur;                                /* the program playing (0..63; the caller keeps it) */
    uint8_t sv_to, sv_pos, sv_mode;             /* SAVE: the target slot, the name's cursor (0..15), WRITE/SWAP/FACTORY */
    uint8_t act, act_to;                        /* a SAVE asked for (MV_SV_*, 0 none) and its slot: the caller does it */
    uint32_t drawn_sv;                          /* what the SAVE page's two lines show */
    uint8_t panel;                              /* PANEL (PERFORM, Kris 3 Nov): MV_UI_UPPER / LOWER / BOTH, the part(s)
                                                   the pages and the CCs in edit in a layered program */
    uint32_t drawn_tag;                         /* the header's part tag drawn (U / L / L+U) */
    uint8_t learned;                            /* SPLIT learn: a key was taken since SPLIT was last touched */
    uint8_t ovl;                                /* an overlay over the page: MV_OV_* (PART SELECT, the CLEAR question) */
    uint32_t ovl_t;                             /* fm1_ms it opened or was last touched (its time-out) */
    uint32_t drawn_ovl;                         /* what the overlay shows */
    uint8_t ovl_track;                          /* CLEAR: the track asked about (MV_PART_*) */
    uint8_t ovl_clr;                            /* CLEAR: what goes, a knob picks it: 0 ALL, 1 NOTES, 2 AUTO (Kris 20 Nov) */
    uint8_t oct_held;                           /* OCT- (bit 0) / OCT+ (bit 1) held */
    int8_t oct_undo;                            /* the octave step the first OCT press made (undone by a chord) */
    uint32_t rec_t;                             /* fm1_ms REC went down */
    uint8_t rec_down, rec_did;                  /* it is down; its hold (or a CLEAR yes) has acted */
    uint8_t roll_bar;                           /* ROLL: the bar shown while stopped (0 = bar 1) */
    uint8_t roll_lo;                            /* ROLL: the lowest note row shown */
    uint8_t roll_fit;                           /* ROLL: fit roll_lo to the notes at the next draw (the page opened) */
    const mv_clip_t *clips;                     /* CLIP: the clips' directory (mv_ui_set_clips; names, empty or not) */
    /* SEQ EDIT (SEQ 3/5, Kris 16 Dec: step 2 of claude/jt80x0-seq-update-combined-plan-2026-12-16.md). The page's knobs
     * and buttons are gathered here; the caller (mvance.c) applies them to its mv_sed_t and clears them */
    const mv_sed_t *sed;                        /* the edit (mv_ui_set_sed): what the page shows */
    int16_t se_d[4];                            /* K1 cursor, K2 pitch, K3 move, K4 length: detents to apply */
    int16_t se_ds[2];                           /* with SEL held: K1 select more / less, K2 velocity */
    uint8_t se_slide, se_del, se_undo;          /* PLAY held + K1 (SLIDE); REC (delete); SEL held + REC (undo) */
    uint8_t sel_down, sel_used;                 /* on SEQ EDIT, SEL is held (a modifier) / it modified something (its
                                                   release does not go to the FILTER pages then) */
    uint8_t sel_knob;                           /* .. a knob turned while it is held (the key legend gives way) */
    uint32_t sel_t;                             /* .. when it went down (held 0.3 s: the key legend, Kris 17 Dec) */
    uint8_t play_down, play_used;               /* .. likewise PLAY (its release starts / stops the transport) */
    /* SEQ LINK (SEQ 5/6, Kris 16 Dec: step 3; mv_link.h): the program's links as the page edits them */
    const mv_links_t *links;                    /* the table (mv_ui_set_links): the page starts from the program's */
    uint8_t lk_up, lk_lo;                       /* UPPER's / LOWER's clip: 0 none, else the clip index + 1 (as CLIP) */
    uint8_t lk_tg, lk_act;                      /* TARGET (MV_LT_*); ACTION: STORE / LOAD (SAVE does it) */
    uint8_t lk_prog;                            /* the program the page's values came from (0xFF: take them again) */
    uint8_t lk_go;                              /* SAVE pressed on the page: ACTION + 1 (the caller does it) */
    uint8_t lk_msg;                             /* what the last one came to (MV_LKM_*), shown 2 s .. */
    uint32_t lk_msg_t;                          /* .. from then */
    uint8_t ovl_disc, lk_discard;               /* MV_OV_MSG offers REC: DISCARD (a KEPT track) / REC pressed on it:
                                                   for the main loop (Kris 17 Dec) */
    const char *ovl_a, *ovl_b, *ovl_c;          /* MV_OV_MSG: its title, value, hint (the caller's: a program change or
                                                   SAVE about its sequences) */
    uint8_t cl_sel, cl_pos, cl_mode;            /* CLIP: the clip, the name's cursor (0..5), LOAD / SAVE */
    char cl_name[MV_CLIP_NAME];                 /* CLIP: the name being edited (the clip's, when CLIP moves to it) */
    uint8_t cl_act;                             /* CLIP: asked for (MV_CL_* + 1; 0 none): the caller does it */
    uint8_t cl_msg;                             /* CLIP: what the last one came to (MV_CLM_*), shown 2 s .. */
    uint32_t cl_msg_t;                          /* .. from then (fm1_ms) */
    uint8_t midi;                               /* MIDI page (Kris 7 Nov, DAW use): MV_MIDI_* bits, kept in flash (the
                                                   caller loads it from the settings and saves it on MV_UI_SETTING) */
    uint8_t chmode, chlo, chup;                 /* MIDI 1/2 (Kris 14 Dec, user feedback): CH MODE (MV_CHM_PERF: each
                                                   program's CH LO / CH UP; MV_CHM_GLOBAL: these two, locked, whatever
                                                   program plays) and the locked channels (1..16, MV_CH_OFF: deaf) */
    uint8_t notein, clkin;                      /* MIDI 2/2: the port channel messages are taken from (MV_IN_*) and
                                                   the clock's (MV_CLK_*). All five kept in flash as midi is */
    uint8_t touch, pvelo;                       /* KEYS page (Kris 22 Nov): TOUCH 1 ON (velocity and pressure from the
                                                   keys), VELO SW 1 PATCH (the patches' JP VELOCITY offsets apply) .. */
    int8_t vcurve, psens;                       /* .. CURVE and SENS, -5..+5. Kept in flash as MIDI's are */
#if MV_UI_KIT
    uint8_t theme, colour;                      /* GLOBAL 2/2 (the screen kit, Kris 14 Nov): the theme (mv_kit.h, 0 AMBER ..)
                                                   and COLOUR (0 THEME, 1 BY TYPE: the name's category). Kept in flash:
                                                   the caller loads them and saves them on MV_UI_SETTING */
#endif
#if BOARD_SMK37
    uint8_t fbank;                              /* FADERS (Kris 28 Nov, #6): the bank FADER BANK shows (0..MV_FD_NB-1) .. */
    uint8_t fad[MV_FD_NB * 4u];                 /* .. and what each fader of each bank edits (mv_fader.h's code; 0 the
                                                   bank's default). Kept in flash as KEYS' are */
#endif
} mv_ui_t;
/* the MIDI page's settings, one byte (fm1-port/mvance-midi-daw-proposal-2026-11-07.md, 1a 2a 3a 6a). 0 is today's
 * behaviour, so a settings record from before (0 in its spare) changes nothing:
 *   MV_MIDI_LOCALOFF  LOCAL OFF: the FM-1's keys go to MIDI out only; the sound plays what comes back on MIDI in
 *   MV_MIDI_CLKINT    CLOCK INT, in a record from before 14 Dec only (read once as CLK IN OFF: mv_ui_t.clkin)
 *   MV_MIDI_CLKOUT    CLK OUT ON: F8 at TEMPO to USB MIDI while the FM-1 is on its own tempo; PLAY sends FA / FC
 *   MV_MIDI_BTOFF     BLUETOOTH OFF (Kris 19 Nov): no Bluetooth MIDI, the radio quiet (0 = ON: a record from before) */
#define MV_MIDI_LOCALOFF 0x01u
#define MV_MIDI_CLKINT 0x02u                    /* (retired 14 Dec: never written again; bit 2 free) */
#define MV_MIDI_CLKOUT 0x08u
#define MV_MIDI_BTOFF 0x10u
#define MV_MIDI_MASK (MV_MIDI_LOCALOFF | MV_MIDI_CLKOUT | MV_MIDI_BTOFF)   /* a loaded byte is cleaned with it. CLKINT
                                                   is a record from before 14 Dec only: read once as CLOCK IN OFF */
/* MIDI 1/2 and 2/2 (Kris 14 Dec, claude/jt80x0-midi-page-delivery-2026-12-14.md). Every 0 is the behaviour before, so
 * a settings record from before changes nothing:
 *   CH MODE   PERF: a part listens (and sends) on its program's CH LO / CH UP, as before. GLOBAL: on the locked LOWER CH
 *             / UPPER CH here, whatever program is chosen (an external MIDI mixer, two sequencer tracks)
 *   LOWER CH, UPPER CH   1..16, or OFF (the part hears no MIDI notes; its keys still send on the global channel)
 *   NOTE IN   ALL, or USB / TRS / BLE only: the port notes, CCs, bend, pressure and program change are taken from
 *   CLOCK IN  AUTO (any port, while one comes), OFF (ignored: TEMPO rules; was INT), or USB / TRS / BLE only */
enum { MV_CHM_PERF, MV_CHM_GLOBAL };
#define MV_CH_OFF 17u                           /* a locked channel's OFF (1..16 the channels; 0 is never kept) */
#define MV_CH_DEF_UP 1u                         /* the locked channels' defaults: UPPER 1, LOWER 2 */
#define MV_CH_DEF_LO 2u
enum { MV_IN_ALL, MV_IN_USB, MV_IN_TRS, MV_IN_BLE, MV_IN_N };   /* NOTE IN (USB .. BLE: midi_get's source 1..3) */
enum { MV_CLK_AUTO, MV_CLK_OFF, MV_CLK_USB, MV_CLK_TRS, MV_CLK_BLE, MV_CLK_N };   /* CLOCK IN (OFF = 1, CLKINT's bit) */
/* a part's channel as it is used now: 0 the global MIDI CH, 1..16, MV_CH_OFF. perf: the program's performance bytes */
static inline uint32_t mv_ui_part_chan(const mv_ui_t *u, const volatile uint8_t *perf, uint32_t lower)
{
    if (u->chmode == MV_CHM_GLOBAL) return lower ? u->chlo : u->chup;
    return perf[lower ? MV_PF_CHLO : MV_PF_CHUP];
}
/* a message from port src (midi_get: 1 USB, 2 TRS, 3 Bluetooth) taken by NOTE IN (channel messages) */
static inline int mv_ui_note_port(const mv_ui_t *u, uint32_t src) { return u->notein == MV_IN_ALL || u->notein == src; }
/* .. and by CLOCK IN (F8 / FA / FB / FC): AUTO any, OFF none, else that port's (MV_CLK_USB + src - 1) */
static inline int mv_ui_clock_port(const mv_ui_t *u, uint32_t src)
{
    return u->clkin == MV_CLK_AUTO || (u->clkin >= MV_CLK_USB && u->clkin - MV_CLK_USB + 1u == src);
}
enum { MV_CL_LOAD, MV_CL_SAVE };                /* CLIP MODE */
enum { MV_CLM_NONE, MV_CLM_LOADED, MV_CLM_SAVED, MV_CLM_EMPTY, MV_CLM_BUSY, MV_CLM_RO, MV_CLM_LONG,
       MV_CLM_FULL };                           /* (FULL: no room in the clips' flash, Kris 16 Dec) */   /* CLIP: what it came to */
#define MV_ROLL_ROWS 23u                        /* ROLL: note rows shown (8 px each: about 2 octaves) */
enum { MV_OV_NONE, MV_OV_PART, MV_OV_CLEAR, MV_OV_LONG, MV_OV_MSG };   /* (MSG: ovl_a .. c, Kris 16 Dec) */
enum { MV_LK_STORE, MV_LK_LOAD };               /* SEQ LINK's ACTION */
enum { MV_LKM_NONE, MV_LKM_STORED, MV_LKM_LOADED, MV_LKM_WAIT };   /* .. what it came to (WAIT: at STOP) */   /* overlays (LONG: REC refused, a flash clip too long) */
enum { MV_SV_NONE, MV_SV_WRITE, MV_SV_SWAP, MV_SV_FACTORY, MV_SV_INIT };   /* INIT (Kris 3 Dec, A1): the INIT patch into
                                                   the sound being edited, act_to: MV_PART_UP / MV_PART_LO, 2 both;
                                                   no slot written */
enum { MV_UI_UPPER, MV_UI_LOWER, MV_UI_BOTH };   /* PANEL */

void mv_ui_init(mv_ui_t *u, const mv_prog_t *prog);
/* what mv_ui_input reports (bits) */
#define MV_UI_PAGE 1u                           /* the page changed (to HOME: the caller redraws its screen) */
#define MV_UI_SETTING 2u                        /* a setting kept in flash changed (GLOBAL: the MIDI channel) */
#define MV_UI_PROG 4u                           /* SAVE pressed on its page: do u->act on slot u->act_to */
#define MV_UI_CLIP 8u                           /* SAVE pressed on the CLIP page: do u->cl_act on clip u->cl_sel */
#define MV_UI_LINK 16u                          /* SAVE pressed on the LINK page: do u->lk_go */
/* buttons pressed / released since the last call (bit = BTN_...), the encoders read here; MIDI channel (0 = omni)
 * by pointer (GLOBAL edits it), out_ch for the CCs. Returns MV_UI_... bits. ARP (Kris 1 Nov, 7a): a tap switches
 * the arp on / off, a hold (0.5 s) opens its pages (held again: the next one) */
uint32_t mv_ui_input(mv_ui_t *u, mv_engine_t *e, uint32_t pressed, uint32_t released, uint8_t *midi_ch,
                     uint32_t out_ch);
static inline int mv_ui_home(const mv_ui_t *u) { return u->page == 0u; }
uint32_t mv_ui_button(const mv_ui_t *u);        /* the button of the page shown (BTN_HOME on HOME): its LED lit */
int mv_ui_debug(const mv_ui_t *u);              /* 1: the DEBUG page shows (GLO): mvance.c draws its rows */
void mv_ui_draw(mv_ui_t *u, const mv_engine_t *e, uint32_t midi_ch);   /* a page (not HOME): what changed */
/* SPLIT learn: PERFORM's SPLIT touched in the last 3 s, so the next key pressed sets the split (mvance.c: it does
 * not play); mv_ui_learned after it: the cell stays lit 3 s, and the keys play again */
int mv_ui_split_learn(const mv_ui_t *u);
void mv_ui_learned(mv_ui_t *u);
/* OCT- / OCT+ and PART SELECT (mv_ui.h, PART): buttons pressed / released since the last call; the octave
 * (int8 -2..+2 in a byte, the settings') by pointer. Returns MV_UI_SETTING when the octave moved, MV_UI_PAGE when
 * the overlay opened or closed (the screen to redraw) */
uint32_t mv_ui_oct(mv_ui_t *u, const mv_engine_t *e, uint32_t pressed, uint32_t released, uint8_t *oct);
static inline int mv_ui_overlay(const mv_ui_t *u) { return u->ovl != MV_OV_NONE; }
int mv_ui_roll(const mv_ui_t *u);              /* the roll shows: SEQ 2/5, or SEQ EDIT (3/5) */
int mv_ui_edit(const mv_ui_t *u);              /* SEQ EDIT shows (Kris 16 Dec) */
#define MV_UI_LEGEND_MS 300u
int mv_ui_legend(const mv_ui_t *u);            /* SEQ EDIT: SEL held 0.3 s, no knob turned: the keys' legend shows */
int mv_ui_leave_edit(mv_ui_t *u);              /* SEQ EDIT -> the roll (SEQ 2/6); 1: it showed (Kris 17 Dec) */
void mv_ui_set_sed(mv_ui_t *u, const mv_sed_t *s);
void mv_ui_set_links(mv_ui_t *u, const mv_links_t *L);
/* a message over the page for 2.5 s (title, value, hint: kept by the caller) */
void mv_ui_message(mv_ui_t *u, const char *a, const char *b, const char *c);
int mv_ui_clip_page(const mv_ui_t *u);          /* 1: the CLIP page shows (SEQ 3/3): SAVE lit */
void mv_ui_set_clips(mv_ui_t *u, const mv_clip_t *c);   /* the clips' directory (after mv_clip_init) */               /* 1: the ROLL page shows (SEQ 2/2): mvance.c draws it, mv_roll.c */
void mv_ui_overlay_draw(mv_ui_t *u, const mv_engine_t *e);   /* the overlay shown: drawn when it changed */
/* the track REC acts on (MV_PART_*): UPPER, or LOWER when PANEL says LOWER in a layered program */
uint32_t mv_ui_track(const mv_ui_t *u, const mv_engine_t *e);
#if BOARD_SMK37
/* ---- the faders (SMK-37, Kris 28 Nov, #6; mv_fader.h). A fader edits a parameter as a knob does (the part PANEL
 * says, the CC out, the sequencer's automation), set to a position 0..127 across the parameter's own range */
uint32_t mv_ui_fd_param(const mv_ui_t *u, uint32_t f);   /* what fader f of the bank shown edits (0xFFFF: nothing) */
uint32_t mv_ui_get127(const mv_engine_t *e, uint32_t p);   /* that parameter's value now, as a position 0..127 */
/* set it to position v; returns MV_UI_SETTING when a setting kept in flash moved (REVERB) */
uint32_t mv_ui_set127(mv_ui_t *u, mv_engine_t *e, uint32_t p, uint32_t v, uint8_t *midi_ch, uint32_t out_ch);
void mv_ui_fd_name(const mv_engine_t *e, uint32_t p, char *s, uint32_t n);   /* "FILTER ENV ATTACK" ("-": nothing) */
int mv_ui_fd_code_ok(uint32_t c);               /* 1: c is a fader code mv_ui can edit (a loaded setting's check) */
#endif

#if defined(DINGHY_WEBSIM)
/* ---- the simulator only (sim/mv_tiles.c; Kris 13 Nov, fm1-port/mvance-all-pages-editor-proposal-2026-11-13.md
 * 1a 2a 3a): every page drawn at once, as tiles. Never in the device or host builds */
uint32_t mv_ui_npages(void);                    /* the page table's size (HOME is page 0) */
int mv_ui_page_tile(uint32_t i);                /* 1: page i is a tile (mv_ui_draw draws all of it: not HOME, SAVE,
                                                   CLIP, ROLL or DEBUG) */
const char *mv_ui_page_title(uint32_t i);       /* its header's title ("FILTER") */
const char *mv_ui_page_btn(uint32_t i);         /* the button that reaches it ("SEL") */
uint32_t mv_ui_page_sub(uint32_t i);            /* sub (0-based) | nsub << 8: the header's "1/2" */
/* page i shown, as a section button would show it: 1 moved, 0 it already shows, -1 not a tile */
int mv_ui_goto(mv_ui_t *u, uint32_t i);
/* a key of what page i's tile shows (its header's part tag, each column's label, value, bar and highlight): the
 * tile is drawn again only when it changes */
uint32_t mv_ui_page_key(const mv_ui_t *u, const mv_engine_t *e, uint32_t i, uint32_t midi_ch);
#endif
