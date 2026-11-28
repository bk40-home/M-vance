/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance clips: implementation (what a clip is, where it lives, SAVE and LOAD in mv_clip.h). Main loop only. */
#include "mv_clip.h"

static uint8_t clip_sec[MV_CLIP_SEC] MV_POOL;   /* one sector's image: boot, LOAD, the write (main loop only; in the
                                                   pool, zeroed at boot as .bss: Kris 28 Nov, RAM) */

/* a record's head into info (0: not a clip) */
static int clip_head(const uint8_t *r, mv_clip_info_t *d)
{
    uint32_t i, n = (uint32_t)r[6] | (uint32_t)r[7] << 8, bars;
    d->used = 0;
    if (r[0] != 'C' || n > MV_SEQ_NEV) return 0;
    if (r[1] == 1u && r[2] >= 1u && r[2] <= 4u) bars = 1u << (r[2] - 1u);   /* format 1: the 1 / 2 / 4 / 8 code */
    else if (r[1] == 2u && r[2] >= 1u && r[2] <= MV_SEQ_MAXBAR) bars = r[2];   /* format 2: bars */
    else return 0;
    d->used = 1; d->len = (uint8_t)bars; d->root = r[3]; d->quant = r[4]; d->n = (uint16_t)n;
    for (i = 0; i < MV_CLIP_NAME; i++) d->name[i] = (char)(r[8u + i] >= 32u && r[8u + i] <= 125u ? r[8u + i] : ' ');
    return 1;
}

/* sector s of the clips into clip_sec (a sector never written, or unreadable: all three empty) */
static void sec_read(uint32_t s)
{
    uint32_t i;
    if (slot_sec_load(MV_CLIP_SLOT, s, clip_sec, MV_CLIP_SEC) != 0)
        for (i = 0; i < MV_CLIP_SEC; i++) clip_sec[i] = 0;
}

void mv_clip_init(mv_clip_t *c)
{
    uint32_t s, j;
    c->pend = MV_CLIP_NONE; c->err = 0;
    for (s = 0; s < SLOT_SECT; s++) {
        sec_read(s);
        for (j = 0; j < MV_CLIP_PER; j++) (void)clip_head(clip_sec + j * MV_CLIP_REC, &c->dir[s * MV_CLIP_PER + j]);
    }
}

int mv_clip_save(mv_clip_t *c, const mv_engine_t *e, uint32_t part, uint32_t k, const char *name)
{
    const mv_seq_track_t *T = &e->seq.t[part & 1u];
    const volatile mv_seq_ev_t *src = T->ev;    /* (read through volatile: the ISR owns the events) */
    uint32_t v = e->seq.ver, n = T->n, len = mv_seq_len(e->seqb, part & 1u), i, m = 0;
    uint8_t *r = c->rec, *p;
    if (k >= MV_CLIP_N) return k < MV_CLIP_ALL ? MV_CLIP_RO : MV_CLIP_EMPTY;   /* (a factory clip: LOAD only) */
    if (c->pend != MV_CLIP_NONE && c->pend != k) return MV_CLIP_BUSY;   /* (the same clip again: replaced) */
    if (n > MV_SEQ_NEV) n = MV_SEQ_NEV;
    if (T->rom) {                               /* a factory clip playing from flash: decoded, if it fits */
        mv_seq_rd_t rd;
        uint32_t t, nn, vv;
        mv_seq_rd_start(&rd, T->rom, T->rom_bytes);
        for (p = r + MV_CLIP_HEAD; mv_seq_rd_next(&rd, &t, &nn, &vv); ) {
            if (t >= len) continue;
            if (m == MV_SEQ_NEV) return MV_CLIP_LONG;   /* (more than a RAM track holds) */
            p[0] = (uint8_t)t; p[1] = (uint8_t)(t >> 8); p[2] = (uint8_t)nn; p[3] = (uint8_t)vv;
            p += 4; m++;
        }
    } else
        for (i = 0, p = r + MV_CLIP_HEAD; i < n; i++) {   /* the events in the loop (none past a shortened LENGTH) */
            uint32_t t = src[i].tick;
            if (t >= len) continue;
            p[0] = (uint8_t)t; p[1] = (uint8_t)(t >> 8); p[2] = (uint8_t)(src[i].note & 127u); p[3] = src[i].vel;
            p += 4; m++;
        }
    if (e->seq.ver != v) return MV_CLIP_AGAIN;  /* written meanwhile (a key recorded): the next pass tries again */
    for (i = MV_CLIP_HEAD + 4u * m; i < MV_CLIP_REC; i++) r[i] = 0;
    r[0] = 'C'; r[1] = 2; r[2] = e->seqb[MV_SQ_LEN(part & 1u)]; r[3] = T->root; r[4] = e->seqb[MV_SQ_QUANT]; r[5] = 0;
    r[6] = (uint8_t)m; r[7] = (uint8_t)(m >> 8);
    for (i = 0; i < MV_CLIP_NAME; i++) r[8u + i] = (uint8_t)name[i];
    r[14] = 0; r[15] = 0;
    (void)clip_head(r, &c->dir[k]);             /* shown at once; written when silent (mv_clip_flush) */
    c->pend = (uint8_t)k;
    c->wgen++;                                  /* (rec is this SAVE's now: a page's staging there is void) */
    return MV_CLIP_OK;
}

