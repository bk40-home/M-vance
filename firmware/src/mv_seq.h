/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance sequencer: two real-time recording tracks, LOWER and UPPER (Kris 6 Nov 2026, phase 1 of
 * fm1-port/mvance-sequencer-proposal-2026-11-06.md; signed off "go with all your recommendations": 1a 2a 3a 4a 5a
 * 6a 7a, 256 events a track, MIDI START / STOP drive it).
 *
 *   TRACKS   one per part (MV_PART_UP / MV_PART_LO): a track plays only into its own part (the engine's ev_play), so
 *            it uses that part's voices, play mode and glide. In SINGLE only UPPER has voices (4a): LOWER's events go
 *            nowhere
 *   RECORD   real time (3a): the keys a part gets while its track is armed and the transport runs, timed in ticks
 *            of MV_SEQ_PPQN a quarter (5.2 ms at 120 BPM). QUANT moves each note-on to the nearest grid line as it
 *            is written; its note-off moves by the same amount, so the note keeps its length (at least a tick).
 *            Every pass overdubs. A note held across the loop's end simply ends where it was let go, on the next
 *            pass round (the loop is a circle)
 *   PLAY     each tick, the events at that tick into the part; a note the track started is remembered (sound[]),
 *            so STOP, MUTE and CLEAR end exactly what it started
 *   TRANSPOSE (phase 2, Kris 6 Nov: fm1-port/mvance-sequencer-phase2-proposal-2026-11-06.md) a track with TRANSPOSE
 *            on, running and not empty, takes its part's keys: a key sets the track's offset, which stays after the
 *            key goes up (latched). ROOT's note in the octave from C4 plays the line as written; every other key,
 *            on the whole keyboard and at any OCT, moves it by its distance from there (MV_SEQ_XREF, Kris 21 Dec;
 *            was key - ROOT held to +-24). Each note played is held to 0..127. It applies from the next note-on: a note sounding keeps its
 *            pitch, and its note-off ends the pitch it started at (played[]). ROOT: the first note-on written to an
 *            empty track; the panel may set it; CLEAR forgets it (and the offset). A track armed for REC is never
 *            transposed: its keys record and play (Kris 7 Nov), so TRANSPOSE left on cannot swallow a recording
 *   CLIPS    (phase 3, mv_clip.h) a track's events saved to flash and loaded back: mv_seq_load replaces a track's
 *            events (the ISR, at a block's start: what it started ends first), its ROOT with them, the offset 0
 *   VIEW     ver counts every change to a track's events (a write, a CLEAR): the main loop (the piano roll) copies
 *            the events and keeps the copy only if ver did not move meanwhile (the ISR is never interrupted by it)
 *   LENGTH   per track, 1..32 bars of 4/4 (Kris 7 Nov, 2a: any whole number; it was 1 / 2 / 4 / 8), so a 1-bar
 *            bass can run under an 11-bar line
 *   FLASH    (Kris 7 Nov, 1a / 4a) a factory clip plays straight from flash: the track points at its events (delta-
 *            coded, below) and reads the next one as it plays, so neither its length nor its notes are held to the
 *            RAM track's MV_SEQ_NEV. Arming REC on it copies it into RAM first (the caller checks it fits); a LOAD or
 *            CLEAR leaves flash. The coding: each event a varint of (ticks since the last event << 1 | v), then
 *            note | on << 7, then the velocity when v is 1 (it changed: note-ons only; 100 at the loop's start)
 *   CLOCK    the tick comes from the quarter note in samples (TEMPO, or the MIDI clock's average: the arp's beat).
 *            After a MIDI START it is also held to the clock's pulses (4 ticks a pulse): never more than a pulse
 *            ahead, and caught up when behind (64 ticks a block at most), so it cannot drift from the DAW
 *   AUTOMATION (Kris 20 Nov: fm1-port/mvance-seq-automation-proposal-2026-11-20.md, "go with recommended") a
 *            knob moved while the track is armed and running is written as a point: an event whose velocity has bit
 *            7 set (MV_SEQ_PT), note = the JP MODE2 CC, velocity & 127 = its value. Played, a point goes to emit with
 *            that velocity (the engine queues it for the main loop, which applies the CC); it never sounds, never
 *            counts as a note (ROOT, TRANSPOSE) and shares the track's MV_SEQ_NEV with the notes. Points sit on a
 *            4-tick grid (MV_SEQ_PT_GRID: SysEx area 04 carries them in 12 bits), at most one a CC every
 *            MV_SEQ_PT_GAP ticks while a knob turns (the last value of a turn still lands). Touch to replace: while
 *            a CC's knob turns (MV_SEQ_NTOUCH at once; let go after MV_SEQ_PT_HOLD ticks without a move) its old
 *            points are erased as the playhead reaches them. CLEAR takes ALL, NOTES or AUTO (MV_SQC_*)
 *            RAMPS (Kris 19 Dec, mv_ramp.h): a point's tick offset inside its grid step is its SHAPE (0 STEP, as
 *            every point before; 1 LIN, 2 EXP, 3 LOG). Here it is only a tick: the point plays there, as any point
 *   EVENTS   4 bytes: tick, note, velocity (0 = note-off; MV_SEQ_PT set: a point). Kept sorted by tick (at the same
 *            tick, in the order they were written). MV_SEQ_NEV a track (512: 2 KB); a note-on is only written when there is room for it and
 *            for the note-offs still to come, so the cap never leaves a note hanging
 *
 * Runs on the ISR (the engine calls it once per 16-frame block, and from the key queue). Integers only, no
 * division in the per-tick path; no allocation. The notes go out through a callback (the engine: ev_play). */
#pragma once
#include <stdint.h>

#define MV_SEQ_PPQN 96u                         /* ticks a quarter note (5.2 ms at 120 BPM) */
#define MV_SEQ_BAR (4u * MV_SEQ_PPQN)           /* ticks a bar (4/4) */
#define MV_SEQ_NOSRC 0xFFu                      /* track src: no user clip */
#ifndef MV_SEQ_NEV
#define MV_SEQ_NEV 512u                         /* events a track: 256 notes, 2 KB (Kris 6 Nov, decision 8: 256; 512 from 16 Dec,
                                                   capacity A1: claude/jt80x0-seq-update-combined-plan-2026-12-16.md) */
#endif
#define MV_SEQ_NHELD 16u                        /* keys a track can be recording at once (as the arp's held list) */
#define MV_SEQ_SKIP 0x80u                       /* ev.note: written ahead of the playhead this pass (the key already
                                                   sounded live): skipped once, then played every pass after */
