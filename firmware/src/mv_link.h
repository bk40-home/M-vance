/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0 sequence links: each program's own clips (Kris 16 Dec 2026: step 3 of claude/jt80x0-seq-update-combined-plan-
 * 2026-12-16.md; signed off: 1a sequences out of the patch data, 2a TARGET, 3c shared clips, 4a, 5 always on the next
 * START, B (b) an unsaved track kept, 4b program SAVE saves its sequences).
 *
 *   a link    per program: the clip for UPPER's track, the clip for LOWER's, and TARGET: OWN (each track its own
 *             part), UP>BOTH (UPPER's clip plays both parts; LOWER's track is cleared) or LO>BOTH
 *   ids       7-bit (they go over SysEx as they are): 0 none, 1..31 user clip id - 1 (16 now), 32..63 PATTERN clip
 *             P(id - 31), 64..127 factory clip F(id - 63) (a local build's; the public one has none: an F id = none)
 *   where     flash slot 2 (MV_LINK_SLOT): 'L', 1, the program count, 0, then 3 bytes a program. Never written: the
 *             factory links (firmware/gen/mv_flinks.h, from tools/patterns/links.txt), so nothing changes for a
 *             program until a link is set
 *   change    (mv_link_plan) a program's links are loaded into its tracks: stopped at once, running at the next stop
 *             (STOP then PLAY: the new clips from bar 1). A track with no link is left as it is; a track recorded or
 *             edited and not saved is kept the first time (UNSAVED TRACK KEPT): a second change, or a CLEAR, lets it
 *             load
 *   SAVE      (mv_link_save_plan) a program SAVE saves its sequences: an unchanged track keeps its link; a changed one
 *             goes back into the user clip it came from, or (from a P / F clip, or recorded from nothing) into the
 *             first free user clip, and the link points there; an empty track: none; no free clip: the link as it
 *             was (SEQ NOT SAVED: CLIPS FULL)
 *
 * Main loop only. #included into mvance.c after mv_clip.c (it saves with platform.c's slot_*). */
#pragma once
#include <stdint.h>
#include "mv_clip.h"

#define MV_LINK_SLOT 2u
#define MV_LINK_MAXP 64u                        /* programs (MV_NPROG at most) */
#define MV_LINK_USER0 1u                        /* id of user clip 0 */
#define MV_LINK_PAT0 32u                        /* id of P1 */
#define MV_LINK_FAC0 64u                        /* id of F1 */
enum { MV_LT_OWN, MV_LT_UPBOTH, MV_LT_LOBOTH, MV_LT_N };   /* TARGET */
_Static_assert(MV_CLIP_N <= MV_LINK_PAT0 - MV_LINK_USER0, "user clips fit their ids");

typedef struct { uint8_t up, lo, tg; } mv_link_t;   /* clip ids for UPPER's and LOWER's tracks, TARGET */

typedef struct {
    mv_link_t l[MV_LINK_MAXP];
    uint8_t dirty;                              /* to flash once nothing sounds */
    uint8_t err;                                /* the last write failed */
} mv_links_t;

/* clip index k (mv_clip.h: user, then P, then F) <-> link id; mv_link_clip: -1 none (or a clip this build hasn't) */
uint32_t mv_link_id(uint32_t k);
int32_t mv_link_clip(uint32_t id);

void mv_link_init(mv_links_t *L, uint32_t nprog);   /* from flash, else the factory links */
int mv_link_flush(mv_links_t *L, uint32_t nprog);   /* the table to flash (only when nothing sounds): 0 done */
void mv_link_factory(mv_links_t *L, uint32_t p);    /* program p's links back to the factory's */
void mv_link_swap(mv_links_t *L, uint32_t a, uint32_t b);   /* (SAVE's SWAP: the links go with their programs) */

/* a track as the plans see it */
typedef struct {
    uint8_t empty;                              /* no events (and no flash clip) */
    uint8_t dirty;                              /* changed since a clip was loaded into it or saved from it */
    uint8_t src;                                /* the user clip it came from (MV_SEQ_NOSRC none) */
    uint8_t romid;                              /* the link id of the P / F clip it plays from flash (0 none) */
} mv_link_trk_t;

/* what a program change does to a track */
enum { MV_LA_LEAVE, MV_LA_LOAD, MV_LA_CLEAR, MV_LA_KEEP };   /* KEEP: not loaded, it holds unsaved work (Kris 17 Dec:
                                                   kept until SAVEd or CLEARed) */
typedef struct { uint8_t act[2], id[2]; uint8_t both; } mv_link_plan_t;   /* by part (MV_PART_UP 0, LO 1); both: the
                                                   parts' bits that play both parts (TARGET) */
/* program link k's plan for the two tracks t (by part) */
void mv_link_plan(const mv_link_t *k, const mv_link_trk_t t[2], mv_link_plan_t *pl);

/* what a program SAVE does to a track */
enum { MV_LS_KEEP, MV_LS_NONE, MV_LS_SAVE, MV_LS_FULL };   /* the link as it is / none / the track saved into clip
                                                   clip[] (then linked) / no free clip: the old link kept */
typedef struct { uint8_t act[2], clip[2]; mv_link_t link; } mv_link_save_t;
/* the program's link as it is (old), the tracks t, the parts playing both (bits), the user clips used (bits: k), into
 * sv: the new link and the saves to do */
void mv_link_save_plan(const mv_link_t *old, const mv_link_trk_t t[2], uint32_t both, uint32_t used, mv_link_save_t *sv);
