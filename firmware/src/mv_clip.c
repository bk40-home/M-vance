/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance clips: implementation (what a clip is, where it lives, SAVE and LOAD in mv_clip.h). Main loop only. */
#include "mv_clip.h"

static uint8_t clip_sec[MV_CLIP_SECB] MV_POOL;  /* one sector's image: boot, LOAD, the writes (main loop only; in the
                                                   pool, zeroed at boot as .bss: Kris 28 Nov, RAM) */
static const uint8_t CLIP_ZERO[MV_CLIP_HEAD];   /* a clip never written: all 0 (not 'C': empty) */
#define AT_OLD 0x40u                            /* at[k]: in an old-format slot-1 sector (| its number) */

static uint32_t clip_rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t clip_rd32(const uint8_t *p) { return clip_rd16(p) | clip_rd16(p + 2) << 16; }
static uint32_t rec_bytes(const uint8_t *r) { return MV_CLIP_HEAD + 4u * clip_rd16(r + 6); }   /* (head checked first) */
static uint32_t sec_slot(uint32_t s) { return s < SLOT_SECT ? MV_CLIP_SLOT : MV_CLIP_SLOT2; }

/* a record's head into info (0: not a clip) */
static int clip_head(const uint8_t *r, mv_clip_info_t *d)
{
    uint32_t i, n = clip_rd16(r + 6), bars;
    d->used = 0;
    if (r[0] != 'C' || n > MV_SEQ_NEV) return 0;
    if (r[1] == 1u && r[2] >= 1u && r[2] <= 4u) bars = 1u << (r[2] - 1u);   /* format 1: the 1 / 2 / 4 / 8 code */
    else if (r[1] == 2u && r[2] >= 1u && r[2] <= MV_SEQ_MAXBAR) bars = r[2];   /* format 2: bars */
    else return 0;
    d->used = 1; d->len = (uint8_t)bars; d->root = r[3]; d->quant = r[4]; d->n = (uint16_t)n;
    for (i = 0; i < MV_CLIP_NAME; i++) d->name[i] = (char)(r[8u + i] >= 32u && r[8u + i] <= 125u ? r[8u + i] : ' ');
    return 1;
}

static void sec_empty(void)                     /* clip_sec: a packed sector with nothing in it */
{
    uint32_t i;
    for (i = 0; i < MV_CLIP_SECB; i++) clip_sec[i] = 0;
    clip_sec[0] = 'S'; clip_sec[1] = 3; clip_sec[6] = MV_CLIP_SHEAD;
}

/* sector s (0..7) into clip_sec as flash has it: 1 a packed sector, 2 one from before 16 Dec (slot 1 only), 0 never
 * written or unreadable (clip_sec: an empty packed sector) */
static int sec_read(uint32_t s)
{
    if (slot_sec_load(sec_slot(s), s % SLOT_SECT, clip_sec, MV_CLIP_SECB) == 0 && clip_sec[0] == 'S' &&
        clip_sec[1] == 3u && clip_rd16(clip_sec + 6) >= MV_CLIP_SHEAD && clip_rd16(clip_sec + 6) <= MV_CLIP_SECB)
        return 1;
    if (s < SLOT_SECT && slot_sec_load(MV_CLIP_SLOT, s, clip_sec, MV_CLIP_OLDSEC) == 0) return 2;
    sec_empty();
    return 0;
}

/* the packed image in clip_sec (sector s): each clip k there that is still its own (keep: at[k] == s; else every
 * one found), its place noted. 'Its own' is the newest generation's when k is in two sectors */
static void sec_scan(mv_clip_t *c, uint32_t s, int keep_only, uint32_t *g)
{
    uint32_t o, u = clip_rd16(clip_sec + 6), k, L;
    mv_clip_info_t d;
    for (o = MV_CLIP_SHEAD; o + MV_CLIP_PFX + MV_CLIP_HEAD <= u; o += L) {
        const uint8_t *r = clip_sec + o + MV_CLIP_PFX;
        k = clip_sec[o];
        if (k >= MV_CLIP_N || !clip_head(r, &d)) break;   /* (damaged from here: the rest unread) */
        L = MV_CLIP_PFX + rec_bytes(r);
        if (o + L > u) break;
        if (keep_only ? c->at[k] != s : !(c->at[k] == MV_CLIP_NONE || (c->at[k] & AT_OLD) || c->gen[s] > g[k])) continue;
        c->dir[k] = d; c->at[k] = (uint8_t)s; c->off[k] = (uint16_t)(o + MV_CLIP_PFX); c->sz[k] = (uint16_t)L;
        if (g) g[k] = c->gen[s];
    }
}

