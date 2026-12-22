/* SPDX-License-Identifier: GPL-3.0-only */
/* Sequence links (firmware/src/mv_link.c, Kris 16 Dec 2026: step 3 of claude/jt80x0-seq-update-combined-plan-2026-12-16.md):
 * the ids, the table in and out of flash (never written: the factory links), FACTORY / SWAP, a program change's plan
 * (no link: cleared; a link: loaded; unsaved work kept until saved or cleared; TARGET BOTH) and a program SAVE's (4b).
 *   cc -std=c99 -O2 -Wall -Ifirmware/src -Ifirmware/hal -Ifirmware/gen tests/mv_link_test.c -o mv_link_test */
#include <stdio.h>
#include <string.h>
#include "store.h"

static uint8_t fslot[SECTOR_MAX];
static uint32_t flen, writes;
static int slot_load(uint32_t i, void *p, uint32_t n) { if (i != 2u || flen != n) return -1; memcpy(p, fslot, n); return 0; }
static int slot_save(uint32_t i, const void *p, uint32_t n) { if (i != 2u) return -1; memcpy(fslot, p, n); flen = n; writes++; return 0; }
static int slot_sec_load(uint32_t i, uint32_t k, void *p, uint32_t n) { (void)i; (void)k; (void)p; (void)n; return -1; }
static int slot_sec_save(uint32_t i, uint32_t k, const void *p, uint32_t n) { (void)i; (void)k; (void)p; (void)n; return -1; }
#include "mv_seq.c"
#include "mv_clip.c"
#include "mv_link.c"
/* The first factory link (tools/patterns/links.txt): its program, so the checks follow the table when the bank moves
   (22 Dec 2026: Bass 01 went from program 57 to 60). It must be a P1 link. */
#define FP (MV_FLINKS[0].prog)

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                                                  printf(__VA_ARGS__); printf("\n"); } } while (0)
static mv_links_t L;

static mv_link_trk_t trk(int empty, int dirty, uint32_t src, uint32_t romid)
{
    mv_link_trk_t t;
    t.empty = (uint8_t)empty; t.dirty = (uint8_t)dirty; t.src = (uint8_t)src; t.romid = (uint8_t)romid;
    return t;
}