#define MV_SEQ_PT 0x80u                         /* ev.vel: an automation point (note: its CC, vel & 127: its value) */
#define MV_SEQ_PT_GRID 4u                       /* a point's tick: a multiple of this */
#define MV_SEQ_PT_GAP 8u                        /* a turning knob's points: one a CC every this many ticks at most */
#define MV_SEQ_PT_HOLD 96u                      /* a knob still this many ticks: let go (touch-replace ends) */
#define MV_SEQ_NTOUCH 4u                        /* CCs a track can be recording at once */
#define MV_SEQ_GATE_CC 85u                      /* SEQ GATE (Kris 13 Dec: claude/jt80x0-seq-bass-gate-proposal-
                                                   2026-12-13.md, 2c): a point on this CC (no JP meaning) is the
                                                   part's gate, 127 open .. 0 shut, taken by the engine in the ISR
                                                   (never a sound parameter, never queued for the main loop) */
enum { MV_SQC_ALL = 1, MV_SQC_NOTES, MV_SQC_AUTO };   /* CLEAR: what goes (the engine's seq_clear[]) */

/* the settings (global, kept in flash with the arp's: Kris 6 Nov, 6a), the engine's seqb[] */
enum { MV_SQ_LENUP, MV_SQ_LENLO, MV_SQ_QUANT, MV_SQ_MUTEUP, MV_SQ_MUTELO, MV_SQ_XPOSE, MV_SQ_N };
#define MV_SQ_LEN(part) (MV_SQ_LENUP + (part))  /* the LENGTH byte of part MV_PART_UP / MV_PART_LO */
#define MV_SQ_MUTE(part) (MV_SQ_MUTEUP + (part))
enum { MV_SQQ_OFF, MV_SQQ_16, MV_SQQ_8, MV_SQQ_16T, MV_SQQ_8T, MV_SQQ_N };   /* QUANT */
enum { MV_SQX_OFF, MV_SQX_LO, MV_SQX_UP, MV_SQX_BOTH, MV_SQX_N };              /* TRANSPOSE: the tracks it is on for */
#define MV_SEQ_XREF 60                          /* TRANSPOSE: the key that plays the line as written is ROOT's note in
                                                   the octave from here (C4 .. B4); the whole keyboard transposes from
                                                   it, OCT by octaves (Kris 21 Dec; was key - ROOT held to +-24) */
