/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance clips: a sequencer track saved to flash and loaded back (Kris 6 Nov 2026, sequencer phase 3: §2d of
 * fm1-port/mvance-sequencer-proposal-2026-11-06.md, signed off "go with all your recommendations").
 *
 *   a clip     one track's events (as recorded, at most MV_SEQ_NEV), its LENGTH, ROOT and the QUANT it was recorded
 *              at, and a 6-character name. Not tied to a program: any clip loads into either track, under any program
 *   where      (Kris 16 Dec 2026: claude/jt80x0-seq-update-combined-plan-2026-12-16.md, capacity A1 + A2) flash slots
 *              MV_CLIP_SLOT (1) and MV_CLIP_SLOT2 (3): MV_CLIP_NSEC = 8 sectors, the user clips PACKED in them, each
 *              whole in one sector, as many to a sector as fit: about 8,000 events (4,000 notes) shared by all
 *              MV_CLIP_N = 16 (SysEx: tt 10..1F). A save rewrites the clip's sector (one erase, ~50 ms), or, when it
 *              no longer fits there, the sector it moves to and then the one it left (two). The RAM: one sector image.
 *              Before 16 Dec: 12 clips of 1,040 B, 3 to each sector of slot 1 (format 2 sectors, MV_CLIP_OLDSEC long):
 *              mv_clip_migrate moves them at boot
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
 *              events, 4 bytes each: tick (16-bit LE), note, velocity (0 = note-off)
 *   sector     always MV_CLIP_SECB bytes (zero padded: platform.c's load needs the length it was saved with), under
 *              platform.c's own header (magic, length, CRC): 'S', 3, its generation (32-bit LE: one more than any
 *              sector's at each write), the bytes used (16-bit LE, MV_CLIP_SHEAD included); then the clips, each
 *              its number k (1 byte), 0, its record. A clip found in two sectors (a move cut short by a power-off):
 *              the newer generation's. A sector never written, or unreadable, is empty
 *
 * Main loop only. #included into mvance.c after the platform (it uses slot_sec_load / slot_sec_save). */
#pragma once
#include <stdint.h>
#include "mv_voice.h"
#ifndef FK_BASE                                /* (on fm1-base fk_base.h has the sectors) */
#include "store.h"
#endif
#include "mv_fclips.h"
#if defined(MV_FCLIPS_TEST) && !defined(MV_PCLIP_N)   /* a test with factory clips of its own: no PATTERN ones */
#define MV_PCLIP_N 0u
static const mv_fclip_t MV_PCLIPS[1] = {{"", 1, 0xFF, 0, 0, 0}};
#elif !defined(MV_FCLIPS_TEST)
#include "mv_pclips.h"
#endif

#define MV_CLIP_SLOT 1u                         /* the slots (0: the programs' performance bytes, mv_prog.h; 2: the */
#define MV_CLIP_SLOT2 3u                        /* programs' sequence links). Not in a build with MV_SEQ 0 (the dock) */
#define MV_CLIP_NSEC (2u * SLOT_SECT)           /* 8 sectors: slot 1's, then slot 3's */
#define MV_CLIP_N 16u                           /* user clips (SysEx tt 10 + k: at most 16) */
#define MV_CLIP_NAME 6u
#define MV_CLIP_HEAD 16u
#define MV_CLIP_REC (MV_CLIP_HEAD + 4u * MV_SEQ_NEV)   /* 2064 B: the longest record (a full RAM track) */
#define MV_CLIP_SECB SECTOR_MAX                 /* 4084 B: a sector as stored */
#define MV_CLIP_SHEAD 8u                        /* its head: 'S', 3, generation (4), bytes used (2) */
#define MV_CLIP_PFX 2u                          /* before each record: k, 0 */
#define MV_CLIP_CAP (MV_CLIP_SECB - MV_CLIP_SHEAD)   /* 4076 B of clips a sector */
#define MV_CLIP_OLDPER 3u                       /* before 16 Dec: 3 records of MV_CLIP_OLDREC to a slot-1 sector */
#define MV_CLIP_OLDREC (MV_CLIP_HEAD + 4u * 256u)   /* 1040 B */
#define MV_CLIP_OLDSEC (MV_CLIP_OLDPER * MV_CLIP_OLDREC)   /* 3120 B: such a sector as stored */
_Static_assert(MV_CLIP_PFX + MV_CLIP_REC <= MV_CLIP_CAP, "the longest clip fits a sector");
_Static_assert(MV_CLIP_OLDREC <= MV_CLIP_REC, "an old record fits rec (the migration goes through it)");
_Static_assert(MV_CLIP_SLOT < NSLOT && MV_CLIP_SLOT2 < NSLOT, "the clips' slots exist");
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
    uint8_t at[MV_CLIP_N];                      /* where each is: its sector (MV_CLIP_NONE: not in flash) .. */
    uint16_t off[MV_CLIP_N];                    /* .. its record's place there (after its k, 0) .. */
    uint16_t sz[MV_CLIP_N];                     /* .. and its bytes there (k, 0 and the record) */
    uint16_t used[MV_CLIP_NSEC];                /* each sector's bytes used (MV_CLIP_SHEAD included; 0: never written) */
    uint32_t gen[MV_CLIP_NSEC];                 /* each sector's generation (0: never written) */
    uint32_t gmax;                              /* the newest generation */
    uint8_t old;                                /* slot-1 sectors still in the format before 16 Dec (bits): not used
                                                   for new clips until mv_clip_migrate has emptied them */
    uint8_t pend;                               /* a SAVE waiting for silence: its clip (MV_CLIP_NONE none) */
    uint8_t rec[MV_CLIP_REC];                   /* that SAVE's record */
    uint8_t err;                                /* the last write to flash failed */
    uint32_t wgen;                              /* +1 each time the panel's SAVE fills rec: the editor page's staging
                                                   (mv_seqx.h) checks it did not change under it */
} mv_clip_t;

