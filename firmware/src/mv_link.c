/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0 sequence links: implementation (what they are, where they live, the plans in mv_link.h). Main loop only. */
#include "mv_link.h"
#include "mv_flinks.h"                          /* the factory links (generated: tools/patterns/gen_links.py) */

#define LINK_HEAD 4u

uint32_t mv_link_id(uint32_t k)
{
    if (k < MV_CLIP_N) return MV_LINK_USER0 + k;
    k -= MV_CLIP_N;
    if ((int32_t)k < (int32_t)MV_PCLIP_N) return MV_LINK_PAT0 + k;
    k -= MV_PCLIP_N;
    return (int32_t)k < (int32_t)MV_FCLIP_N && k < 128u - MV_LINK_FAC0 ? MV_LINK_FAC0 + k : 0u;
}

int32_t mv_link_clip(uint32_t id)
{
    if (id >= MV_LINK_FAC0 && id < 128u)
        return (int32_t)(id - MV_LINK_FAC0) < (int32_t)MV_FCLIP_N ? (int32_t)(MV_CLIP_N + MV_PCLIP_N + id - MV_LINK_FAC0) : -1;
    if (id >= MV_LINK_PAT0 && id < MV_LINK_FAC0)
        return (int32_t)(id - MV_LINK_PAT0) < (int32_t)MV_PCLIP_N ? (int32_t)(MV_CLIP_N + id - MV_LINK_PAT0) : -1;
    if (id >= MV_LINK_USER0 && id < MV_LINK_PAT0)
        return id - MV_LINK_USER0 < MV_CLIP_N ? (int32_t)(id - MV_LINK_USER0) : -1;
    return -1;
}

void mv_link_factory(mv_links_t *L, uint32_t p)
{
    uint32_t i;
    if (p >= MV_LINK_MAXP) return;
    L->l[p].up = L->l[p].lo = 0; L->l[p].tg = MV_LT_OWN;
    for (i = 0; i < MV_FLINK_N; i++)
        if (MV_FLINKS[i].prog == p) { L->l[p].up = MV_FLINKS[i].up; L->l[p].lo = MV_FLINKS[i].lo; L->l[p].tg = MV_FLINKS[i].tg; }
    L->dirty = 1;
}

void mv_link_init(mv_links_t *L, uint32_t nprog)
{
    uint8_t b[LINK_HEAD + 3u * MV_LINK_MAXP];
    uint32_t p, ok;
    if (nprog > MV_LINK_MAXP) nprog = MV_LINK_MAXP;
    ok = slot_load(MV_LINK_SLOT, b, LINK_HEAD + 3u * nprog) == 0 && b[0] == 'L' && b[1] == 1u && b[2] == nprog;
    for (p = 0; ok && p < nprog; p++)
        ok = b[LINK_HEAD + 3u * p] < 128u && b[LINK_HEAD + 3u * p + 1u] < 128u && b[LINK_HEAD + 3u * p + 2u] < MV_LT_N;
    for (p = 0; p < MV_LINK_MAXP; p++) {
        if (ok && p < nprog) {
            L->l[p].up = b[LINK_HEAD + 3u * p]; L->l[p].lo = b[LINK_HEAD + 3u * p + 1u]; L->l[p].tg = b[LINK_HEAD + 3u * p + 2u];
        } else mv_link_factory(L, p);
    }
    L->dirty = 0; L->err = 0;
}

int mv_link_flush(mv_links_t *L, uint32_t nprog)
{
    uint8_t b[LINK_HEAD + 3u * MV_LINK_MAXP];
    uint32_t p;
    int rc;
    if (!L->dirty) return 0;
    if (nprog > MV_LINK_MAXP) nprog = MV_LINK_MAXP;
    b[0] = 'L'; b[1] = 1; b[2] = (uint8_t)nprog; b[3] = 0;
    for (p = 0; p < nprog; p++) {
        b[LINK_HEAD + 3u * p] = L->l[p].up; b[LINK_HEAD + 3u * p + 1u] = L->l[p].lo; b[LINK_HEAD + 3u * p + 2u] = L->l[p].tg;
    }
    rc = slot_save(MV_LINK_SLOT, b, LINK_HEAD + 3u * nprog);   /* (one erase: the slot's first sector) */
    L->dirty = 0;
    L->err = rc != 0;
    return rc;
}

