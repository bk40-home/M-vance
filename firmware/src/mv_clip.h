/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance clips: a sequencer track saved to flash and loaded back (Kris 6 Nov 2026, sequencer phase 3: §2d of
 * fm1-port/mvance-sequencer-proposal-2026-11-06.md, signed off "go with all your recommendations").
 *
 *   a clip     one track's events (as recorded, at most MV_SEQ_NEV), its LENGTH, ROOT and the QUANT it was recorded
 *              at, and a 6-character name. Not tied to a program: any clip loads into either track, under any program
 *   where      flash slot MV_CLIP_SLOT (1), MV_CLIP_PER clips to each of its SLOT_SECT sectors (platform.c
 *              slot_sec_*): MV_CLIP_N = 12. (The proposal said 15 in the slot: 15 x 1040 B needs the whole 16 KB slot
 *              rewritten from a 16 KB RAM image on every save. A sector at a time keeps a save to one erase, ~50 ms,
 *              and the RAM to one 3 KB sector image.)
 *   SAVE       the selected track as it is now (a copy, checked against seq.ver) into clip k: shown at once (the
 *              directory), written once nothing sounds (an erase stalls the audio, as SAVE of a program): one SAVE
 *              waits at a time
 *   LOAD       clip k into the selected track: read from flash (a read does not stall), handed to the ISR
 *              (mv_seq_load at the next block: what the track played ends first, the playhead runs on); its LENGTH
 *              is set for that track (a setting: kept in flash), its ROOT comes with it, the offset goes to 0
 *   factory    (Kris 7 Nov) read-only clips in the firmware (firmware/gen/mv_fclips.h, made by tools/mid2clip.py from
 *              MIDI files), numbered after the user ones: k = MV_CLIP_N .. MV_CLIP_ALL - 1, shown F1, F2 ..; LOAD
 *              only (SAVE answers MV_CLIP_RO). They play straight from flash (mv_seq_load_rom): any length to 32
 *              bars, any number of notes. SAVE of a track playing one: decoded into the record if it fits (else
 *              MV_CLIP_LONG)
 *   PATTERN    (Kris 13 Dec: claude/jt80x0-seq-bass-gate-proposal-2026-12-13.md, 1a 6a) read-only clips of our own,
 *              public (firmware/gen/mv_pclips.h, made by tools/patterns/gen_pattern_mids.py from patterns.txt): bass
 *              lines on ROOT C2 and SEQ GATE patterns. They come first among the read-only ones: k = MV_CLIP_N ..
 *              + MV_PCLIP_N - 1, shown P1, P2 ..; the local factory clips follow them (F1 ..). Played as the factory
 *              ones are (an mv_fclip_t each)
 *   record     16-byte head: 'C', format 2, LENGTH in bars (format 1, before 7 Nov: a 1..4 code for 1 / 2 / 4 / 8
 *              bars, read as such), ROOT, QUANT, 0, events (16-bit LE), name (6), 0, 0; then the
 *              events, 4 bytes each: tick (16-bit LE), note, velocity (0 = note-off). A sector: MV_CLIP_PER records,
 *              under platform.c's own header (magic, length, CRC): a sector never written, or cut short, reads as 3
 *              empty clips
 *
 * Main loop only. #included into mvance.c after the platform (it uses slot_sec_load / slot_sec_save). */
#pragma once
#include <stdint.h>
#include "mv_voice.h"
#include "store.h"
#include "mv_fclips.h"
#if defined(MV_FCLIPS_TEST) && !defined(MV_PCLIP_N)   /* a test with factory clips of its own: no PATTERN ones */
#define MV_PCLIP_N 0u
static const mv_fclip_t MV_PCLIPS[1] = {{"", 1, 0xFF, 0, 0, 0}};
#elif !defined(MV_FCLIPS_TEST)
#include "mv_pclips.h"
#endif

#define MV_CLIP_SLOT 1u                         /* the slot (0: the programs' performance bytes, mv_prog.h) */
#define MV_CLIP_PER 3u                          /* clips a sector */
#define MV_CLIP_N (MV_CLIP_PER * SLOT_SECT)     /* 12 */
#define MV_CLIP_NAME 6u
#define MV_CLIP_HEAD 16u
#define MV_CLIP_REC (MV_CLIP_HEAD + 4u * MV_SEQ_NEV)   /* 1040 B: a clip, full or not (fixed places in its sector) */
#define MV_CLIP_SEC (MV_CLIP_PER * MV_CLIP_REC)        /* 3120 B: a sector's image */
_Static_assert(MV_CLIP_SEC <= SECTOR_MAX, "3 clips fit a sector");
_Static_assert(MV_CLIP_SLOT < NSLOT, "the clips' slot exists");
#define MV_CLIP_NONE 0xFFu
#define MV_XCLIP_N (MV_PCLIP_N + MV_FCLIP_N)    /* the read-only clips: PATTERN (P), then factory (F) */
#define MV_CLIP_ALL (MV_CLIP_N + MV_XCLIP_N)    /* user clips, then the read-only ones */

