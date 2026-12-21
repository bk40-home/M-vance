/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0's automation ramps: implementation (the rules in mv_ramp.h). The table: main loop only; find / end / value
 * also from the ISR (SEQ GATE). */
#include "mv_ramp.h"

uint32_t mv_ramp_value(uint32_t v0, uint32_t v1, uint32_t f, uint32_t shape)
{
    uint32_t g, q;
    int32_t d = (int32_t)v1 - (int32_t)v0;
    if (f >= MV_RAMP_ONE) return v1;
    switch (shape) {
    case MV_RAMP_EXP: g = f * f >> 15; break;   /* slow start: f squared */
    case MV_RAMP_LOG: q = MV_RAMP_ONE - f; g = MV_RAMP_ONE - (q * q >> 15); break;   /* fast start: its mirror */
    case MV_RAMP_LIN: g = f; break;
    default: return v0;                         /* (STEP: no ramp) */
    }
    return (uint32_t)(((int32_t)(v0 << 15) + d * (int32_t)g + (int32_t)(MV_RAMP_ONE / 2u)) >> 15);   /* (>= 0: v0
                                                   plus a part of the way to v1, so 0..127) */
}

int mv_ramp_find(const mv_seq_ev_t *ev, uint32_t n, const uint8_t *rom, uint32_t bytes, uint32_t len,
                 uint32_t tick, uint32_t cc, uint32_t *t1, uint32_t *v1)
{
    uint32_t i, t, nt, v, seen = 0, have0 = 0, t0 = 0, x0 = 0;
    mv_seq_rd_t rd;
    if (rom) mv_seq_rd_start(&rd, rom, bytes);
    for (i = 0; rom ? (uint32_t)mv_seq_rd_next(&rd, &t, &nt, &v) : i < n; i++) {
        if (!rom) { t = ev[i].tick; nt = ev[i].note; v = ev[i].vel; }
        if (t >= len || !(v & MV_SEQ_PT) || (nt & 127u) != cc) continue;
        if (seen) { *t1 = t; *v1 = v & 127u; return 1; }   /* the next one after it */
        if (t == tick && !seen) { seen = 1; continue; }     /* the point it starts at */
        if (!have0) { have0 = 1; t0 = t; x0 = v & 127u; }  /* the CC's first: the next one round the loop */
    }
    if (!seen || !have0) return 0;              /* (not there; or the CC's only point) */
    *t1 = t0; *v1 = x0;
    return 1;
}

void mv_ramp_clear(mv_ramp_tb_t *b)
{
    uint32_t k;
    for (k = 0; k < MV_RAMP_N; k++) b->r[k].used = 0;
}

void mv_ramp_drop(mv_ramp_tb_t *b, uint32_t cc)
{
    uint32_t k;
    for (k = 0; k < MV_RAMP_N; k++) if (b->r[k].used && b->r[k].cc == cc) b->r[k].used = 0;
}

int mv_ramp_open(mv_ramp_tb_t *b, uint32_t cc, uint32_t tick, uint32_t val)
{
    uint32_t k, shape = MV_RAMP_SHAPE(tick);
    mv_ramp_t *r = 0;
    mv_ramp_drop(b, cc);
    if (shape == MV_RAMP_STEP || cc > 127u || val > 127u) return 0;
    for (k = 0; k < MV_RAMP_N && !r; k++) if (!b->r[k].used) r = &b->r[k];
    if (!r) return 0;                           /* (full: a STEP) */
    r->used = 1; r->need = 1; r->cc = (uint8_t)cc; r->shape = (uint8_t)shape;
    r->v0 = r->v1 = r->last = (uint8_t)val;
    r->tick = (uint16_t)tick; r->t0 = (uint16_t)(tick - shape); r->dur = 0;
    return 1;
}

int mv_ramp_end(mv_ramp_t *r, uint32_t t1, uint32_t v1, uint32_t len)
{
    uint32_t g1 = t1 - MV_RAMP_SHAPE(t1), dur;
    r->need = 0;
    if (!len || r->t0 >= len) { r->used = 0; return 0; }
    dur = (g1 + len - r->t0) % len;
    if (!dur) { r->used = 0; return 0; }        /* (in the same grid step: nowhere to ramp) */
    r->v1 = (uint8_t)(v1 & 127u); r->dur = (uint16_t)dur;
    return 1;
}

void mv_ramp_run(mv_ramp_tb_t *b, uint32_t pos, uint32_t len, void (*apply)(void *ctx, uint32_t cc, uint32_t val),
                 void *ctx)
{
    uint32_t k, el, v;
    for (k = 0; k < MV_RAMP_N; k++) {
        mv_ramp_t *r = &b->r[k];
        if (!r->used || r->need) continue;
        if (!len || r->t0 >= len || pos >= len) { r->used = 0; continue; }   /* (LENGTH cut it off) */
        el = (pos + len - r->t0) % len;
        if (el >= r->dur) { r->used = 0; continue; }   /* at its end: the next point lands itself */
        v = mv_ramp_value(r->v0, r->v1, el * MV_RAMP_ONE / r->dur, r->shape);
        if (v != r->last) { r->last = (uint8_t)v; apply(ctx, r->cc, v); }
    }
}
