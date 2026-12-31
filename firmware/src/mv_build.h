/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance build switches (Kris 12 Nov: fm1-port/mvance-dock-feasibility-proposal-2026-11-12.md, D1a). The defaults
 * are the standalone firmware, bit for bit as before. The fm1-dock module (dock/module.cfg) sets the cuts, because
 * a module has 272 KiB of RAM, no Roland SysEx in, and its host shows the render load itself.
 *   ./build.sh                                        the standalone firmware: everything on
 *   .\flash.ps1 -Trial                                 the module's cuts on the standalone firmware (flash.ps1)
 * Each switch is 0 or 1 (MV_PARTS 1 or 2, MV_PROGS a count, MV_DLY_MS milliseconds). Included first by mvance.c,
 * mv_ui.c, mv_prog.h and mv_fx.h. Constants only.
 * The fm1-dock module's set: MV_DEBUG 0, MV_XFER 0, MV_SEQ 0, MV_PARTS 1, MV_PROGS 64, MV_DLY_MS 900u. */
#pragma once

#ifndef MV_DEBUG
#define MV_DEBUG 1          /* the DEBUG page (GLO's last) and the render-time meter behind it (mv_debug.h). Off: no
                               page, and the audio ISR skips its two timer reads and the sums each buffer */
#endif

#ifndef MV_XFER
#define MV_XFER 1           /* the program transfer: JP-8080 SysEx in and out over USB (mv_xfer.h, docs/bank.html) and
                               its RECEIVING / SENDING screen. Off: Roland SysEx is ignored (APP_SYSEX not set) */
#endif

#ifndef MV_SEQ
#define MV_SEQ 1            /* the sequencer's panel: PLAY, REC, the SEQ pages, the piano roll (mv_roll.h) and the clips
                               (mv_clip.h, its flash slot and the factory clips). Off: none of these, and MIDI START /
                               STOP move only the arp. The engine's sequencer (mv_seq.h) stays, never started: it
                               costs nothing stopped (mv_voice.c seq_block) */
#endif

#ifndef MV_PARTS
#define MV_PARTS 2          /* 2: UPPER and LOWER (SINGLE / DUAL / SPLIT, PERFORM, part select). 1: UPPER only: every
                               program plays SINGLE, PERFORM and part select are gone, and the programs are records of
                               32: their patches and 4 performance bytes each (mv_prog.h: MV_PROG_PK), with no LOWER */
#endif

#ifndef MV_PROGS
#define MV_PROGS 0          /* the programs: 0 = all of the factory bank's (64); else the first MV_PROGS of it, a
                               multiple of 16 (of 32 with MV_PARTS 1: mv_prog.h) */
#endif

#ifndef MV_DLY_MS
#define MV_DLY_MS 1303u     /* the delay lines' length (ms). 1303 holds PAN L->R's R at its 1302.1 ms top. Shorter:
                               every tap (manual and synced) is held at the line's end, so a longer setting plays at
                               the line's length; RAM 2 x 2 B x (44.1 x ms + 3) */
#endif

#ifndef MV_DLY_SNAP
#define MV_DLY_SNAP 1       /* the DELAY's TIME on a change (Kris 10 Dec: patch-lab/patch-lab-audition-variety-plan-
                               2026-12-10.md, P1). 1: with nothing to hear (the delay was off, or its input, taps and
                               output have been silent for a whole line) a new time is taken at once; while anything
                               sounds (held or sustained notes, echoes still ringing: a program change mid-phrase) it
                               glides there as before, so tails carry on. 0: it always glides (before 10 Dec), which on a
                               patch load bends the first echoes for up to seconds (0.2 samples a sample at most) */
#endif

#ifndef MV_STACKS
#define MV_STACKS 0         /* a measuring build (Kris 28 Nov: the RAM, option 2): the four stacks (CPU0 user and
                               supervisor, CPU1's two halves) painted at boot, and the most each has used on the DEBUG
                               page's bottom row in place of CORES. Run it, play the heaviest things, read the row,
                               then size the stacks in app.ld from it. Try it:  DINGHY_DEFS=-DMV_STACKS=1 ./build.sh */
#endif