void mv_clip_init(mv_clip_t *c)
{
    uint32_t s, k, j, g[MV_CLIP_N];
    mv_clip_info_t d;
    c->pend = MV_CLIP_NONE; c->err = 0; c->old = 0; c->gmax = 0;
    for (k = 0; k < MV_CLIP_N; k++) { c->dir[k].used = 0; c->at[k] = MV_CLIP_NONE; c->off[k] = 0; c->sz[k] = 0; g[k] = 0; }
    for (s = 0; s < MV_CLIP_NSEC; s++) {
        int f = sec_read(s);
        c->used[s] = 0; c->gen[s] = 0;
        if (f == 2) {                           /* before 16 Dec: 3 fixed records (listed, unless packed already) */
            c->old |= (uint8_t)(1u << s);
            for (j = 0; j < MV_CLIP_OLDPER; j++) {
                k = s * MV_CLIP_OLDPER + j;
                if (c->at[k] == MV_CLIP_NONE && clip_head(clip_sec + j * MV_CLIP_OLDREC, &d)) {
                    c->dir[k] = d; c->at[k] = (uint8_t)(AT_OLD | s); c->off[k] = (uint16_t)(j * MV_CLIP_OLDREC);
                }
            }
            continue;
        }
        if (f != 1) continue;
        c->gen[s] = clip_rd32(clip_sec + 2); c->used[s] = (uint16_t)clip_rd16(clip_sec + 6);
        if (c->gen[s] > c->gmax) c->gmax = c->gen[s];
        sec_scan(c, s, 0, g);
    }
}

/* where clip k's record of L bytes (its k, 0 included) goes: its own sector if it still fits there, else the first
 * other with room (never an old-format one); MV_CLIP_NONE: nowhere */
static uint32_t place(const mv_clip_t *c, uint32_t k, uint32_t L)
{
    uint32_t a = c->at[k], s;
    if (a < MV_CLIP_NSEC && c->used[a] - c->sz[k] + L <= MV_CLIP_SECB) return a;
    for (s = 0; s < MV_CLIP_NSEC; s++)
        if (s != a && !(c->old >> s & 1u) && (c->used[s] ? c->used[s] : MV_CLIP_SHEAD) + L <= MV_CLIP_SECB) return s;
    return MV_CLIP_NONE;
}

/* sector s rewritten: the clips it holds that are still their own, less drop, plus add (k addk, record ar; addk
 * MV_CLIP_NONE: none) at the end, with a new generation. 0 written (the places noted), else the write failed */
static int sec_write(mv_clip_t *c, uint32_t s, uint32_t drop, uint32_t addk, const uint8_t *ar)
{
    uint32_t o, w = MV_CLIP_SHEAD, u, k, L, i;
    int f = sec_read(s);
    if (f == 2 || (f == 0 && c->used[s])) return -1;   /* (old format, or unreadable though it holds clips: never
                                                   rewritten from nothing) */
    u = clip_rd16(clip_sec + 6);
    for (o = MV_CLIP_SHEAD; o + MV_CLIP_PFX + MV_CLIP_HEAD <= u; o += L) {   /* the kept ones moved down, in order */
        mv_clip_info_t d;
        k = clip_sec[o];
        if (k >= MV_CLIP_N || !clip_head(clip_sec + o + MV_CLIP_PFX, &d)) break;
        L = MV_CLIP_PFX + rec_bytes(clip_sec + o + MV_CLIP_PFX);
        if (o + L > u) break;
        if (k == drop || c->at[k] != s) continue;   /* (dropped, moved, or a stale copy) */
        for (i = 0; i < L; i++) clip_sec[w + i] = clip_sec[o + i];   /* (w <= o: a copy down is safe) */
        w += L;
    }
    if (addk != MV_CLIP_NONE) {
        L = rec_bytes(ar);
        if (w + MV_CLIP_PFX + L > MV_CLIP_SECB) return -1;   /* (place() said it fits: never) */
        clip_sec[w] = (uint8_t)addk; clip_sec[w + 1u] = 0;
        for (i = 0; i < L; i++) clip_sec[w + MV_CLIP_PFX + i] = ar[i];
        w += MV_CLIP_PFX + L;
    }
    for (i = w; i < MV_CLIP_SECB; i++) clip_sec[i] = 0;
    c->gmax++;
    clip_sec[0] = 'S'; clip_sec[1] = 3;
    clip_sec[2] = (uint8_t)c->gmax; clip_sec[3] = (uint8_t)(c->gmax >> 8);
    clip_sec[4] = (uint8_t)(c->gmax >> 16); clip_sec[5] = (uint8_t)(c->gmax >> 24);
    clip_sec[6] = (uint8_t)w; clip_sec[7] = (uint8_t)(w >> 8);
    if (slot_sec_save(sec_slot(s), s % SLOT_SECT, clip_sec, MV_CLIP_SECB) != 0) return -1;   /* one erase (~50 ms) */
    c->used[s] = (uint16_t)w; c->gen[s] = c->gmax;
    if (addk != MV_CLIP_NONE) c->at[addk] = (uint8_t)s;   /* (so the scan keeps it) */
    sec_scan(c, s, 1, 0);                       /* the places as written */
    return 0;
}