#define MV_SEQ_NOROOT 0xFFu                     /* root: none yet (an empty track) */
/* ranges and defaults (the panel and the settings load). LENGTH in bars, 1..32: 0 is never valid, so a settings
 * record from before the sequencer (its spare bytes 0) is seen and given the defaults (mvance.c converts the 1 / 2 /
 * 4 / 8 codes of a record from before 7 Nov) */
#define MV_SEQ_MAXBAR 32u                       /* LENGTH: 1..32 bars (12288 ticks: a 16-bit tick holds it) */
static const uint8_t MV_SQ_MIN[MV_SQ_N] = {1, 1, 0, 0, 0, 0};
static const uint8_t MV_SQ_MAX[MV_SQ_N] = {MV_SEQ_MAXBAR, MV_SEQ_MAXBAR, MV_SQQ_N - 1u, 1, 1, MV_SQX_N - 1u};
static const uint8_t MV_SQ_DEF[MV_SQ_N] = {2, 2, MV_SQQ_16, 0, 0, MV_SQX_OFF};   /* 2 bars each, 1/16, none muted,
                                                   TRANSPOSE off (0: a record from phase 1 reads as off) */

typedef struct {
    uint16_t tick;                              /* when, in the track's loop (0 .. its length - 1) */
    uint8_t note;                               /* the note (bit 7: MV_SEQ_SKIP) */
    uint8_t vel;                                /* 1..127 a note-on, 0 its note-off */
} mv_seq_ev_t;

/* a reader of flash events (the coding above) */
typedef struct {
    const uint8_t *p;                           /* the events */
    uint16_t bytes, pos;                        /* their size; the next byte */
    uint16_t tick;                              /* the last event's tick */
    uint8_t vel;                                /* the velocity now (100 at the start) */
} mv_seq_rd_t;
void mv_seq_rd_start(mv_seq_rd_t *r, const uint8_t *p, uint32_t bytes);
/* the next event: 1 and its tick, note, velocity (0 = note-off); 0 at the end */
int mv_seq_rd_next(mv_seq_rd_t *r, uint32_t *tick, uint32_t *note, uint32_t *vel);