/* a record r (its head read into d) into part's track: the RAM path of a LOAD (seq_load must be 0) */
static void rec_to_track(const uint8_t *r, const mv_clip_info_t *d, mv_engine_t *e, uint32_t part)
{
    const uint8_t *p;
    uint32_t i;
    for (i = 0, p = r + MV_CLIP_HEAD; i < d->n; i++, p += 4) {
        e->seq_lbuf[i].tick = (uint16_t)(p[0] | p[1] << 8);
        e->seq_lbuf[i].note = (uint8_t)(p[2] & 127u);
        e->seq_lbuf[i].vel = p[3];
    }
    e->seq_ln = d->n; e->seq_lrom = 0;          /* (from RAM: seq_lbuf) */
    e->seq_lroot = d->root;
    e->seqb[MV_SQ_LEN(part & 1u)] = d->len;     /* its LENGTH (a setting: the caller keeps it) */
    e->seq_load = (uint8_t)((part & 1u) + 1u);  /* last: the ISR takes it at its next block */
}

int mv_clip_load(mv_clip_t *c, mv_engine_t *e, uint32_t k, uint32_t part)
{
    const uint8_t *r;
    mv_clip_info_t d;
    const mv_fclip_t *f = mv_clip_factory(k);
    if (e->seq_load) return MV_CLIP_AGAIN;      /* the ISR has not taken the last one yet */
    if (f) {                                    /* a factory clip: the track plays it from flash (no copy) */
        if (!f->n || !f->bytes) return MV_CLIP_EMPTY;
        e->seq_lrom = f->ev; e->seq_lbytes = f->bytes; e->seq_ln = f->n;
        e->seq_lroot = f->root;
        e->seqb[MV_SQ_LEN(part & 1u)] = f->bars >= 1u && f->bars <= MV_SEQ_MAXBAR ? f->bars : 8u;
        e->seq_load = (uint8_t)((part & 1u) + 1u);
        return MV_CLIP_OK;
    }
    if (k >= MV_CLIP_N || !c->dir[k].used) return MV_CLIP_EMPTY;
    if (c->pend == k) r = c->rec;               /* (a SAVE not yet written: from RAM) */
    else { sec_read(k / MV_CLIP_PER); r = clip_sec + (k % MV_CLIP_PER) * MV_CLIP_REC; }
    if (!clip_head(r, &d)) return MV_CLIP_EMPTY;
    rec_to_track(r, &d, e, part);
    return MV_CLIP_OK;
}

const uint8_t *mv_clip_rec(mv_clip_t *c, uint32_t k)
{
    if (k >= MV_CLIP_N) return 0;
    if (c->pend == k) return c->rec;            /* (a SAVE not yet written: what flash will have) */
    sec_read(k / MV_CLIP_PER);
    return clip_sec + (k % MV_CLIP_PER) * MV_CLIP_REC;
}

int mv_clip_put(mv_clip_t *c, uint32_t k)
{
    if (k >= MV_CLIP_N) return k < MV_CLIP_ALL ? MV_CLIP_RO : MV_CLIP_EMPTY;
    if (c->pend != MV_CLIP_NONE) return MV_CLIP_BUSY;   /* (rec is that SAVE's: the page never staged over it) */
    if (!clip_head(c->rec, &c->dir[k])) { mv_clip_init(c); return MV_CLIP_EMPTY; }   /* (the directory mended) */
    c->pend = (uint8_t)k;                       /* shown at once; written when silent (mv_clip_flush) */
    return MV_CLIP_OK;
}

int mv_clip_play(mv_clip_t *c, mv_engine_t *e, uint32_t part)
{
    mv_clip_info_t d;
    if (e->seq_load) return MV_CLIP_AGAIN;
    if (!clip_head(c->rec, &d)) return MV_CLIP_EMPTY;
    rec_to_track(c->rec, &d, e, part);
    return MV_CLIP_OK;
}

int mv_clip_flush(mv_clip_t *c)
{
    uint32_t k = c->pend, s, i;
    uint8_t *dst;
    int rc;
    if (k == MV_CLIP_NONE) return 0;
    s = k / MV_CLIP_PER;
    sec_read(s);                                /* its two neighbours as they are */
    dst = clip_sec + (k % MV_CLIP_PER) * MV_CLIP_REC;
    for (i = 0; i < MV_CLIP_REC; i++) dst[i] = c->rec[i];
    rc = slot_sec_save(MV_CLIP_SLOT, s, clip_sec, MV_CLIP_SEC);   /* one erase (~50 ms): only when silent */
    c->pend = MV_CLIP_NONE;
    if (rc) mv_clip_init(c);                    /* (the directory as flash really has it) */
    c->err = rc != 0;                           /* (after the reread: mv_clip_init clears it) */
    return rc;
}