/* what mv_clip_save / mv_clip_load report */
enum { MV_CLIP_OK = 0, MV_CLIP_AGAIN = -1, MV_CLIP_EMPTY = -2, MV_CLIP_BUSY = -3, MV_CLIP_RO = -4, MV_CLIP_LONG = -5,
       MV_CLIP_FULL = -6 };                     /* FULL: no sector has room for it (CLIP MEMORY FULL) */

void mv_clip_init(mv_clip_t *c);                /* the directory, from flash (8 sector reads) */
/* at boot, once, after mv_clip_init (nothing sounds yet): clips still in the format before 16 Dec moved into the
 * packed sectors, then their old sectors emptied. A power-off part way: the next boot carries on (a clip already
 * moved is not moved again). 0 done or nothing to do, else a write failed (err set) */
int mv_clip_migrate(mv_clip_t *c);
/* the clips' flash free, in percent of all of it (CLIPS page: FREE nn%) */
uint32_t mv_clip_free_pct(const mv_clip_t *c);
/* SAVE: part's track into clip k, named name (MV_CLIP_NAME characters). MV_CLIP_AGAIN: the track changed while it
 * was copied (try on the next pass); MV_CLIP_BUSY: another SAVE still waits for silence; MV_CLIP_FULL: no room */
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
/* the waiting SAVE to flash (call only when nothing sounds): its sector read, its record put in (the others kept), the
 * sector written; moved to another sector when it no longer fits its own (that one written first, then the old one
 * without it). 0 done (or nothing to do), else the write failed (err set; the SAVE is dropped, the directory reread) */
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
 * MV_CLIP_EMPTY no such clip or rec not a clip, MV_CLIP_BUSY a SAVE waits, MV_CLIP_FULL no room */
int mv_clip_put(mv_clip_t *c, uint32_t k);
/* rec (filled, head included) into part's track, as a LOAD of it (its LENGTH into e->seqb: the caller keeps the
 * settings). MV_CLIP_AGAIN: the ISR has not taken the last LOAD yet (try on the next pass) */
int mv_clip_play(mv_clip_t *c, mv_engine_t *e, uint32_t part);