uint32_t mv_clip_free_pct(const mv_clip_t *c)
{
    uint32_t s, fr = 0;
    for (s = 0; s < MV_CLIP_NSEC; s++)
        if (!(c->old >> s & 1u)) fr += MV_CLIP_SECB - (c->used[s] ? c->used[s] : MV_CLIP_SHEAD);
    return fr * 100u / (MV_CLIP_NSEC * MV_CLIP_CAP);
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
    c->wgen++;                                  /* (rec is being written: a page's staging there is void) */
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
    if (place(c, k, MV_CLIP_PFX + MV_CLIP_HEAD + 4u * m) == MV_CLIP_NONE) return MV_CLIP_FULL;
    for (i = MV_CLIP_HEAD + 4u * m; i < MV_CLIP_REC; i++) r[i] = 0;
    r[0] = 'C'; r[1] = 2; r[2] = e->seqb[MV_SQ_LEN(part & 1u)]; r[3] = T->root; r[4] = e->seqb[MV_SQ_QUANT]; r[5] = 0;
    r[6] = (uint8_t)m; r[7] = (uint8_t)(m >> 8);
    for (i = 0; i < MV_CLIP_NAME; i++) r[8u + i] = (uint8_t)name[i];
    r[14] = 0; r[15] = 0;
    (void)clip_head(r, &c->dir[k]);             /* shown at once; written when silent (mv_clip_flush) */
    c->pend = (uint8_t)k;
    return MV_CLIP_OK;
}

/* a record r (its head read into d) into part's track: the RAM path of a LOAD (seq_load must be 0); kind MV_SEQL_* */
static void rec_to_track(const uint8_t *r, const mv_clip_info_t *d, mv_engine_t *e, uint32_t part, uint32_t kind)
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
    if (e->seq_lwrap) e->seq_llen = d->len;     /* its LENGTH (a setting: the caller keeps it); at the loop start, */
    else e->seqb[MV_SQ_LEN(part & 1u)] = d->len;   /* with the clip, when it waits for it (seq_lwrap) */
    e->seq_lkind = (uint8_t)kind;
    e->seq_load = (uint8_t)((part & 1u) + 1u);  /* last: the ISR takes it at its next block */
}

/* user clip k's record as flash has it (in clip_sec), else 0 */
static const uint8_t *flash_rec(mv_clip_t *c, uint32_t k)
{
    uint32_t a = c->at[k];
    if (a == MV_CLIP_NONE) return 0;
    if (sec_read(a & ~AT_OLD) != ((a & AT_OLD) ? 2 : 1)) return 0;
    return clip_sec + c->off[k];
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
        {
            const uint8_t bars = (uint8_t)(f->bars >= 1u && f->bars <= MV_SEQ_MAXBAR ? f->bars : 8u);
            if (e->seq_lwrap) e->seq_llen = bars; else e->seqb[MV_SQ_LEN(part & 1u)] = bars;   /* (as rec_to_track) */
        }
        e->seq_lkind = MV_SEQL_CLIP;
        e->seq_load = (uint8_t)((part & 1u) + 1u);
        return MV_CLIP_OK;
    }
    if (k >= MV_CLIP_N || !c->dir[k].used) return MV_CLIP_EMPTY;
    r = c->pend == k ? c->rec : flash_rec(c, k);   /* (a SAVE not yet written: from RAM) */
    if (!r || !clip_head(r, &d)) return MV_CLIP_EMPTY;
    rec_to_track(r, &d, e, part, MV_SEQL_CLIP);
    return MV_CLIP_OK;
}

