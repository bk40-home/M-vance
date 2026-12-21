/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0's automation ramps (Kris 19 Dec: claude/jt80x0-seq-cc-ramps-proposal-2026-12-19.md, 2a with the
 * recommendations 1a 2a 3a 4a 5a). The CCs' ramps: main loop only (the ISR only says which point played,
 * mv_engine_point). SEQ GATE's ramps (Kris 21 Dec): the ISR, through mv_ramp_find / mv_ramp_end / mv_ramp_value
 * only (they touch nothing but their arguments), one ramp a part (mv_voice.c gate_point)
 *   SHAPE    a point's tick offset inside its 4-tick grid step (MV_SEQ_PT_GRID) is its shape: 0 STEP (every point
 *            written before this), 1 LIN, 2 EXP (slow start), 3 LOG (fast start). The point plays at its exact tick,
 *            1..3 ticks after its grid line (1a), and its own value lands then, as a STEP point's does
 *   RAMP     a shaped point ramps from its value to the next point on the same CC (round the loop when it is the
 *            last one). The ramp's time runs from the point's grid line to the next point's grid line, so the path is
 *            where it should be however late the start played. The next point ends it (and may start the next ramp)
 *   APPLIED  only when the 7-bit value moves (the patch byte is all the engine sees)
 *   LIMITS   MV_RAMP_N ramps a part at once (more: the point plays as STEP); a CC's only point, or a next point in
 *            the same grid step, ramps nowhere (STEP) */
#ifndef MV_RAMP_H
#define MV_RAMP_H
#include <stdint.h>
#include "mv_seq.h"

enum { MV_RAMP_STEP, MV_RAMP_LIN, MV_RAMP_EXP, MV_RAMP_LOG };
#define MV_RAMP_SHAPE(tick) ((uint32_t)(tick) & (MV_SEQ_PT_GRID - 1u))   /* a point's shape, from its tick */
#define MV_RAMP_N 8u                            /* ramps a part at once */
#define MV_RAMP_ONE 32768u                      /* the whole way along a ramp (Q15) */

/* the value f of the way along (0 .. MV_RAMP_ONE) a ramp of shape from v0 to v1 (0..127), rounded */
uint32_t mv_ramp_value(uint32_t v0, uint32_t v1, uint32_t f, uint32_t shape);

/* in a track's events (flash: rom, bytes when rom is not 0; else RAM: ev, n), the point after the one on CC cc at
 * tick (its exact tick), round the loop: 1, its tick and value; 0 when that point is not there or is the CC's only
 * one. len: the loop (events at or past it are not in it) */
int mv_ramp_find(const mv_seq_ev_t *ev, uint32_t n, const uint8_t *rom, uint32_t bytes, uint32_t len,
                 uint32_t tick, uint32_t cc, uint32_t *t1, uint32_t *v1);

typedef struct {
    uint8_t used;                               /* a ramp is here .. */
    uint8_t need;                               /* .. its end still to find (mv_ramp_find, then mv_ramp_end) */
    uint8_t cc, shape;
    uint8_t v0, v1;                             /* from, to */
    uint8_t last;                               /* the value last applied */
    uint16_t tick;                              /* the point it started at (its exact tick: how it is found again) */
    uint16_t t0, dur;                           /* its grid line, and its length in ticks */
} mv_ramp_t;
typedef struct { mv_ramp_t r[MV_RAMP_N]; } mv_ramp_tb_t;

void mv_ramp_clear(mv_ramp_tb_t *b);
void mv_ramp_drop(mv_ramp_tb_t *b, uint32_t cc);   /* the ramp on cc, if any, gone */
/* a shaped point on cc played at tick with val (already applied): its ramp opened, its end to find (need); one on
 * cc already replaced. 0: no room (it stays a STEP) */
int mv_ramp_open(mv_ramp_tb_t *b, uint32_t cc, uint32_t tick, uint32_t val);
/* the ramp's end (mv_ramp_find's), in a loop of len: 0 when it ramps nowhere (dropped) */
int mv_ramp_end(mv_ramp_t *r, uint32_t t1, uint32_t v1, uint32_t len);
/* every found ramp at pos (the tick last played, 0 .. len - 1): apply(ctx, cc, value) when its value moved; one at
 * or past its end dropped (the next point applies itself) */
void mv_ramp_run(mv_ramp_tb_t *b, uint32_t pos, uint32_t len, void (*apply)(void *ctx, uint32_t cc, uint32_t val),
                 void *ctx);
#endif
