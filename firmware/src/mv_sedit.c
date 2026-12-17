/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0 SEQ EDIT: implementation (what it does in mv_sedit.h). Main loop only. */
#include "mv_sedit.h"

enum { OP_NONE, OP_PITCH, OP_VEL, OP_MOVE, OP_LEN, OP_DEL, OP_SLIDE, OP_KEY, OP_UNDO };

static uint32_t sed_step(const mv_sed_t *s, uint32_t on) { return on / s->grid * s->grid; }
static int32_t imod(int32_t a, int32_t m) { a %= m; return a < 0 ? a + m : a; }

/* sorted by (on, pitch), the cursor's index found again from its flag */
static void sort_on(mv_sed_t *s)
{
    uint32_t i, j;
    for (i = 1; i < s->nn; i++) {               /* (insertion: few notes, nearly sorted after an edit) */
        mv_sed_note_t x = s->n[i];
        for (j = i; j > 0u && (s->n[j - 1u].on > x.on || (s->n[j - 1u].on == x.on && s->n[j - 1u].note > x.note)); j--)
            s->n[j] = s->n[j - 1u];
        s->n[j] = x;
    }
    s->cur = -1;
    for (i = 0; i < s->nn; i++) if (s->n[i].fl & MV_SED_CUR) { s->cur = (int16_t)i; break; }
}

/* the notes sorted again (edits keep every length: a pitch over itself is cut only on the way out, mv_sed_events,
 * so moving a note past another of its pitch and back leaves that one as it was) */
static void normalize(mv_sed_t *s)
{
    uint32_t i;
    for (i = 0; i < s->nn; i++) {
        if (s->n[i].len > s->L - 1u) s->n[i].len = (uint16_t)(s->L - 1u);
        if (!s->n[i].len) s->n[i].len = 1;
    }
    sort_on(s);
}

/* note i as it goes out: 0 if another of its pitch starts at the same tick and wins (selected, or the first), else
 * its length cut where the next of its pitch starts (round the loop) */
static uint32_t out_len(const mv_sed_t *s, uint32_t i)
{
    const mv_sed_note_t *a = &s->n[i];
    uint32_t j, len = a->len, sa = a->fl & MV_SED_SEL;
    for (j = 0; j < s->nn; j++) {
        const mv_sed_note_t *b = &s->n[j];
        uint32_t d;
        if (j == i || b->note != a->note) continue;
        if (b->on == a->on) {
            uint32_t sb = b->fl & MV_SED_SEL;
            if ((sb && !sa) || (sb == sa && j < i)) return 0;   /* (the other one stays) */
            continue;
        }
        d = (uint32_t)imod((int32_t)b->on - (int32_t)a->on, (int32_t)s->L);
        if (d < len) len = d;
    }
    return len;
}

static void keep_undo(mv_sed_t *s, uint32_t op)
{
    uint32_t i;
    if (op == s->lastop) return;                /* (the same kind again: one step for the whole gesture) */
    for (i = 0; i < s->nn; i++) s->u[i] = s->n[i];
    s->un = s->nn; s->upos = s->pos; s->lastop = (uint8_t)op; s->uhave = 1;
}

static void select_cursor(mv_sed_t *s)          /* the cursor's note alone selected */
{
    uint32_t i;
    for (i = 0; i < s->nn; i++) s->n[i].fl = (uint8_t)(s->n[i].fl & ~(MV_SED_SEL | MV_SED_CUR));
    if (s->cur >= 0) s->n[s->cur].fl |= MV_SED_SEL | MV_SED_CUR;
}

static void cursor_at(mv_sed_t *s, uint32_t pos, int last)   /* the cursor on step pos: its first (last) note, or none */
{
    int32_t i, f = -1;
    s->pos = (uint16_t)pos;
    for (i = 0; i < (int32_t)s->nn; i++)
        if (sed_step(s, s->n[i].on) == pos) { f = i; if (!last) break; }
    s->cur = (int16_t)f;
    select_cursor(s);
}