#ifndef MV_UI_KIT
#define MV_UI_KIT 1         /* the screens (Kris 14 Nov: fm1-port/mvance-kit-ui-plan-2026-11-14.md, 2a). 0: the panel's
                               own screens (mv_ui.c, mv_home.c, mv_debug.c), bit for bit as before. 1: the screen kit
                               from M-Vsynth2 (mv_kit.c: knobs, a graph a page, seven themes; mv_kui.c: M-vance's
                               screens on it) and GLOBAL 2/2 (THEME, COLOUR). Drawing only: the pages, the knobs, the
                               edits, the MIDI and the sound are the same either way. 0 until the kit has run on the
                               FM-1; then the default flips. Try it:  DINGHY_DEFS=-DMV_UI_KIT=1 ./build.sh */
#endif

#ifndef MV_LOOM
#define MV_LOOM 0           /* 1: the browser build for the Loom (loom/build.sh): app_main runs one pass a call, and the
                               sound's copies take the values the Loom puts back (mv_loom.h) */
#endif
#if defined(DINGHY_DOCK) || MV_LOOM || defined(MV_FM1BASE)   /* (fm1-base: app/, its own main loop) */
#define MV_APP_STEP 1       /* app_main is entered once a pass, its state static (mvance.c MV_KEEP) */
#else
#define MV_APP_STEP 0
#endif

#ifndef MV_MELODEE
#define MV_MELODEE 0        /* 1: the Melodee synth module (melodee/; Kris 30 Nov: claude/jt80x0-melodee-module-proposal-
                               2026-11-30.md, 3c). One part, no sequencer, no transfer, no DEBUG page; the engine renders
                               the voices, TONE and nothing after it: no FX chain, no reverb, no limiters (Melodee's
                               mixer and effects follow; M4 brings the FX back with their lines in the part's memory) */
#endif
#ifndef MV_TRI_TABLE
#define MV_TRI_TABLE (!MV_MELODEE)   /* TRIANGLE's JvTRI SHAPE table (mv_jvtri.h, 60 KB). 0: TRIANGLE plays TRI-MOD (the
                                    Melodee module until M3's table-free model: a module's image is 60 KB in all) */
#endif

#ifndef MV_JFBK_LEN
/* FEEDBACK OSC (OSC1 wave 3): its delay line, int16 words per voice, a power of two (mv_osc.h mv_jfbk_t). The line holds
 * one period. The exact (JP) loop runs at 88.2 kHz, so it plays notes down to 88200 / (LEN - 2): 1024 = 86 Hz (F2),
 * 512 = 172 Hz (F3), 2048 = 43 Hz (F1); lower notes play the 44.1 kHz loop, exact in pitch down to 44100 / (LEN - 2)
 * (1024 = 43 Hz), held at the line's end below that (the note still sounds). RAM: MV_NV x LEN x 2 B in the engine. The
 * FM-1 (12 voices): 1024 = 24 KB; 2048 (48 KB) did not fit its free .bss on 7 Dec. The fm1-dock module: 512 = 8 KB */
#if defined(DINGHY_DOCK)
#define MV_JFBK_LEN 512u
#else
#define MV_JFBK_LEN 1024u
#endif
#endif
#if MV_JFBK_LEN < 256u || MV_JFBK_LEN > 8192u || (MV_JFBK_LEN & (MV_JFBK_LEN - 1u))
#error "mv_build.h: MV_JFBK_LEN is a power of two, 256..8192"
#endif

#ifndef MV_FLT_X
/* JT-80x0's extra FILTER TYPEs (Kris 2 Dec 2026: claude/jt80x0-jt-waves-filters-octctrl-proposal-2026-12-02.md): 3 SH-101,
 * 4 MOOG (mv_fltx.h; float, mv_fltx.c built apart with the FPU's flags). 0: types 3 and 4 play the JP's LPF, and the
 * file is not built. Off for the fm1-dock module, the VIBE port and the Melodee module (their own builds; not yet asked
 * for) and at any rate but 44.1 kHz (MV_RATE_RT: the SH-101's coefficients are 44.1 kHz's) */