typedef struct {
    uint8_t used;                               /* 1: it holds a track (its events may still be 0) */
    uint8_t len, root, quant;                   /* LENGTH in bars (1..32), ROOT (MV_SEQ_NOROOT none), QUANT recorded at */
    uint16_t n;                                 /* events */
    char name[MV_CLIP_NAME];                    /* ASCII 32..125, not 0-terminated */
} mv_clip_info_t;

typedef struct {
    mv_clip_info_t dir[MV_CLIP_N];              /* what each clip holds: read at boot, kept up to date by SAVE */
    uint8_t pend;                               /* a SAVE waiting for silence: its clip (MV_CLIP_NONE none) */
    uint8_t rec[MV_CLIP_REC];                   /* that SAVE's record */
    uint8_t err;                                /* the last write to flash failed */
    uint32_t wgen;                              /* +1 each time the panel's SAVE fills rec: the editor page's staging
                                                   (mv_seqx.h) checks it did not change under it */
} mv_clip_t;

/* what mv_clip_save / mv_clip_load report */
enum { MV_CLIP_OK = 0, MV_CLIP_AGAIN = -1, MV_CLIP_EMPTY = -2, MV_CLIP_BUSY = -3, MV_CLIP_RO = -4, MV_CLIP_LONG = -5 };

void mv_clip_init(mv_clip_t *c);                /* the directory, from flash */
/* SAVE: part's track into clip k, named name (MV_CLIP_NAME characters). MV_CLIP_AGAIN: the track changed while it
 * was copied (try on the next pass); MV_CLIP_BUSY: another SAVE still waits for silence */
int mv_clip_save(mv_clip_t *c, const mv_engine_t *e, uint32_t part, uint32_t k, const char *name);
/* LOAD: clip k into part's track (and its LENGTH into e->seqb: the caller keeps the settings). MV_CLIP_EMPTY: nothing
 * there (or unreadable); MV_CLIP_AGAIN: the last LOAD is not taken yet (try on the next pass) */
int mv_clip_load(mv_clip_t *c, mv_engine_t *e, uint32_t k, uint32_t part);
static inline int mv_clip_dirty(const mv_clip_t *c) { return c->pend != MV_CLIP_NONE; }
/* a read-only clip (k >= MV_CLIP_N: PATTERN, then factory): its entry, else 0 */
static inline const mv_fclip_t *mv_clip_factory(uint32_t k)
{
    if (k < MV_CLIP_N || k >= MV_CLIP_ALL) return 0;
    k -= MV_CLIP_N;
    return (int32_t)k < (int32_t)MV_PCLIP_N ? &MV_PCLIPS[k] : &MV_FCLIPS[k - MV_PCLIP_N];
}
/* how the panel shows read-only clip k: 'P' (PATTERN) or 'F' (factory), and *num its number (1 ..); 0 for a user
 * clip (*num: k + 1) */
static inline char mv_clip_tag(uint32_t k, uint32_t *num)
{
    if (k < MV_CLIP_N) { *num = k + 1u; return 0; }
    k -= MV_CLIP_N;
    if ((int32_t)k < (int32_t)MV_PCLIP_N) { *num = k + 1u; return 'P'; }   /* (signed: no "< 0" warning when there are none) */
    *num = k - MV_PCLIP_N + 1u;
    return 'F';
}
/* the waiting SAVE to flash (call only when nothing sounds): its sector read, its record put in, the sector written.
 * 0 done (or nothing to do), else the write failed (err set; the SAVE is dropped, the directory reread) */
int mv_clip_flush(mv_clip_t *c);

/* ---- the editor page's way in (Kris 20 Nov: fm1-port/mvance-seq-editor-proposal-2026-11-20.md, mv_seqx.h). rec is
 * the one staging buffer: a page's write is put together there in the record's own layout (16-byte head, 4-byte
 * events), then either kept as a user clip (as SAVE) or played into a track (as LOAD). No RAM of its own */
/* user clip k's record as flash (or a SAVE waiting) has it: 0 for k past the user clips. The pointer is good until the
 * next clip call (it may be the sector image). A clip never written reads as all 0 (not 'C': empty) */
const uint8_t *mv_clip_rec(mv_clip_t *c, uint32_t k);
/* rec, to be filled by the page: 0 while a SAVE waits for silence (it is that SAVE's record) */
static inline uint8_t *mv_clip_stage(mv_clip_t *c) { return c->pend == MV_CLIP_NONE ? c->rec : 0; }
/* rec (filled, head included) kept as user clip k, written when silent as a SAVE: MV_CLIP_RO a factory clip,
 * MV_CLIP_EMPTY no such clip or rec not a clip, MV_CLIP_BUSY a SAVE waits */
int mv_clip_put(mv_clip_t *c, uint32_t k);
/* rec (filled, head included) into part's track, as a LOAD of it (its LENGTH into e->seqb: the caller keeps the
 * settings). MV_CLIP_AGAIN: the ISR has not taken the last LOAD yet (try on the next pass) */
int mv_clip_play(mv_clip_t *c, mv_engine_t *e, uint32_t part);