void mv_sed_load(mv_sed_t *s, uint32_t part, const mv_seq_ev_t *ev, uint32_t n, uint32_t L, uint32_t grid,
                 uint32_t root, int keep)
{
    uint16_t open[128];
    uint8_t vel[128];
    uint32_t i, pass, pos = keep && s->on && s->part == part ? s->pos : 0u;
    s->on = 1; s->part = (uint8_t)part; s->L = (uint16_t)(L ? L : MV_SEQ_BAR); s->grid = (uint16_t)(grid ? grid : 24u);
    s->nn = 0; s->npt = 0; s->un = 0; s->keys = 0; s->full = 0; s->lastop = OP_NONE; s->uhave = 0;
    s->root = (uint8_t)(root <= 127u ? root : MV_SEQ_NOROOT);
    for (i = 0; i < 128u; i++) { open[i] = 0xFFFFu; vel[i] = 100u; }
    for (pass = 0; pass < 2u; pass++)           /* (pass 1 only ends notes: an off before its on, a loop on) */
        for (i = 0; i < n; i++) {
            uint32_t t = ev[i].tick, p = ev[i].note & 127u, v = ev[i].vel;
            if (t >= s->L) continue;
            if (v & MV_SEQ_PT) { if (!pass && s->npt < MV_SEQ_NEV) s->pt[s->npt++] = ev[i]; continue; }
            if (v && !pass) {
                if (open[p] != 0xFFFFu && s->nn < MV_SED_NMAX) {   /* (on again without an off: the last ends here) */
                    mv_sed_note_t *a = &s->n[s->nn++];
                    a->on = open[p]; a->len = (uint16_t)(t > open[p] ? t - open[p] : 1u); a->note = (uint8_t)p;
                    a->vel = vel[p]; a->fl = 0; a->pad = 0;
                }
                open[p] = (uint16_t)t;
                vel[p] = (uint8_t)v;                /* (its velocity, kept for when it ends) */
            } else if (!v && open[p] != 0xFFFFu && s->nn < MV_SED_NMAX) {
                mv_sed_note_t *a = &s->n[s->nn++];
                uint32_t b = t + pass * s->L;
                a->on = open[p]; a->len = (uint16_t)(b > open[p] ? b - open[p] : 1u); a->note = (uint8_t)p;
                a->vel = vel[p]; a->fl = 0; a->pad = 0;
                open[p] = 0xFFFFu;
            }
        }
    for (i = 0; i < 128u; i++)                  /* never ended: a grid long */
        if (open[i] != 0xFFFFu && s->nn < MV_SED_NMAX) {
            mv_sed_note_t *a = &s->n[s->nn++];
            a->on = open[i]; a->len = s->grid; a->note = (uint8_t)i; a->vel = vel[i]; a->fl = 0; a->pad = 0;
        }
    normalize(s);
    cursor_at(s, sed_step(s, pos % s->L), 0);
    s->ver++;
}

uint32_t mv_sed_root(const mv_sed_t *s)
{
    uint32_t i, best = 0;
    if (s->root != MV_SEQ_NOROOT || !s->nn) return s->root;
    for (i = 1; i < s->nn; i++) if (s->n[i].on < s->n[best].on) best = i;
    return s->n[best].note;
}

uint32_t mv_sed_events(const mv_sed_t *s, mv_seq_ev_t *out)
{
    uint32_t i, j, m = 0;
    for (i = 0; i < s->nn && m + 2u <= MV_SEQ_NEV; i++) {
        uint32_t len = out_len(s, i);
        if (!len) continue;
        out[m].tick = s->n[i].on; out[m].note = s->n[i].note; out[m].vel = s->n[i].vel ? s->n[i].vel : 1u; m++;
        out[m].tick = (uint16_t)((s->n[i].on + len) % s->L); out[m].note = s->n[i].note; out[m].vel = 0; m++;
    }
    for (i = 0; i < s->npt && m < MV_SEQ_NEV; i++) out[m++] = s->pt[i];
    for (i = 1; i < m; i++) {                   /* by tick, then offs, points, ons (an off before an on of its pitch) */
        mv_seq_ev_t x = out[i];
        uint32_t cx = x.vel & MV_SEQ_PT ? 1u : x.vel ? 2u : 0u;
        for (j = i; j > 0u; j--) {
            const mv_seq_ev_t *y = &out[j - 1u];
            uint32_t cy = y->vel & MV_SEQ_PT ? 1u : y->vel ? 2u : 0u;
            if (y->tick < x.tick || (y->tick == x.tick && cy <= cx)) break;
            out[j] = *y;
        }
        out[j] = x;
    }
    return m;
}

