/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0 SEQ EDIT: a track's notes edited on the FM-1 (Kris 14 Dec 2026, claude/jt80x0-poly-glide-seq-edit-proposal-
 * 2026-12-14.md 3b, signed off with the recommendations; built in step 2 of claude/jt80x0-seq-update-combined-plan-
 * 2026-12-16.md). The page (mv_ui.c SEQ 3/5) turns knobs and keys into the calls below; mvance.c loads a track in,
 * and hands the result back to the ISR (mv_seq_edit) once the knobs rest.
 *
 *   notes     the track's events as notes: on tick, length, pitch, velocity, sorted by (on, pitch). Automation points
 *             are kept as they were (never edited here) and go back with the notes
 *   cursor    a STEP (a grid's length: QUANT, OFF = 1/16) and, in it, one of the notes that start there (lowest
 *             first) or none (an empty step). K1 walks: each note of a step, then the next step. Moving the cursor
 *             selects the note under it alone
 *   select    SEL + K1 adds the next note (in the same order) / takes the last added off again
 *   edits     on every selected note: K2 pitch, K3 move by the grid (round the loop), K4 length by the grid, SEL + K2
 *             velocity; REC deletes; PLAY + K1 SLIDE (each one lasts to the next start of another note, + 1 tick, so
 *             the chords overlap and GLIDE MODE CHORD slides them); SEL + REC undo (one level; undo again: redo)
 *   keys      step entry: each key down adds its note at the cursor's step, a grid long (several held: a chord);
 *             when the last key is up the cursor goes one step on
 *   rules     a pitch never overlaps itself in what goes back: an earlier note is cut where the next one of that pitch
 *             starts (same start: the selected one stays). The edit copy keeps every length, so moving a note past
 *             another of its pitch and back leaves that one whole. Lengths 6 ticks .. the loop - 1. At most MV_SEQ_NEV events with the points
 *             (a key past it: refused, full set)
 *
 * Main loop only; no flash, no screen. #included into mvance.c before mv_ui.c. */
#pragma once
#include <stdint.h>
#include "mv_seq.h"

#define MV_SED_NMAX (MV_SEQ_NEV / 2u)           /* notes at most (each an on and an off) */
#define MV_SED_MINLEN 6u                        /* the shortest note (ticks: a 1/64) */
enum { MV_SED_SEL = 1, MV_SED_CUR = 2 };        /* a note's flags */

typedef struct {
    uint16_t on, len;                           /* its tick in the loop; ticks long (its off: (on + len) % L) */
    uint8_t note, vel, fl, pad;
} mv_sed_note_t;

typedef struct {
    uint8_t on;                                 /* a track is in (else nothing below means anything) */
    uint8_t part;                               /* which (MV_PART_*) */
    uint16_t L, grid;                           /* its loop, the step (ticks) */
    uint16_t pos;                               /* the cursor's step: its first tick */
    int16_t cur;                                /* the cursor's note (an index of n), -1: none (an empty step) */
    uint16_t nn, npt, un;                       /* notes, points, notes kept for undo */
    uint8_t root;                               /* TRANSPOSE's ROOT going back (MV_SEQ_NOROOT: none) */
    uint8_t keys;                               /* step entry: keys down now */
    uint8_t full;                               /* the last key was refused (no room) */
    uint8_t lastop;                             /* the kind of the last change (undo keeps the state before a new kind) */
    uint8_t uhave;                              /* there is an undo copy */
    uint16_t upos;                              /* the cursor's step when the undo copy was taken */
    uint32_t ver;                               /* +1 each change, the cursor's too (the roll redraws) */
    uint32_t cver;                              /* +1 each change to the notes (mvance.c hands them back) */
    mv_sed_note_t n[MV_SED_NMAX];
    mv_sed_note_t u[MV_SED_NMAX];               /* undo: the notes before the last change of a new kind */
    mv_seq_ev_t pt[MV_SEQ_NEV];                 /* the automation points, as they were */
} mv_sed_t;

/* the track's events in (ticks past L dropped, as a SAVE does), grid the step; the cursor kept where it was if
 * keep (the same track again), else at the start */
void mv_sed_load(mv_sed_t *s, uint32_t part, const mv_seq_ev_t *ev, uint32_t n, uint32_t L, uint32_t grid,
                 uint32_t root, int keep);
/* the events to hand back (sorted: tick, then offs, points, ons), into out (MV_SEQ_NEV); their count */
uint32_t mv_sed_events(const mv_sed_t *s, mv_seq_ev_t *out);
/* the ROOT to hand back: the track's, or (none yet) the first note's */
uint32_t mv_sed_root(const mv_sed_t *s);

void mv_sed_cursor(mv_sed_t *s, int32_t d);     /* K1 */
void mv_sed_grow(mv_sed_t *s, int32_t d);       /* SEL + K1 */
void mv_sed_pitch(mv_sed_t *s, int32_t d);      /* K2: semitones */
void mv_sed_vel(mv_sed_t *s, int32_t d);        /* SEL + K2 */
void mv_sed_move(mv_sed_t *s, int32_t d);       /* K3: steps */
void mv_sed_length(mv_sed_t *s, int32_t d);     /* K4: steps */
void mv_sed_delete(mv_sed_t *s);                /* REC */
void mv_sed_slide(mv_sed_t *s);                 /* PLAY + K1 */
void mv_sed_undo(mv_sed_t *s);                  /* SEL + REC */
void mv_sed_all(mv_sed_t *s);                   /* every note selected (SEL + F#: Kris 17 Dec) */
void mv_sed_key(mv_sed_t *s, uint32_t note, uint32_t vel, int on);   /* a key (step entry) */
uint32_t mv_sed_nsel(const mv_sed_t *s);        /* notes selected */