int main(void)
{
    mv_link_t k;
    mv_link_trk_t t[2];
    mv_link_plan_t pl;
    mv_link_save_t sv;
    /* 1. ids */
    CHECK(mv_link_id(0) == 1u && mv_link_id(MV_CLIP_N - 1u) == MV_CLIP_N, "user clips 1..16: ids 1..16");
    CHECK(mv_link_id(MV_CLIP_N) == 32u && mv_link_clip(32) == (int32_t)MV_CLIP_N, "P1: id 32, and back");
    CHECK(mv_link_clip(0) < 0 && mv_link_clip(MV_CLIP_N + 1u) < 0 && mv_link_clip(64) == (MV_FCLIP_N ? (int32_t)(MV_CLIP_N + MV_PCLIP_N) : -1),
          "none, past the user clips, F1 (only with factory clips)");
    if (MV_PCLIP_N < 32u) CHECK(mv_link_clip(32u + MV_PCLIP_N) < 0, "past the last P: none");
    else CHECK(mv_link_clip(63) == (int32_t)(MV_CLIP_N + 31u) && mv_link_id(MV_CLIP_N + 31u) == 63u,
               "the P range full (Kris 21 Dec): P32 is id 63, and back");
    /* 2. never written: the factory links; then out and back */
    mv_link_init(&L, 64);
    CHECK(L.l[FP].up == 32u && L.l[FP].lo == 0u && L.l[0].up == 0u && !L.dirty, "factory: the first factory link's program has P1, program 1 none");
    L.l[3].up = 2; L.l[3].lo = 33; L.l[3].tg = MV_LT_UPBOTH; L.dirty = 1;
    CHECK(mv_link_flush(&L, 64) == 0 && writes == 1u && flen == 4u + 3u * 64u, "written: %u bytes", flen);
    memset(&L, 0, sizeof L);
    mv_link_init(&L, 64);
    CHECK(L.l[3].up == 2u && L.l[3].lo == 33u && L.l[3].tg == MV_LT_UPBOTH && L.l[FP].up == 32u, "read back");
    mv_link_swap(&L, 3, FP);
    CHECK(L.l[FP].up == 2u && L.l[3].up == 32u && L.dirty, "SWAP: the links go with their programs");
    mv_link_factory(&L, FP);
    CHECK(L.l[FP].up == 32u && L.l[FP].tg == MV_LT_OWN, "FACTORY: the first factory link's program back to P1");
    fslot[1] = 9; mv_link_init(&L, 64);
    CHECK(L.l[3].up == 0u && L.l[FP].up == 32u, "a damaged table: the factory links");

    /* 3. a program change */
    k.up = 32; k.lo = 2; k.tg = MV_LT_OWN;
    t[0] = trk(0, 0, MV_SEQ_NOSRC, 0); t[1] = trk(1, 0, MV_SEQ_NOSRC, 0);
    mv_link_plan(&k, t, &pl);
    CHECK(pl.act[0] == MV_LA_LOAD && pl.id[0] == 32u && pl.act[1] == MV_LA_LOAD && pl.id[1] == 2u && !pl.both, "both loaded");
    k.lo = 0;
    mv_link_plan(&k, t, &pl);
    CHECK(pl.act[1] == MV_LA_LEAVE, "no link, an empty track: left");
    t[1] = trk(0, 0, 1, 0);
    mv_link_plan(&k, t, &pl);
    CHECK(pl.act[1] == MV_LA_CLEAR, "no link, a saved track playing: cleared (Kris 17 Dec)");
    t[1] = trk(0, 1, MV_SEQ_NOSRC, 0);
    mv_link_plan(&k, t, &pl);
    CHECK(pl.act[1] == MV_LA_KEEP, "no link, unsaved work: kept");
    t[1] = trk(1, 0, MV_SEQ_NOSRC, 0);
    k.lo = 20;                                  /* (user clip 20: none in this build) */
    mv_link_plan(&k, t, &pl);
    CHECK(pl.act[1] == MV_LA_LEAVE, "a clip this build hasn't, an empty track: left");
    t[0] = trk(0, 1, MV_SEQ_NOSRC, 0);
    mv_link_plan(&k, t, &pl);
    CHECK(pl.act[0] == MV_LA_KEEP, "unsaved work kept");
    mv_link_plan(&k, t, &pl);
    CHECK(pl.act[0] == MV_LA_KEEP, "unsaved work kept again (until SAVEd or CLEARed: Kris 17 Dec)");
    t[0] = trk(1, 1, MV_SEQ_NOSRC, 0);
    mv_link_plan(&k, t, &pl);
    CHECK(pl.act[0] == MV_LA_LOAD, "B: an empty (CLEARed) track loads at once");
    k.up = 33; k.lo = 2; k.tg = MV_LT_UPBOTH;
    t[0] = trk(0, 0, 0, 0); t[1] = trk(0, 0, 1, 0);
    mv_link_plan(&k, t, &pl);
    CHECK(pl.act[0] == MV_LA_LOAD && pl.act[1] == MV_LA_CLEAR && pl.both == 1u << MV_PART_UP, "UP>BOTH: LOWER cleared, UPPER to both");

    /* 4. a program SAVE */
    k.up = 32; k.lo = 2; k.tg = MV_LT_OWN;
    t[0] = trk(0, 0, MV_SEQ_NOSRC, 32); t[1] = trk(0, 0, 1, 0);
    mv_link_save_plan(&k, t, 0, 0x3u, &sv);
    CHECK(sv.act[0] == MV_LS_KEEP && sv.link.up == 32u && sv.act[1] == MV_LS_KEEP && sv.link.lo == 2u, "unchanged: links kept");
    t[1] = trk(0, 1, 1, 0);
    mv_link_save_plan(&k, t, 0, 0x3u, &sv);
    CHECK(sv.act[1] == MV_LS_SAVE && sv.clip[1] == 1u && sv.link.lo == 2u, "changed from user clip 2: back into it");
    t[0] = trk(0, 1, MV_SEQ_NOSRC, 32);
    mv_link_save_plan(&k, t, 0, 0x7u, &sv);
    CHECK(sv.act[0] == MV_LS_SAVE && sv.clip[0] == 3u && sv.link.up == 4u, "changed from P1: the first free user clip (4)");
    t[0] = trk(0, 1, 1, 0); t[1] = trk(0, 1, 1, 0);
    mv_link_save_plan(&k, t, 0, 0x3u, &sv);
    CHECK(sv.clip[0] == 1u && sv.clip[1] == 2u, "two tracks from one clip, both changed: the second to a free one");
    t[0] = trk(1, 1, MV_SEQ_NOSRC, 0);
    mv_link_save_plan(&k, t, 0, 0, &sv);
    CHECK(sv.act[0] == MV_LS_NONE && sv.link.up == 0u, "an empty track: none");
    t[0] = trk(0, 1, MV_SEQ_NOSRC, 0);
    mv_link_save_plan(&k, t, 0, 0xFFFFu, &sv);
    CHECK(sv.act[0] == MV_LS_FULL && sv.link.up == 32u, "no free clip: FULL, the link as it was");
    t[0] = trk(0, 0, 0, 0); t[1] = trk(0, 0, 1, 0);
    mv_link_save_plan(&k, t, 1u << MV_PART_LO, 0x3u, &sv);
    CHECK(sv.link.tg == MV_LT_LOBOTH && sv.link.up == 0u && sv.link.lo == 2u, "LO>BOTH: saved as TARGET, UPPER none");

    printf("mv_link_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