uint32_t mv_sed_nsel(const mv_sed_t *s)
{
    uint32_t i, k = 0;
    for (i = 0; i < s->nn; i++) k += (s->n[i].fl & MV_SED_SEL) != 0u;
    return k;
}

void mv_sed_cursor(mv_sed_t *s, int32_t d)
{
    for (; d > 0; d--) {
        if (s->cur >= 0 && s->cur + 1 < (int32_t)s->nn && sed_step(s, s->n[s->cur + 1].on) == s->pos) {
            s->cur++; select_cursor(s);
        } else cursor_at(s, (uint32_t)imod((int32_t)s->pos + (int32_t)s->grid, (int32_t)(s->L / s->grid * s->grid)), 0);
    }
    for (; d < 0; d++) {
        if (s->cur > 0 && sed_step(s, s->n[s->cur - 1].on) == s->pos) {
            s->cur--; select_cursor(s);
        } else cursor_at(s, (uint32_t)imod((int32_t)s->pos - (int32_t)s->grid, (int32_t)(s->L / s->grid * s->grid)), 1);
    }
    s->lastop = OP_NONE;                        /* (an edit after moving: a new undo step) */
    s->ver++;
}

void mv_sed_grow(mv_sed_t *s, int32_t d)
{
    int32_t i, last = -1;
    for (i = 0; i < (int32_t)s->nn; i++) if (s->n[i].fl & MV_SED_SEL) last = i;
    if (d > 0 && last + 1 < (int32_t)s->nn) {
        for (i = last + 1; d > 0 && i < (int32_t)s->nn; i++, d--) s->n[i].fl |= MV_SED_SEL;
    } else if (d < 0)
        for (i = (int32_t)s->nn - 1; i >= 0 && d < 0; i--)
            if ((s->n[i].fl & MV_SED_SEL) && !(s->n[i].fl & MV_SED_CUR)) { s->n[i].fl &= (uint8_t)~MV_SED_SEL; d++; }
    s->lastop = OP_NONE;
    s->ver++;
}

void mv_sed_pitch(mv_sed_t *s, int32_t d)
{
    uint32_t i;
    if (!mv_sed_nsel(s)) return;
    keep_undo(s, OP_PITCH);
    for (i = 0; i < s->nn; i++)
        if (s->n[i].fl & MV_SED_SEL) {
            int32_t p = (int32_t)s->n[i].note + d;
            s->n[i].note = (uint8_t)(p < 0 ? 0 : p > 127 ? 127 : p);
        }
    normalize(s);
    s->ver++; s->cver++;
}

void mv_sed_vel(mv_sed_t *s, int32_t d)
{
    uint32_t i;
    if (!mv_sed_nsel(s)) return;
    keep_undo(s, OP_VEL);
    for (i = 0; i < s->nn; i++)
        if (s->n[i].fl & MV_SED_SEL) {
            int32_t v = (int32_t)s->n[i].vel + d;
            s->n[i].vel = (uint8_t)(v < 1 ? 1 : v > 127 ? 127 : v);
        }
    s->ver++; s->cver++;
}

void mv_sed_move(mv_sed_t *s, int32_t d)
{
    uint32_t i;
    if (!mv_sed_nsel(s)) return;
    keep_undo(s, OP_MOVE);
    for (i = 0; i < s->nn; i++)
        if (s->n[i].fl & MV_SED_SEL) s->n[i].on = (uint16_t)imod((int32_t)s->n[i].on + d * (int32_t)s->grid, (int32_t)s->L);
    normalize(s);
    if (s->cur >= 0) s->pos = (uint16_t)sed_step(s, s->n[s->cur].on);   /* (the cursor goes with its note) */
    s->ver++; s->cver++;
}

void mv_sed_length(mv_sed_t *s, int32_t d)
{
    uint32_t i;
    if (!mv_sed_nsel(s)) return;
    keep_undo(s, OP_LEN);
    for (i = 0; i < s->nn; i++)
        if (s->n[i].fl & MV_SED_SEL) {
            int32_t l = (int32_t)s->n[i].len + d * (int32_t)s->grid;
            if (l < (int32_t)MV_SED_MINLEN) l = (int32_t)MV_SED_MINLEN;
            if (l > (int32_t)s->L - 1) l = (int32_t)s->L - 1;
            s->n[i].len = (uint16_t)l;
        }
    normalize(s);
    s->ver++; s->cver++;
}