typedef struct {
    mv_seq_ev_t ev[MV_SEQ_NEV];
    uint16_t n;                                 /* events written */
    uint16_t next;                              /* playback: the first event at or after tick */
    uint16_t tick;                              /* the next tick to play (the ones before it have, this pass) */
    uint16_t len;                               /* the loop in ticks the track last played with (0: not yet) */
    uint8_t sound[16];                          /* pitches the track has started and not yet ended (bit per pitch) */
    uint8_t played[128];                        /* the pitch each recorded note is sounding at (offset applied), or
                                                   0xFF: its note-off ends that pitch, whatever the offset is now */
    uint8_t root;                               /* TRANSPOSE's reference note (MV_SEQ_NOROOT: none). The ISR sets it
                                                   (the first note-on, CLEAR); the panel may set it (a byte store) */
    int8_t xpose;                               /* the offset the keys set (-71 .. +67: key - MV_SEQ_XREF - ROOT % 12) */
    uint8_t rec_note[MV_SEQ_NHELD];             /* keys being recorded: the note .. */
    int16_t rec_shift[MV_SEQ_NHELD];            /* .. how far QUANT moved its note-on (ticks, + later) .. */
    uint16_t rec_on[MV_SEQ_NHELD];              /* .. and the tick it was written at */
    uint8_t nrec;
    uint8_t muted;                              /* MUTE as last seen (a change ends its notes) */
    const uint8_t *rom;                         /* a factory clip it plays from flash (0: its RAM events) .. */
    uint16_t rom_bytes, rom_n;                  /* .. its size and events .. */
    mv_seq_rd_t rd;                             /* .. the reader at the next event .. */
    uint16_t rt;                                /* .. which is at tick rt, note rn, velocity rv (0 off) .. */
    uint8_t rn, rv, rhave;                      /* .. (rhave 0: none left this pass) */
    uint8_t wraps;                              /* +1 each time the loop goes round (the main loop: a live knob's
                                                   takeover of a CC ends at the track's bar 1) */
    uint8_t dirty;                              /* (Kris 16 Dec, step 2) changed since a clip was loaded into it or
                                                   saved from it: a recording, a point, a CLEAR, an edit, a page's
                                                   track write. The ISR sets it; a LOAD clears it (mv_seq_load's
                                                   dirty); the main loop clears it after a clip SAVE */
    uint8_t src;                                /* the user clip it came from or was saved to (MV_SEQ_NOSRC: none,
                                                   or a read-only one). The main loop's alone: the ISR never writes it */
    struct {                                    /* knobs being recorded (automation): */
        uint8_t used, cc;                       /* .. the CC .. */
        uint8_t pend;                           /* .. a value not yet written (the gap: 0xFF none) .. */
        uint16_t last;                          /* .. the tick its last point went to .. */
        uint16_t idle;                          /* .. ticks since it last moved (MV_SEQ_PT_HOLD: let go) */
    } tch[MV_SEQ_NTOUCH];
} mv_seq_track_t;

typedef struct {
    mv_seq_track_t t[2];                        /* MV_PART_UP, MV_PART_LO */
    uint32_t acc;                               /* samples x PPQN into the tick (a tick = beat samples of it) */
    uint32_t ticks;                             /* ticks since the start (the MIDI clock lock: 4 a pulse; the LEDs) */
    uint32_t beat;                              /* the quarter note (samples) the last tick ran at */
    uint8_t first;                              /* just started: tick 0 plays on the next mv_seq_tick */
    volatile uint32_t ver;                      /* +1 at every change to the events (the piano roll's check) */
} mv_seq_t;

/* where a note goes: part, note, velocity (0 = off; MV_SEQ_PT set: an automation point, note its CC). ctx: the
 * caller's (the engine) */
typedef void (*mv_seq_emit_t)(void *ctx, uint32_t part, uint32_t note, uint32_t vel);

void mv_seq_init(mv_seq_t *s);                  /* empty tracks, stopped */
void mv_seq_start(mv_seq_t *s);                 /* from bar 1: tick 0 plays on the next mv_seq_tick */
/* from song tick `song` (a DAW's position: JT-80x0 on VIBE FM, Kris 26 Nov): each track at song mod its LENGTH, its next
 * event from there, nothing before it played; ticks = song (a clock lock counts from it). The notes the tracks started
 * end first. That tick plays on the next mv_seq_tick, as mv_seq_start's tick 0 does */
