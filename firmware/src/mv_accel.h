/* SPDX-License-Identifier: GPL-3.0-only */
/* mv_accel.h: knob acceleration by turning speed (Kris 17 Dec; claude/jt80x0-encoder-accel-proposal-2026-12-17.md).
 *
 * The main loop takes a knob's detents once a pass (fm1_enc_take), so one pass can hold several. The speed is
 * the time per DETENT: (now - the last pass that had detents) / detents, smoothed over the passes. Before, the
 * test was the time between PASSES (< 40 ms: x4), so the time a pass took to draw set the speed: a fast spin
 * on a busy page stayed x1, and near 40 ms the knob jumped between x1 and x4.
 *
 *   ms per detent (smoothed)   >= 40   20..40   10..20   < 10
 *   steps per detent             x1      x2       x4      x8
 *
 * The first pass of a turn (no detent for MV_ACC_IDLE ms before it, or the other way round) is x1 and starts
 * the average at MV_ACC_X1 ms, so a single click or a slow turn is always one step a detent. */
#pragma once
#include <stdint.h>

#define MV_ACC_IDLE 100u                        /* ms with no detent: the next one starts a new turn (any gap
                                                   >= MV_ACC_X1 is x1 anyway; this only restarts the average) */
#define MV_ACC_X1 40u                           /* ms per detent: x1 at and above */
#define MV_ACC_X2 20u                           /* x2 at and above (below MV_ACC_X1) */
#define MV_ACC_X4 10u                           /* x4 at and above (below MV_ACC_X2); x8 below */

typedef struct {
    uint32_t t;                                 /* fm1_ms of the last pass with detents (0: none yet) */
    uint16_t per;                               /* smoothed ms per detent, Q4 */
    int8_t dir;                                 /* the turn's direction: +1, -1 (0: none yet) */
} mv_accel_t;

static inline void mv_accel_reset(mv_accel_t *a)
{
    a->t = 0; a->per = (uint16_t)(MV_ACC_X1 * 16u); a->dir = 0;
}

/* d detents taken at now (ms): the steps they make, d x 1, 2, 4 or 8 */
static inline int32_t mv_accel(mv_accel_t *a, int32_t d, uint32_t now)
{
    const uint32_t n = (uint32_t)(d < 0 ? -d : d), dt = now - a->t;
    const int8_t dir = d < 0 ? -1 : 1;
    int32_t m = 1;
    if (d == 0) return 0;
    if (a->t == 0u || dt >= MV_ACC_IDLE || dir != a->dir)
        a->per = (uint16_t)(MV_ACC_X1 * 16u);   /* a new turn: x1, the average from slow */
    else {
        a->per = (uint16_t)((a->per + dt * 16u / n) / 2u);   /* half the last, half this pass: (dt < 150, no
                                                   overflow) follows a change of speed in ~2 passes */
        m = a->per >= MV_ACC_X1 * 16u ? 1 : a->per >= MV_ACC_X2 * 16u ? 2 : a->per >= MV_ACC_X4 * 16u ? 4 : 8;
    }
    a->t = now ? now : 1u;                      /* (never 0: 0 is "none yet") */
    a->dir = dir;
    return d * m;
}