void mv_sed_delete(mv_sed_t *s)
{
    uint32_t i, k;
    if (!mv_sed_nsel(s)) return;
    keep_undo(s, OP_DEL);
    for (i = k = 0; i < s->nn; i++) if (!(s->n[i].fl & MV_SED_SEL)) s->n[k++] = s->n[i];
    s->nn = (uint16_t)k;
    s->lastop = OP_NONE;                        /* (each delete its own undo step) */
    cursor_at(s, s->pos, 0);
    s->ver++; s->cver++;
}

void mv_sed_slide(mv_sed_t *s)
{
    uint32_t i, j;
    if (!mv_sed_nsel(s)) return;
    keep_undo(s, OP_SLIDE);
    for (i = 0; i < s->nn; i++)
        if (s->n[i].fl & MV_SED_SEL) {          /* to the next start of a note that starts elsewhere, + 1 tick */
            uint32_t best = 0xFFFFFFFFu;
            for (j = 0; j < s->nn; j++) {
                uint32_t dt = (uint32_t)imod((int32_t)s->n[j].on - (int32_t)s->n[i].on, (int32_t)s->L);
                if (dt && dt < best) best = dt;
            }
            if (best != 0xFFFFFFFFu) s->n[i].len = (uint16_t)(best + 1u < s->L ? best + 1u : s->L - 1u);
        }
    s->lastop = OP_NONE;
    normalize(s);
    s->ver++; s->cver++;
}

void mv_sed_all(mv_sed_t *s)
{
    uint32_t i;
    for (i = 0; i < s->nn; i++) s->n[i].fl |= MV_SED_SEL;
    s->lastop = OP_NONE;
    s->ver++;
}

void mv_sed_undo(mv_sed_t *s)
{
    uint32_t i, nn = s->nn, pos = s->pos;
    if (!s->uhave) return;
    for (i = 0; i < (s->un > nn ? s->un : nn); i++) {   /* swapped: undo again is redo */
        mv_sed_note_t t = s->n[i];
        if (i < s->un) s->n[i] = s->u[i];
        if (i < nn) s->u[i] = t;
    }
    s->nn = s->un; s->un = (uint16_t)nn;
    s->pos = s->upos; s->upos = (uint16_t)pos;
    s->lastop = OP_UNDO;
    normalize(s);                               /* (the selection as it was then: the cursor from its flag) */
    if (s->cur < 0) cursor_at(s, s->pos, 0);
    s->ver++; s->cver++;
}

void mv_sed_key(mv_sed_t *s, uint32_t note, uint32_t vel, int on)
{
    uint32_t i;
    if (!on) {
        if (s->keys && !--s->keys) {            /* the last key up: one step on */
            cursor_at(s, (uint32_t)imod((int32_t)s->pos + (int32_t)s->grid, (int32_t)(s->L / s->grid * s->grid)), 0);
            s->lastop = OP_NONE;
            s->ver++;
        }
        return;
    }
    note &= 127u;
    if (!s->keys) {                             /* a new chord: one undo step for it; what was selected let go */
        keep_undo(s, OP_KEY);
        for (i = 0; i < s->nn; i++) s->n[i].fl = 0;
    }
    s->keys++;
    for (i = 0; i < s->nn; i++)                 /* (already there: taken anew) */
        if (s->n[i].note == note && s->n[i].on == s->pos) break;
    if (i == s->nn) {
        if (2u * (s->nn + 1u) + s->npt > MV_SEQ_NEV) { s->full = 1; return; }
        s->nn++;
    }
    s->full = 0;
    s->n[i].on = s->pos; s->n[i].len = s->grid; s->n[i].note = (uint8_t)note;
    s->n[i].vel = (uint8_t)(vel ? vel : 100u); s->n[i].fl = MV_SED_SEL; s->n[i].pad = 0;
    normalize(s);
    {   /* the cursor: the lowest note now in the step */
        int32_t k;
        for (k = 0; k < (int32_t)s->nn; k++) s->n[k].fl &= (uint8_t)~MV_SED_CUR;
        for (k = 0; k < (int32_t)s->nn; k++) if (sed_step(s, s->n[k].on) == s->pos && (s->n[k].fl & MV_SED_SEL)) break;
        s->cur = (int16_t)(k < (int32_t)s->nn ? k : -1);
        if (s->cur >= 0) s->n[s->cur].fl |= MV_SED_CUR;
    }
    s->ver++; s->cver++;
}