void mv_seq_locate(mv_seq_t *s, const volatile uint8_t *set, uint32_t song, mv_seq_emit_t emit, void *ctx);
/* stopped: the keys still being recorded get their note-offs (now), every note the tracks started ends */
void mv_seq_stop(mv_seq_t *s, const volatile uint8_t *set, mv_seq_emit_t emit, void *ctx);
/* n samples on, at beat samples a quarter note. lock: after a MIDI START, the tick the latest clock pulse is (the
 * engine: (pulses - 1) x 4, the first pulse being beat 1); the ticks run at most 3 past it, and catch up to it
 * when behind. ~0u: free (TEMPO, or a clock with no START) */
void mv_seq_tick(mv_seq_t *s, const volatile uint8_t *set, uint32_t n, uint32_t beat, uint32_t lock,
                 mv_seq_emit_t emit, void *ctx);
/* a key on / off that part got while its track is armed and running: written (vel 0 = off) */
void mv_seq_key(mv_seq_t *s, const volatile uint8_t *set, uint32_t part, uint32_t note, uint32_t vel);
/* the track no longer armed: the keys it was recording get their note-offs now (nothing is left hanging) */
void mv_seq_disarm(mv_seq_t *s, uint32_t part);
/* the track emptied (what: MV_SQC_ALL, NOTES or AUTO: the points only); the notes it started end (not for AUTO) */
void mv_seq_clear(mv_seq_t *s, uint32_t part, uint32_t what, mv_seq_emit_t emit, void *ctx);
/* a knob moved (CC cc to val) for an armed, running track: an automation point (thinned; touch-replace) */
void mv_seq_point(mv_seq_t *s, uint32_t part, uint32_t cc, uint32_t val);
/* TRANSPOSE on for part's track (the setting), and the track has a ROOT (it is not empty) */
int mv_seq_xpose_on(const mv_seq_t *s, const volatile uint8_t *set, uint32_t part);
/* a key for a transposing track: its offset (key - (MV_SEQ_XREF + ROOT % 12)), from the next note-on; each note
 * played is held to 0..127 */
void mv_seq_transpose(mv_seq_t *s, uint32_t part, uint32_t key);
/* a factory clip into part's track, played from flash (bytes of coded events, n of them): its notes end first */
void mv_seq_load_rom(mv_seq_t *s, uint32_t part, const uint8_t *rom, uint32_t bytes, uint32_t n, uint32_t root,
                     mv_seq_emit_t emit, void *ctx);
/* the notes part's track is sounding: ended now (a change of the parts it plays: Kris 17 Dec) */
void mv_seq_flush(mv_seq_t *s, uint32_t part, mv_seq_emit_t emit, void *ctx);
/* the track's flash clip into its RAM events (REC armed on it): at most MV_SEQ_NEV (the caller checks rom_n) */
void mv_seq_unrom(mv_seq_t *s, uint32_t part);
/* a clip into part's track (phase 3): its notes end, then n events (sorted by tick) and the clip's ROOT replace
 * the track's; the playhead runs on (the next event from where it is); nothing being recorded is kept. dirty: what
 * the track's flag becomes (0: a clip LOAD; 1: a page's track write) */
void mv_seq_load(mv_seq_t *s, uint32_t part, const mv_seq_ev_t *ev, uint32_t n, uint32_t root, mv_seq_emit_t emit,
                 void *ctx);
/* SEQ EDIT's result back (Kris 16 Dec, step 2): as a LOAD, but TRANSPOSE's offset stays and the track is changed
 * (dirty) */
void mv_seq_edit(mv_seq_t *s, uint32_t part, const mv_seq_ev_t *ev, uint32_t n, uint32_t root, mv_seq_emit_t emit,
                 void *ctx);
/* the track's loop in ticks, from its LENGTH (1..32 bars) */
uint32_t mv_seq_len(const volatile uint8_t *set, uint32_t part);