void mv_link_swap(mv_links_t *L, uint32_t a, uint32_t b)
{
    mv_link_t t;
    if (a >= MV_LINK_MAXP || b >= MV_LINK_MAXP || a == b) return;
    t = L->l[a]; L->l[a] = L->l[b]; L->l[b] = t;
    L->dirty = 1;
}

void mv_link_plan(const mv_link_t *k, const mv_link_trk_t t[2], mv_link_plan_t *pl)
{
    uint32_t part;
    pl->both = (uint8_t)(k->tg == MV_LT_UPBOTH ? 1u << MV_PART_UP : k->tg == MV_LT_LOBOTH ? 1u << MV_PART_LO : 0u);
    for (part = 0; part < 2u; part++) {
        const uint32_t id = part == MV_PART_UP ? k->up : k->lo;
        const int other = (k->tg == MV_LT_UPBOTH && part == MV_PART_LO) || (k->tg == MV_LT_LOBOTH && part == MV_PART_UP);
        const int busy = t[part].dirty && !t[part].empty;   /* (unsaved work: kept until SAVEd or CLEARed, Kris 17 Dec) */
        pl->id[part] = 0;
        if (other) pl->act[part] = (uint8_t)(t[part].empty ? MV_LA_LEAVE : busy ? MV_LA_KEEP : MV_LA_CLEAR);
        else if (busy) pl->act[part] = MV_LA_KEEP;
        else if (!id || mv_link_clip(id) < 0)   /* no link: no pattern (Kris 17 Dec: what plays goes) */
            pl->act[part] = (uint8_t)(t[part].empty ? MV_LA_LEAVE : MV_LA_CLEAR);
        else { pl->act[part] = MV_LA_LOAD; pl->id[part] = (uint8_t)id; }
    }
}

void mv_link_save_plan(const mv_link_t *old, const mv_link_trk_t t[2], uint32_t both, uint32_t used, mv_link_save_t *sv)
{
    uint32_t part;
    sv->link.tg = (uint8_t)(both >> MV_PART_UP & 1u ? MV_LT_UPBOTH : both >> MV_PART_LO & 1u ? MV_LT_LOBOTH : MV_LT_OWN);
    sv->link.up = old->up; sv->link.lo = old->lo;
    sv->clip[0] = sv->clip[1] = MV_CLIP_NONE;
    for (part = 0; part < 2u; part++) {
        const mv_link_trk_t *T = &t[part];
        uint8_t *id = part == MV_PART_UP ? &sv->link.up : &sv->link.lo;
        const int other = (sv->link.tg == MV_LT_UPBOTH && part == MV_PART_LO) || (sv->link.tg == MV_LT_LOBOTH && part == MV_PART_UP);
        if (other || T->empty) { sv->act[part] = MV_LS_NONE; *id = 0; continue; }
        if (!T->dirty && T->romid) { sv->act[part] = MV_LS_KEEP; *id = T->romid; continue; }
        if (!T->dirty && T->src < MV_CLIP_N) { sv->act[part] = MV_LS_KEEP; *id = (uint8_t)(MV_LINK_USER0 + T->src); continue; }
        {   /* changed (or from nowhere): back into its own user clip, else the first free one */
            uint32_t k = T->src < MV_CLIP_N && T->src != sv->clip[part ^ 1u] ? T->src : MV_CLIP_NONE;   /* (two tracks from
                                                   one clip, both changed: the second to a free one) */
            if (k == MV_CLIP_NONE)
                for (k = 0; k < MV_CLIP_N && (used >> k & 1u); k++) {}
            if (k >= MV_CLIP_N) { sv->act[part] = MV_LS_FULL; continue; }   /* (the link as it was) */
            used |= 1u << k;
            sv->act[part] = MV_LS_SAVE; sv->clip[part] = (uint8_t)k; *id = (uint8_t)(MV_LINK_USER0 + k);
        }
    }
}