#if defined(DINGHY_DOCK) || defined(DINGHY_VIBE) || defined(DINGHY_MELODEE) || MV_MELODEE || defined(MV_RATE_RT)
#define MV_FLT_X 0
#else
#define MV_FLT_X 1
#endif
#endif
#ifndef MV_WT
/* JT-80x0's wavetables (Kris 2 Dec 2026, same proposal): OSC1 WAVE 8 / OSC2 5 = WT, its bank TABLE (bytes 246 / 247,
 * Kris 4 Dec) (firmware/gen/mv_wt.h, from
 * tools/wt/wt.txt by tools/gen_wt.py; ~18 KB of flash for the two test banks). 0: those waves play SAW and the table is
 * not built in. Off where MV_FLT_X is (the dock, VIBE, Melodee: not asked for; Melodee's module: no tables, Kris 30 Nov) */
#if defined(DINGHY_DOCK) || defined(DINGHY_VIBE) || defined(DINGHY_MELODEE) || MV_MELODEE
#define MV_WT 0
#else
#define MV_WT 1
#endif
#endif
#ifndef MV_WT_AUD
/* the wavetable AUDITION bank (Kris 7 Dec 2026: wavetables/wt-pack-proposal-2026-12-04.md, A2): up to
 * MV_WT_AUD_MAX waves in RAM (36 KB) that the editor page fills (sim/wt-panel.js); while it holds waves, every WT
 * oscillator plays it instead of its TABLE's bank (mv_osc.h mv_wt_aud_*). The online simulator only for now; the
 * FM-1 gets one at A3, once its free RAM is known (decision 6). 0: not built, the firmware bit for bit as before */
#if defined(DINGHY_WEBSIM) && MV_WT
#define MV_WT_AUD 1
#else
#define MV_WT_AUD 0
#endif
#endif
#ifndef MV_FLTX_APART
#define MV_FLTX_APART 0     /* 1 (tools/build.py, the FM-1): mv_fltx.c is its own object with the FPU's flags. 0 (a
                               computer): mv_voice.c includes it */
#endif

#if MV_MELODEE != 0 && MV_MELODEE != 1
#error "mv_build.h: MV_MELODEE is 0 or 1"
#endif
#if MV_MELODEE && (MV_PARTS != 1 || MV_SEQ || MV_XFER || MV_DEBUG)
#error "mv_build.h: MV_MELODEE needs MV_PARTS 1, MV_SEQ 0, MV_XFER 0 and MV_DEBUG 0 (melodee/build.sh sets them)"
#endif
#if MV_TRI_TABLE != 0 && MV_TRI_TABLE != 1
#error "mv_build.h: MV_TRI_TABLE is 0 or 1"
#endif
#if (MV_FLT_X != 0 && MV_FLT_X != 1) || (MV_FLTX_APART != 0 && MV_FLTX_APART != 1) || (MV_WT != 0 && MV_WT != 1) || (MV_WT_AUD != 0 && MV_WT_AUD != 1)
#error "mv_build.h: MV_FLT_X, MV_FLTX_APART and MV_WT are 0 or 1"
#endif
#if MV_FLT_X && defined(MV_RATE_RT)
#error "mv_build.h: MV_FLT_X needs 44.1 kHz (the SH-101's coefficients): not with MV_RATE_RT"
#endif
#if (MV_DEBUG != 0 && MV_DEBUG != 1) || (MV_XFER != 0 && MV_XFER != 1) || (MV_SEQ != 0 && MV_SEQ != 1)
#error "mv_build.h: MV_DEBUG, MV_XFER and MV_SEQ are 0 or 1"
#endif
#if MV_STACKS != 0 && MV_STACKS != 1
#error "mv_build.h: MV_STACKS is 0 or 1"
#endif
#if MV_STACKS && !MV_DEBUG
#error "MV_STACKS shows on the DEBUG page: it needs MV_DEBUG=1"
#endif
#if MV_UI_KIT != 0 && MV_UI_KIT != 1
#error "mv_build.h: MV_UI_KIT is 0 or 1"
#endif
#if MV_PARTS != 1 && MV_PARTS != 2
#error "mv_build.h: MV_PARTS is 1 or 2"
#endif
#if MV_PARTS == 1 && MV_XFER
#error "mv_build.h: MV_PARTS 1 needs MV_XFER 0 (the transfer is the JP's two-part performance)"
#endif
#if MV_DLY_MS < (MV_MELODEE ? 156u : 200u) || MV_DLY_MS > 1303u
#error "mv_build.h: MV_DLY_MS is 200..1303 (the pool holds 1303 ms at most; the Melodee module 156: MONO SHORT's top)"
#endif
