/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance voice engine, v0: the ported parts played from the 248-byte JP patch (Stage 6 start).
 *
 * Signal flow per voice (JP-8080, spec draft 0.3 section 2):
 *   OSC1 + OSC2 (or RING = OSC1 x OSC2 in OSC2's place) -> BALANCE -> JpFilter -> AMP (level x A-ENV x tremolo)
 *   -> voice gain 1/8 -> patch gain -> (all voices) -> [DISTORTION] -> TONE bass / treble -> [MULTI-FX] -> [DELAY]
 *   -> [limiter] -> [REVERB] -> OUTPUT LIMITER -> out L R   (the bracketed stages: mv_fx.h / mv_reverb.h, the JT's
 *   order; mono to both sides without them. The output limiter, mv_lim.h, always: nothing past 0.97 of full scale)
 *   TONE   the JT's JP law (FxChain, 2026-10-23): first-order shelves, fixed inner corners 445 / 951 Hz, moving
 *          outer corner; TPT one-poles; once on the summed bus (it is one stage after the voices on the JT
 *          too), skipped while both are at 0
 *   SYNC   OSC1 is the master, OSC2 the slave, reset from a clock running at OSC1's UNMODULATED pitch (the JE:
 *          with sync on, OSC2 is the same at every X-MOD setting), so X-MOD only bends OSC1's audible phase
 *   X-MOD  OSC2 frequency-modulates OSC1 through zero, by a fixed 69 Hz per knob step x the JpXmodLaw scale of
 *          OSC2's wave (triangle 1, saw 0.5, pulse 0.296 .. 0.277 by width; x 0.623 under sync for non-pulse)
 *   Not on SUPER SAW / FEEDBACK OSC1: no X-MOD (JP manual p.59) and no sync (no wrapping master), as the JT
 *
 * Laws used (all from mv_tables.h, i.e. the JT's measured JP laws):
 *   pitch     note + OSC SHIFT (+ OSC2 RANGE / FINE-WIDE) + bend (BEND UP / DOWN) + LFO1 / LFO2 (JpModLaw depth) +
 *             PITCH ENV (JpModLaw envelope form = 2 x the LFO depth), routed by LFO1 & ENV DEST: OSC1+2, OSC2,
 *             or X-MOD (LFO1 adds D/16.25 and the env D/18 knob steps to the X-MOD knob, JpModLaw 2026-10-24)
 *   filter    cutoff code + key follow (D2: (b-64)/32 or /64 oct/oct about note 60) + F-ENV x JpModLaw depth (the
 *             LFO path's curve, 1 x: Kris 31 Oct, 1a; the pitch env is 2 x on the JE, so a capture may move this)
 *             + LFO1 / LFO2 (JpModLaw, in octaves), all added as cutoff codes
 *   LFO2      every LFO2 depth x mod wheel / 127 (linear, scene 19)
 *   amp       LEVEL byte / 127, A-ENV, LFO1 (byte 52 when LFO1 MOD = OFF) and LFO2 as 1 + ampIndex x wave
 *   envelopes JP law (mv_env); sustain linear (Kris 31 Oct); pitch env = attack / decay to 0
 *
 * v0 limits (flagged in the delivery, nothing invented in their place):
 *   NOISE (OSC1 wave 2, OSC2 wave 3): white noise through its own -12 low pass, CTRL1 = cutoff (scene 17 law),
 *   CTRL2 = resonance: PROVISIONAL law (Kris 1 Nov, option 1a; a capture will refine it). As a carrier or sync
 *   slave it has no phase, so X-MOD and sync do not act on it; as an X-MOD source it counts as unmeasured (1 x)
 *   PAN (byte 58 AUTO / MANUAL): a placeholder, pan_position() returns centre and the out is mono (Kris 1 Nov,
 *   option 3);
 *   unison, morph
 *   CTRL2 (LFO1 -> shape / PWM, on SQR / SAW / TRI / TRI MOD) is linear: 127 swings the CTRL1 knob by its full
 *   range (law not measured). On SUPER SAW, CTRL1 / CTRL2 are DETUNE / MIX; on FEEDBACK, HARMONICS / FEEDBACK
 * Every key: OSC1 / OSC2 start at random phases, the Super Saw draws seven, the feedback osc starts fresh at
 * OSC1's (the JT's OscSection::noteOn: kills 8-voice lockstep; the Super Saw requires it).
 *
 * Play modes (JT VoiceAllocator; JE scene 18 for legato):
 *   POLY     the same note, else a free voice, else the quietest release, else the oldest held (first nv voices)
 *   MONO     (byte 71) one voice, last-note priority; a release returns to the newest key still held
 *            FEEDBACK OSC (OSC1 wave 3) always plays MONO, whatever bytes 70 / 71 say, as the JP (JE-8086 check)
 *   LEGATO   (byte 72) in MONO / UNISON a key while another is held only moves the pitch (no envelope restart),
 *            also on the return; off, every note and every return retriggers
 *   UNISON   (byte 243) every voice (up to nv) on the one held note, detuned evenly over -/+ DETUNE (byte 244,
 *            0..50) / 100 of a semitone: the JT's unison (the JP-8080's own: to confirm, Kris 1 Nov)
 *   PORTA    (bytes 69 / 70) the JT's glide: from the last note played, a fixed fraction of the remaining
 *            frequency distance a control block, 2 ms .. 5 s over the knob (MV_PORTA_Q31; not JP-measured)
 *   A change of mode fades every voice out in one block and clears the note state (no stuck notes).
 * Performance (Kris 3 Nov, the JT-8000's Performance / PerfRouter / Layer: fm1-port/mvance-layer-split-proposal-
 * 2026-11-03.md): two PARTS, UPPER (patch, the one a single plays) and LOWER (lower), each a whole JP patch with its
 * own voices, LFO1 / LFO2, note stack, play mode, glide and bend ranges. perf[] says how they are played:
 *   MODE     SINGLE (UPPER alone, on up to nv voices), DUAL (both on every key), SPLIT (LOWER below SPLIT, UPPER
 *            from it: the JP's sides; the JT has them the other way round, a later JT fix)
 *   VOICES   the 8 voices cut between them, LOWER + UPPER = 1+7 .. 7+1 (the JT's voice split, default 4+4); a
 *            change fades every voice out in one block and re-slices (no voice keeps the other part's notes)
 *   BALANCE  the JT's law, full at the centre: LOWER at unity 0..64 and out by 127, UPPER the mirror; at 64 (and in
 *            SINGLE) no mixing stage at all
 *   CH LO / CH UP  a part's MIDI channel (0: the global one; mvance.c gates MIDI in with them, then the split)
 *   ARP      which part(s) the arp plays: AUTO (UPPER in SINGLE, BOTH in DUAL, LOWER in SPLIT), UPPER, LOWER, BOTH.
 *            Keys for the other part play it directly, so a split's left hand arpeggiates under the right
 * SEQ (Kris 6 Nov, mv_seq.h): two tracks, UPPER and LOWER, each playing only into its own part. A key a part gets
 * while its track is armed (seq_arm) and the transport runs is written (and still plays live, or feeds the arp);
 * the tracks' notes go straight to the part's voices, not through the arp (5a). Its block runs beside the arp's
 * (control rate, before the voices); START / STOP / CLEAR / disarm are requests the main loop sets and the ISR
 * carries out, as the arp's
 * TONE, MULTI-FX, DELAY are one chain, set by UPPER's bytes (the RAM holds one delay); reverb and limiter global.
 * Threads: the main loop calls note_on / note_off / set_bend / set_wheel and edits the patch bytes; the audio
 * ISR calls render. Notes cross in a single-producer ring, so the ISR alone owns the voices. */
#pragma once
#include <stdint.h>
#include "mv_patch.h"
#include "mv_osc.h"
#include "mv_env.h"
#include "mv_lfo.h"
#include "mv_filter.h"
#include "mv_fx.h"
#include "mv_reverb.h"
#include "mv_arp.h"
#include "mv_seq.h"
#include "mv_ramp.h"
#include "mv_click.h"
#include "mv_lim.h"
#include "mv_perf.h"                         /* the performance bytes: MV_PF_*, MV_KEY_*, MV_TO_* */
#if MV_FLT_X
#include "mv_fltx.h"                         /* FILTER TYPE 3 SH-101 / 4 MOOG (float, apart: Kris 2 Dec) */
#endif

#ifndef MV_NV
#define MV_NV 8u                                /* voices built in; how many play is mv_engine_t.nv (1..MV_NV). The
                                                   FM-1 firmware builds 12 (tools/build.py, Kris 2 Dec) */
#endif
#ifndef MV_NV_ONE
#define MV_NV_ONE 8u                            /* the most voices one core plays (CPU1 off or retired) */
#endif
#if MV_NV > 32u || MV_NV < 2u
#error "MV_NV: 2..32 (the voice split needs 2; uint8_t voice indices, the slice key)"
#endif
#define MV_EVQ 32u                              /* note events in flight (power of two) */
#define MV_AUQ 16u                              /* automation moves / points in flight, each way (power of two) */
/* GLOBAL OUT GAIN (Kris 18 Dec 2026): mv_engine_t.outg */
#define MV_OUTG_0DB 0u
#define MV_OUTG_3DB 1u
#define MV_OUTG_6DB 2u
#define MV_OUTG_N 3u

#ifndef MV_PROFILE
#define MV_PROFILE 0                            /* 1: time the stages (the app supplies mv_prof_ticks) */
#endif
#if MV_PROFILE
uint32_t mv_prof_ticks(void);                   /* a free-running counter (the app: fm1_ticks) */
#endif

typedef struct {
    mv_osc_t o1, o2;
    mv_ssaw_t ss;                               /* OSC1 SUPER SAW */
    mv_jfbk_t fb;                               /* OSC1 FEEDBACK OSC */
    mv_hsaw_t hs;                               /* OSC1 HYPERSAW (Kris 11 Dec) */
    mv_flt_t nf[2];                             /* NOISE: its own resonant low pass, OSC1 / OSC2 */
    uint32_t nrng;                              /* NOISE: xorshift32 */
    uint8_t nkey[2][2];                         /* the CTRL1 / CTRL2 bytes each noise filter was set for */
    mv_env_t aenv, fenv, penv;
    mv_flt_t flt;
#if MV_FLT_X
    mv_fltx_t fx;                               /* FILTER TYPE 3 / 4's coefficients and state (mv_fltx.h) */
#endif
    int32_t gain;                               /* the amp gain reached at the end of the last block, Q15 */
    uint32_t clk;                               /* sync master clock: OSC1's unmodulated phase (Q32) */
    uint32_t g_cur, g_tgt;                      /* PORTAMENTO: where the slide is / its note (note-only steps, Q32) */
    uint8_t g_on;                               /* a slide in flight */
    int16_t det_q8;                             /* UNISON detune of this voice, Q8 semitones */
    uint32_t age;
    uint8_t note, gate, sync_live, flt_key[3];             /* flt_key: the mode / reso / cutoff bytes mv_flt_set last saw */
    uint8_t part;                               /* the part it belongs to (MV_PART_UP / MV_PART_LO): its slice */
    uint8_t vel;                                /* the velocity it was struck at, 1..127 (JP VELOCITY: mv_engine_t.pvelo) */
    uint8_t eat_off;                            /* GLIDE CHORD: it slid onto the note it was already on, so the old
                                                   key's note-off (still to come) must not end it */
    uint16_t chord;                             /* GLIDE CHORD: the part's chord (mv_part_t.ch_id) it last joined */
} mv_voice_t;

/* a part's own state (the ISR's): what was per engine before the performance */
typedef struct {
    mv_lfo_t lfo1, lfo2;
    mv_lfo_t pwm;                               /* AJ SAW's PWM LFO (Kris 11 Dec): the Alpha Juno's own, apart from LFO1;
                                                   a triangle at OSC1 CTRL2 (PWM RATE), free-running, one a part */
    int32_t pwm_u;                              /* its value this block, Q15 +-32768 */
    uint8_t stack[16], nstack;                  /* MONO: the held keys, newest last */
    uint8_t mode;                               /* play mode its voices are in (POLY / MONO / UNISON) */
    uint8_t v0, nvp;                            /* its voices: v[v0] .. v[v0 + nvp - 1] (nvp 0: it does not play) */
    int32_t uni_note;                           /* UNISON: the held note, -1 none */
    uint32_t last_inc;                          /* the last note played (note-only step): the glide's start */
    int32_t bal_g;                              /* its bus gain (BALANCE) reached at the end of the last block, Q15 */
    volatile uint8_t gate_t;                    /* SEQ GATE (mv_seq.h MV_SEQ_GATE_CC): the level asked for, 0..127
                                                   (127 open: no gate). Its points (the ISR), MIDI CC 85 (the main
                                                   loop: a byte store); back to 127 at STOP, CLEAR, LOAD, MUTE, a
                                                   program change .. */
    int32_t gate_g;                             /* .. and the gain it has reached, Q15 (32768 open): followed a
                                                   block at a time (MV_GATE_SHIFT), ramped across each block */
    mv_ramp_t gramp;                            /* SEQ GATE's ramp (Kris 21 Dec): a shaped gate point (mv_ramp.h SHAPE)
                                                   moves gate_t to the next gate point, a block at a time (the ISR) */
    uint8_t gramp_trk;                          /* .. along this track's ticks (TARGET BOTH: the other part's) */
    uint8_t vel_last;                           /* the velocity of its last note-on: JP VELOCITY on what the part
                                                   reads once for all its voices (LFO rates, FX: Kris 22 Nov, 6b) */
    /* GLIDE MODE CHORD (Kris 14 Dec 2026, 3a): note-ons within MV_CHORD_MS of a chord's first are one chord; each
     * takes the nearest not yet taken note of the chord before and glides from it (overlapped: that voice moves) */
    uint8_t pc[MV_NV], cc[MV_NV], pc_n, cc_n;   /* the previous chord's notes, this chord's (in the order played) */
    uint32_t pc_used;                           /* the previous chord's notes taken (bits) */
    uint16_t ch_id;                             /* this chord's number */
    uint32_t ch_t;                              /* mv_engine_t.smp at its first note */
    uint32_t g_from;                            /* strike's glide start for the next voice (0: glide_to's own) */
} mv_part_t;

enum { MV_SEQL_CLIP, MV_SEQL_PAGE, MV_SEQL_EDIT };   /* a load: a clip (the track as its clip), a page's write
                                                   (changed), SEQ EDIT's result (changed, TRANSPOSE kept) */
typedef struct {
    mv_patch_t patch;                           /* UPPER's sound (a single's): main loop writes bytes, the ISR reads */
    mv_patch_t lower;                           /* LOWER's sound (played in DUAL / SPLIT) */
    volatile uint8_t perf[MV_PF_N];             /* how the two are played (MV_PF_*; main loop writes) */
    mv_part_t part[2];                          /* UPPER, LOWER */
    uint32_t slice_key;                         /* the cut the voices are in (mode, voice split, nv) */
    mv_voice_t v[MV_NV];
    volatile int32_t bend14;                    /* pitch bend, -8192..+8191 */
    volatile uint32_t wheel;                    /* mod wheel CC1, 0..127 */
    /* JP-8080 CONTROL and VELOCITY (Kris 22 Nov; MORPH in mv_voice.c): each of the 40 morph-able parameters moves by
     * its CONTROL offset x ctl / 127, and with pvelo by its VELOCITY offset (VELO SW on) x velocity / 127. Both 0:
     * the patch's own bytes, exactly as before */
    volatile uint8_t ctl;                       /* CONTROL, 0..127 (main loop: the keys' pressure, MIDI channel
                                                   pressure; a patch's BEND MORPH ON adds the bend's upper half) */
    volatile uint8_t pvelo;                     /* GLOBAL PATCH VELO: 1 the patches' VELOCITY offsets apply (main loop) */
    int32_t ctl_s;                              /* CONTROL as the engine plays it: ctl smoothed (~9 ms), Q8 (the keys'
                                                   pressure moves fast and jitters: unsmoothed, its steps clicked) */
    int32_t tone_db, tone_dt;                   /* TONE's gains at the end of the last block (mv_tone ramps from them) */
    uint8_t tone_ready;                         /* tone_db / tone_dt hold a block's gains (0: none yet) */
    volatile uint32_t evq[MV_EVQ];              /* note events: direct << 18 | to << 16 | on << 15 | note << 7 |
                                                   velocity (direct: to as given, not routed by the mode / split) */
    volatile uint32_t ev_w, ev_r;
    uint32_t ages;
    uint32_t smp;                               /* samples rendered (wraps): GLIDE CHORD's time */
    volatile uint32_t nv;                       /* voices that take new notes, 1..MV_NV (set by the main loop: a
                                                   voice above it finishes its note and then rests) */
    int32_t tone_b, tone_t;                     /* tone one-pole states (bass LP, treble LP), Q24 */
    mv_fx_t fx;                                 /* MULTI-FX / DISTORTION / DELAY / limiter (mv_fx.c) */
    mv_rv_t rv;                                 /* the plate reverb after them (mv_reverb.c) */
    volatile uint8_t rvb[MV_RV_N];              /* its settings (global, not in the patch: the main loop sets them) */
    mv_lim_t fxlim;                             /* the FX limiter: after MULTI-FX / DELAY, before the reverb (the JT's
                                                   place; Kris 5 Nov 1a, M-vance's look-ahead law in place of the JT's) */
    mv_lim_t lim;                               /* the output limiter, last of all (mv_lim.c) */
    mv_arp_t arp;                               /* the arpeggiator (mv_arp.c, Skiff's): runs on the ISR, a tick a block */
    volatile uint8_t arpb[MV_ARP_N];            /* its settings (global; the panel sets them) */
    volatile uint8_t arpsync;                   /* ARP 3/3 SYNC (Kris 29 Dec 2026): 0 KEY, the arp's beat 1 is the key;
                                                   1 BEAT, its steps fall on the running sequencer's grid (global) */
    volatile uint8_t tempo;                     /* TEMPO, BPM (global; the main loop turns it into arp_beat) */
    volatile uint8_t outg;                      /* GLOBAL OUT GAIN (Kris 18 Dec 2026): MV_OUTG_0DB / 3DB / 6DB, on L R after
                                                   the FX, before the FX limiter (the main loop; 0 dB until it loads) */
    volatile uint32_t arp_beat;                 /* a quarter note in samples: TEMPO, or the MIDI clock's (main loop) */
    volatile uint32_t lfo1_sync_inc[2];         /* a part's synced LFO1 step (mv_lfo_sync_inc), 0 free: main loop sets */
    uint8_t sync_s[2];                          /* main loop: the LFO1 SYNC byte each part's step was made for */
    uint32_t sync_beat[2];                      /* main loop: and the beat (samples) it was made for */
    volatile uint32_t fx_minc;                  /* UPPER's CHORUS SYNC RATE as a Multi-FX LFO step (Q32 a sample), 0 the
                                                   type's own rate, MV_FX_MINC_LFO1 follow LFO1: main loop sets */
    volatile uint32_t fx_dtap;                  /* UPPER's DELAY SYNC as the L tap (samples, Q12), 0 TIME: main loop */
    uint8_t fx_ds, fx_cs;                       /* main loop: the DELAY SYNC / CHORUS SYNC RATE bytes those were made for */
    uint32_t fx_beat;                           /* main loop: and the beat */
    volatile uint8_t arp_start;                 /* step 1 now: MIDI START (main loop), PLAY (seq_block) */
    uint8_t arp_live;                           /* the arp the ISR is running (follows arpb[ON] at a block's start) */
    mv_seq_t seq;                               /* the sequencer (mv_seq.c): runs on the ISR, beside the arp */
    volatile uint8_t seqb[MV_SQ_N];             /* its settings: LENGTH x 2, QUANT, MUTE x 2 (global; the panel) */
    volatile uint8_t seq_run;                   /* the transport: 1 running (main loop: PLAY, REC, MIDI START/STOP) */
    volatile uint8_t seq_restart;               /* from bar 1 again while running (MIDI START; main sets, ISR clears) */
    volatile uint8_t seq_arm;                   /* tracks recording: MV_TO_UP / MV_TO_LO bits (main loop: REC) */
    volatile uint8_t seq_clear[2];              /* a track to empty: MV_SQC_ALL / NOTES / AUTO (main loop sets, the
                                                   ISR clears) */
    volatile uint8_t seq_ext;                   /* started by MIDI START: the ticks held to the clock's pulses */
    volatile uint32_t seq_pulse;                /* MIDI clock pulses since that START (main loop counts them) */
    volatile uint32_t seq_at;                   /* a start or jump to song tick seq_at - 1 (0: none): mv_seq_locate in place
                                                   of bar 1 (a DAW's position: JT-80x0 on VIBE FM; the FM-1 sets none) */
    uint8_t seq_live, seq_armed;                /* the transport and the arming the ISR is running with */
    uint8_t seq_xkey[2][16];                    /* keys (bit by note, by part) TRANSPOSE took: their key-ups are dropped
                                                   for that part, so they cannot end the line's notes (Kris 21 Dec) */
    volatile uint8_t ckb[MV_CK_N];              /* the metronome's settings: CLICK, LEVEL, COUNT-IN (global; the panel,
                                                   mv_click.h; Kris 3 Dec) */
    mv_click_t click;                           /* the metronome's click (ISR) */
    uint32_t ck_acc;                            /* the COUNT-IN: samples into its beat .. */
    volatile uint8_t ck_pre;                    /* .. and its beats still to come (0: not counting; the main loop
                                                   holds CLK OUT's START until it is 0) */
    mv_seq_ev_t seq_lbuf[MV_SEQ_NEV];           /* a clip to load (phase 3): the main loop fills it, then asks .. */
    uint16_t seq_ln;                            /* .. its events, .. */
    uint8_t seq_lroot;                          /* .. its ROOT, .. */
    const uint8_t *seq_lrom;                    /* .. or a factory clip's flash events (then seq_lbuf unused) and
                                                   their bytes (seq_ln: their events), .. */
    uint16_t seq_lbytes;
    volatile uint8_t seq_load;                  /* .. the track + 1 (0: none); the ISR loads it and clears this. The
                                                   main loop touches seq_lbuf only while this is 0 */
    uint8_t seq_lkind;                          /* .. and what it is (set before seq_load): MV_SEQL_* (Kris 16 Dec) */
    volatile uint8_t seq_both;                  /* a track (bit by part) that plays both parts: a program link's TARGET
                                                   UP>BOTH / LO>BOTH (mv_link.h; main loop writes, Kris 16 Dec) */
    volatile uint8_t seq_lwrap;                 /* a LOAD (set before it) taken at its track's loop start while the
                                                   sequencer runs, not at once (a program's links, Kris 17 Dec); the
                                                   ISR clears it as it takes the load */
    volatile uint8_t seq_llen;                  /* .. then its LENGTH: set by the ISR as it takes it (0: set already) */
    volatile uint8_t seq_ldrop;                 /* .. the ISR dropped such a load: the track was recorded into or
                                                   edited meanwhile (its work kept; the main loop clears this) */
    volatile uint8_t seq_lhold;                 /* parts (bits) with edits not yet handed back (SEQ EDIT: main loop) */
    volatile uint8_t seq_bnext;                 /* seq_both to come: 0x80 | bits; the ISR applies it once no load
                                                   waits, ending the notes of a track whose parts change (0 none) */
    /* the sequencer's automation (Kris 20 Nov, mv_seq.h AUTOMATION): two one-way rings of part << 14 | cc << 7 | value.
     * In: knob moves to record (main loop writes, the ISR takes them into an armed track); out: points played (the
     * ISR writes, the main loop applies them as CCs: mvance.c). A full ring drops the newest (a point's next one,
     * MV_SEQ_PT_GAP ticks on, carries the knob on) */
    volatile uint16_t au_in[MV_AUQ];
    volatile uint32_t au_out[MV_AUQ];           /* (a point: its tick too, for its SHAPE: mv_engine_point) */
    volatile uint32_t au_in_w, au_in_r, au_out_w, au_out_r;
    uint8_t au_take[2][16];                     /* main loop: CCs a live knob took over from a part's playback (a bit a
                                                   CC: its points are not applied) .. */
    uint8_t au_take_w[2];                       /* .. until the track's loop goes round (seq.t[].wraps moves on) */
#if MV_PROFILE
    volatile uint32_t prof_osc, prof_flt;       /* MV_PROFILE: ticks spent in the oscillators / the filter */
#endif
#if !MV_MELODEE
    volatile uint8_t all_off;                   /* everything out at the next block (mv_engine_all_off sets, the ISR clears) */
#endif
    int16_t jf_line[MV_NV][MV_JFBK_LEN];        /* FEEDBACK OSC: each voice's delay line (mv_build.h; last, so the
                                                   other members keep their small offsets) */
} mv_engine_t;



void mv_engine_init(mv_engine_t *e);
/* SEQ GATE: part's gate to val (0..127, 127 open; above 127: 127). Safe from the main loop and the ISR (a byte) */
void mv_engine_gate(mv_engine_t *e, uint32_t part, uint32_t val);
void mv_engine_note_on(mv_engine_t *e, uint32_t note, uint32_t vel);   /* main loop */
void mv_engine_note_off(mv_engine_t *e, uint32_t note);                 /* main loop */
/* the same with a destination: MV_TO_UP / MV_TO_LO / MV_TO_ROUTE (MIDI in, gated by the parts' channels) */
void mv_engine_note_to(mv_engine_t *e, uint32_t note, uint32_t vel, uint32_t to);   /* vel 0: off */
/* a key straight to the part(s) to (MV_TO_* bits), past the mode and the split: the FM-1's own keys, which follow
 * PART SELECT / PANEL (Kris 7 Nov, 1a: the caller picks the parts). vel 0: off (to every part, as ever) */
void mv_engine_note_direct(mv_engine_t *e, uint32_t note, uint32_t vel, uint32_t to);
/* main loop: every note out, a one-block fade (the platform, before an update or a restart; J2, 31 Dec 2026): the keys,
 * the arp's (a latched chord too), the sequencer stops and disarms. The effects' tails ring on. What is played after
 * it sounds as ever */
void mv_engine_all_off(mv_engine_t *e);
void mv_engine_render(mv_engine_t *e, int32_t *out, uint32_t n);        /* ISR: n stereo frames, adds Q15 */
/* main loop: a knob (or a MIDI CC) moved CC cc of part's sound to val. Its track armed and running: the move is
 * recorded (an automation point, mv_seq_point on the ISR); returns 1 then. Running, not armed: the knob takes that
 * CC over from the track's playback until its loop goes round (au_take); 0 */
int mv_engine_knob(mv_engine_t *e, uint32_t part, uint32_t cc, uint32_t val);
/* main loop: the next automation point played (tick << 17 | part << 14 | cc << 7 | value; its tick's offset in the
 * 4-tick grid is its SHAPE, mv_ramp.h), or -1 when none waits */
int32_t mv_engine_point(mv_engine_t *e);
/* main loop, after arp_beat or a program / perf byte may have moved: each part's synced LFO1 step from its LFO1 SYNC
 * byte and arp_beat. A divide only when the byte changes or the beat moves more than 1/512 (0.2 %) from the one the
 * step was made for: MIDI clock jitter leaves the step alone (Kris 5 Nov, fix 2) */
void mv_engine_sync(mv_engine_t *e);
/* fx_minc's "follow UPPER's LFO1" (CHORUS SYNC RATE 23): the ISR takes LFO1's block step / MV_CTL. A real step is
 * never this (at most 2^32 x 24 / (6 x a 240 BPM beat), about 1.6 M) */
#define MV_FX_MINC_LFO1 0xFFFFFFFFu
int mv_engine_sounding(const mv_engine_t *e, uint32_t note);            /* a key held for this note */
/* the key LEDs (main loop; Kris 15 Nov, as M-Vsynth2's vs_engine_lit): on, a bit a note (on[n >> 5] bit n & 31), a
 * voice with its gate open (a key, MIDI, the arp, the sequencer); rel, a voice sounding on in its release. A read of
 * the voices without a lock: a stale bit only lights a key one pass late */
void mv_engine_lit(const mv_engine_t *e, uint32_t on[4], uint32_t rel[4]);
int mv_engine_quiet(const mv_engine_t *e);                              /* nothing sounds, not even a release */
uint32_t mv_engine_active(const mv_engine_t *e);                        /* voices sounding now (for the meter) */
int mv_core1_online(void);                     /* 1: the second core renders half the voices (mv_dsp.c) */
/* the voices the engine may use now: all MV_NV with the second core, MV_NV_ONE without it (a unit whose CPU1 is off
 * or retired: the rest would overrun CPU0's buffer). The VOICES setting keeps its value; the cap applies at use */
static inline uint32_t mv_nv_avail(void)
{
#if MV_NV > MV_NV_ONE                           /* (by the preprocessor: an 8-voice build never calls mv_core1_online,
                                                   so its tests link without it at any -O) */
    return mv_core1_online() ? MV_NV : MV_NV_ONE;
#else
    return MV_NV;
#endif
}
/* the voice split (PERFORM VOICES, MV_PF_VSPLIT 0..6 as stored: 1+7 .. 7+1 of 8) spread over n voices: the ends
 * stay 1+(n-1) and (n-1)+1 (a one-voice bass under the rest; Kris 2 Dec), the middle the even split, the rest
 * rounded between. LOWER's share. At 8 it is vs + 1 exactly (the bank's meaning); at 12: 1 3 4 6 8 9 11 */
static inline uint32_t mv_vsplit_lo(uint32_t vs, uint32_t n)
{
    return 1u + ((vs % 7u) * (n - 2u) + 3u) / 6u;
}
uint32_t mv_core1_job_ticks(void);             /* CPU1 render time (wrapping tick sum); 0 without the second core */
uint32_t mv_core1_wait_ticks(void);            /* CPU0 time spent waiting at the join (wrapping tick sum) */
/* the TONE stage on a mono bus (Q15), BASS / TREBLE bytes (64 = flat). Used by render; public for the tests */
void mv_tone(mv_engine_t *e, int32_t *bus, uint32_t n, uint32_t bass, uint32_t treble);