const uint8_t *mv_clip_rec(mv_clip_t *c, uint32_t k)
{
    const uint8_t *r;
    if (k >= MV_CLIP_N) return 0;
    if (c->pend == k) return c->rec;            /* (a SAVE not yet written: what flash will have) */
    r = flash_rec(c, k);
    return r ? r : CLIP_ZERO;
}

int mv_clip_put(mv_clip_t *c, uint32_t k)
{
    mv_clip_info_t d;
    if (k >= MV_CLIP_N) return k < MV_CLIP_ALL ? MV_CLIP_RO : MV_CLIP_EMPTY;
    if (c->pend != MV_CLIP_NONE) return MV_CLIP_BUSY;   /* (rec is that SAVE's: the page never staged over it) */
    if (!clip_head(c->rec, &d)) return MV_CLIP_EMPTY;
    if (place(c, k, MV_CLIP_PFX + rec_bytes(c->rec)) == MV_CLIP_NONE) return MV_CLIP_FULL;
    c->dir[k] = d;
    c->pend = (uint8_t)k;                       /* shown at once; written when silent (mv_clip_flush) */
    return MV_CLIP_OK;
}

int mv_clip_play(mv_clip_t *c, mv_engine_t *e, uint32_t part)
{
    mv_clip_info_t d;
    if (e->seq_load) return MV_CLIP_AGAIN;
    if (!clip_head(c->rec, &d)) return MV_CLIP_EMPTY;
    rec_to_track(c->rec, &d, e, part, MV_SEQL_PAGE);
    return MV_CLIP_OK;
}

int mv_clip_flush(mv_clip_t *c)
{
    uint32_t k = c->pend, a, t;
    int rc;
    if (k == MV_CLIP_NONE) return 0;
    a = c->at[k];
    t = place(c, k, MV_CLIP_PFX + rec_bytes(c->rec));
    if (t == MV_CLIP_NONE) rc = -1;             /* (checked at SAVE: never) */
    else {
        rc = sec_write(c, t, k, k, c->rec);     /* the new record in (its own sector: the old one out with it) */
        if (!rc && a < MV_CLIP_NSEC && a != t) rc = sec_write(c, a, k, MV_CLIP_NONE, 0);   /* moved: out of the old */
    }
    c->pend = MV_CLIP_NONE;
    if (rc) mv_clip_init(c);                    /* (the directory as flash really has it) */
    c->err = rc != 0;                           /* (after the reread: mv_clip_init clears it) */
    return rc;
}

int mv_clip_migrate(mv_clip_t *c)
{
    uint32_t s, j, k, i, left;
    int rc;
    for (s = 0; s < SLOT_SECT; s++) {
        if (!(c->old >> s & 1u)) continue;
        for (j = 0; j < MV_CLIP_OLDPER; j++) {  /* each of its clips (not one packed already) through rec, as a SAVE */
            k = s * MV_CLIP_OLDPER + j;
            if (c->at[k] != (AT_OLD | s) || sec_read(s) != 2) continue;
            for (i = 0; i < MV_CLIP_OLDREC; i++) c->rec[i] = clip_sec[j * MV_CLIP_OLDREC + i];
            c->wgen++;
            c->pend = (uint8_t)k;
            if ((rc = mv_clip_flush(c)) != 0) return rc;
        }
        for (j = 0, left = 0; j < MV_CLIP_OLDPER; j++) left += c->at[s * MV_CLIP_OLDPER + j] == (AT_OLD | s);
        if (left) { c->err = 1; return -1; }    /* (a clip of it not moved: the sector is kept as it is) */
        sec_empty();                            /* all moved: the old sector becomes an empty packed one */
        c->gmax++;
        clip_sec[2] = (uint8_t)c->gmax; clip_sec[3] = (uint8_t)(c->gmax >> 8);
        clip_sec[4] = (uint8_t)(c->gmax >> 16); clip_sec[5] = (uint8_t)(c->gmax >> 24);
        if (slot_sec_save(MV_CLIP_SLOT, s, clip_sec, MV_CLIP_SECB) != 0) { mv_clip_init(c); c->err = 1; return -1; }
        c->old &= (uint8_t)~(1u << s); c->used[s] = MV_CLIP_SHEAD; c->gen[s] = c->gmax;
    }
    return 0;
}
