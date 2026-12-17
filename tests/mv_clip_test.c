/* SPDX-License-Identifier: GPL-3.0-only */
/* mv_clip (sequencer clips, firmware/src/mv_clip.c) against a RAM stand-in for the flash sectors: an empty store,
 * SAVE (shown at once, written when flushed), LOAD from RAM before the write and from flash after it, a record's
 * neighbours in its sector kept, one SAVE waiting at a time, a failed write, skip marks and events past LENGTH
 * dropped, and a full round trip through mv_seq_load into the other track. From 16 Dec (capacity A1 + A2): 16 clips
 * packed in the 8 sectors of slots 1 and 3, full 512-event clips, CLIP MEMORY FULL, a clip moving sector, a move cut
 * short by a power-off, and the clips from before 16 Dec migrated (and a migration cut short).
 *   cc -std=c99 -O2 -Wall -Ifirmware/src -Ifirmware/hal -Ifirmware/gen tests/mv_clip_test.c -o mv_clip_test */
#include <stdio.h>
#include <string.h>
#include "store.h"

/* the flash: SLOT_SECT sectors of slot MV_CLIP_SLOT (platform.c slot_sec_*: a load needs the length to match) */
static uint8_t fsec[NSLOT][SLOT_SECT][SECTOR_MAX];
static uint32_t flen[NSLOT][SLOT_SECT], writes, fail_next;
static int slot_sec_load(uint32_t i, uint32_t k, void *p, uint32_t n)
{
    if (i >= NSLOT || k >= SLOT_SECT || !flen[i][k] || flen[i][k] != n) return -1;
    memcpy(p, fsec[i][k], n);
    return 0;
}
static int slot_sec_save(uint32_t i, uint32_t k, const void *p, uint32_t n)
{
    if (fail_next) { fail_next = 0; flen[i][k] = 0; return -5; }   /* (an erase that went, a write that did not) */
    memcpy(fsec[i][k], p, n); flen[i][k] = n; writes++;
    return 0;
}

#include "mv_seq.c"
#include "mv_voice.h"
/* a factory set of the test's own (not whatever firmware/gen/mv_fclips_local.h holds): two clips */
#define MV_FCLIPS_TEST
#include "mv_fclips.h"
/* coded (mv_seq.h FLASH): C2 on at 0 velocity 90 (a change), off at 24; G2 on at 384 (90 still), off at 408 */
static const uint8_t FEV0[10] = {1, 36 | 128, 90, 48, 36, 208, 5, 43 | 128, 48, 43};
#define MV_FCLIP_N 2u
static const mv_fclip_t MV_FCLIPS[MV_FCLIP_N] = {{"TEST BASS", 2, 36, 4, 10, FEV0}, {"EMPTY", 1, 0xFF, 0, 0, FEV0}};
#include "mv_clip.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                                                  printf(__VA_ARGS__); printf("\n"); } } while (0)

static mv_engine_t e;                           /* (only its sequencer parts are used) */
static mv_clip_t c;
static void emit(void *ctx, uint32_t part, uint32_t note, uint32_t vel) { (void)ctx; (void)part; (void)note; (void)vel; }

/* the flash as it is now / put back (a power-off between two writes) */
static uint8_t snap_sec[NSLOT][SLOT_SECT][SECTOR_MAX];
static uint32_t snap_len[NSLOT][SLOT_SECT];
static void snap(void) { memcpy(snap_sec, fsec, sizeof fsec); memcpy(snap_len, flen, sizeof flen); }
static void unsnap_sector(uint32_t i, uint32_t k) { memcpy(fsec[i][k], snap_sec[i][k], SECTOR_MAX); flen[i][k] = snap_len[i][k]; }
static void wipe(void) { memset(fsec, 0, sizeof fsec); memset(flen, 0, sizeof flen); }
static uint32_t nused(void) { uint32_t k, n = 0; for (k = 0; k < MV_CLIP_N; k++) n += c.dir[k].used; return n; }

/* track part: n notes, a 1/8 apart, 12 ticks long, from note base */
static void fill(uint32_t part, uint32_t n, uint32_t base)
{
    mv_seq_track_t *T = &e.seq.t[part];
    uint32_t i;
    T->n = 0;
    for (i = 0; i < n; i++) {
        T->ev[T->n].tick = (uint16_t)(i * 48u); T->ev[T->n].note = (uint8_t)(base + i); T->ev[T->n++].vel = 100;
        T->ev[T->n].tick = (uint16_t)(i * 48u + 12u); T->ev[T->n].note = (uint8_t)(base + i); T->ev[T->n++].vel = 0;
    }
    T->root = (uint8_t)base;
    e.seq.ver++;
}

int main(void)
{
    uint32_t k, i, same;
    mv_seq_init(&e.seq);
    for (k = 0; k < MV_SQ_N; k++) e.seqb[k] = MV_SQ_DEF[k];
    e.seq_load = 0;

    /* 1. an empty store */
    mv_clip_init(&c);
    CHECK(MV_CLIP_N == 16u && nused() == 0u && !mv_clip_dirty(&c) && c.old == 0u, "16 clips, all empty");
    CHECK(mv_clip_free_pct(&c) == 100u, "FREE 100%% (%u)", mv_clip_free_pct(&c));
    CHECK(mv_clip_load(&c, &e, 0, 0) == MV_CLIP_EMPTY, "LOAD of an empty clip: nothing");
    CHECK(mv_clip_rec(&c, 5)[0] == 0, "an empty clip's record reads as 0 (not a clip)");

    /* 2. SAVE: shown at once, waits; LOAD before the write comes from RAM */
    fill(0, 8, 48);
    e.seq.t[0].ev[2].note |= MV_SEQ_SKIP;       /* (a skip mark: not saved) */
    e.seqb[MV_SQ_LENUP] = 1;                    /* 1 bar */
    CHECK(mv_clip_save(&c, &e, 0, 4, "BASS 1") == MV_CLIP_OK, "SAVE clip 5");
    CHECK(c.dir[4].used && c.dir[4].n == 16u && c.dir[4].len == 1u && c.dir[4].root == 48u && !memcmp(c.dir[4].name, "BASS 1", 6),
          "clip 5 shown: 16 events, 1 bar, ROOT C3, its name");
    CHECK(mv_clip_dirty(&c) && writes == 0u, "waits for silence (nothing written yet)");
    CHECK(mv_clip_save(&c, &e, 0, 5, "OTHER ") == MV_CLIP_BUSY, "another SAVE while one waits: busy");
    e.seqb[MV_SQ_LENLO] = 3;
    CHECK(mv_clip_load(&c, &e, 4, 1) == MV_CLIP_OK && e.seq_load == 2u && e.seq_ln == 16u && e.seq_lroot == 48u,
          "LOAD before the write: from RAM, into LOWER");
    CHECK(e.seqb[MV_SQ_LENLO] == 1u, "LOAD sets that track's LENGTH (%u)", e.seqb[MV_SQ_LENLO]);
    CHECK(e.seq_lbuf[2].note == 49u && e.seq_lbuf[2].tick == 48u, "the skip mark is not saved");
    CHECK(mv_clip_load(&c, &e, 4, 1) == MV_CLIP_AGAIN, "a second LOAD before the ISR took the first: again");
    mv_seq_load(&e.seq, 1, e.seq_lbuf, e.seq_ln, e.seq_lroot, emit, 0); e.seq_load = 0;   /* (as the ISR does) */
    for (i = 0, same = e.seq.t[1].n == 16u; i < 16u && same; i++)
        same = e.seq.t[1].ev[i].tick == e.seq.t[0].ev[i].tick && e.seq.t[1].ev[i].vel == e.seq.t[0].ev[i].vel &&
               e.seq.t[1].ev[i].note == (e.seq.t[0].ev[i].note & 127u);
    CHECK(same && e.seq.t[1].root == 48u && e.seq.t[1].xpose == 0, "round trip: LOWER now holds UPPER's notes");

    /* 3. the write: one sector; packed with what is there */
    CHECK(mv_clip_flush(&c) == 0 && writes == 1u && !mv_clip_dirty(&c), "flushed: one sector written");
    CHECK(flen[MV_CLIP_SLOT][0] == MV_CLIP_SECB && c.at[4] == 0u, "into slot 1 sector 0, %u bytes as stored", flen[MV_CLIP_SLOT][0]);
    fill(0, 3, 60);
    CHECK(mv_clip_save(&c, &e, 0, 3, "LEAD  ") == MV_CLIP_OK && mv_clip_flush(&c) == 0 && writes == 2u, "SAVE clip 4 (one write)");
    CHECK(c.at[3] == 0u && c.used[0] == MV_CLIP_SHEAD + 2u * MV_CLIP_PFX + 2u * MV_CLIP_HEAD + 4u * (16u + 6u),
          "clips 4 and 5 packed in sector 0 (%u bytes used)", c.used[0]);
    CHECK(mv_clip_free_pct(&c) == 99u, "FREE 99%% (%u)", mv_clip_free_pct(&c));
    mv_clip_init(&c);                           /* (as after a power-off) */
    CHECK(c.dir[3].used && c.dir[3].n == 6u && c.dir[4].used && c.dir[4].n == 16u && !c.dir[5].used,
          "after reading flash again: clips 4 and 5 both there, 6 empty");
    CHECK(mv_clip_load(&c, &e, 4, 0) == MV_CLIP_OK && e.seq_ln == 16u && e.seq_lbuf[15].tick == 7u * 48u + 12u,
          "LOAD from flash");
    e.seq_load = 0;

    /* 4. events past LENGTH are not saved (a loop shortened after recording) */
    fill(0, 8, 40);                             /* ticks up to 348 */
    e.seqb[MV_SQ_LENUP] = 1;                    /* (all inside one bar: 384) */
    e.seq.t[0].ev[15].tick = 500;               /* one past the loop */
    CHECK(mv_clip_save(&c, &e, 0, 0, "CUT   ") == MV_CLIP_OK && c.dir[0].n == 15u, "the one past LENGTH dropped (%u)", c.dir[0].n);

    /* 5. a failed write: the SAVE goes, err set, the directory as flash has it (the erased sector: nothing; as
     * before 16 Dec, the clips sharing it go with it) */
    fail_next = 1;
    CHECK(mv_clip_flush(&c) != 0 && c.err && !mv_clip_dirty(&c) && !c.dir[0].used && !c.dir[4].used,
          "a failed write: err, sector 0's clips gone");
    mv_clip_init(&c);

    /* 6. the same clip saved again while it waits: replaced, not busy */
    fill(0, 2, 70);
    CHECK(mv_clip_save(&c, &e, 0, 7, "A     ") == MV_CLIP_OK && mv_clip_save(&c, &e, 0, 7, "B     ") == MV_CLIP_OK &&
          c.dir[7].name[0] == 'B', "the waiting clip saved again: replaced");
    CHECK(mv_clip_flush(&c) == 0, "and written");

    /* 7. factory clips (Kris 7 Nov): after the user ones, LOAD only */
    CHECK(MV_CLIP_ALL == MV_CLIP_N + 2u && mv_clip_factory(MV_CLIP_N) == &MV_FCLIPS[0] && !mv_clip_factory(3), "F1 is clip 17");
    CHECK(mv_clip_save(&c, &e, 0, MV_CLIP_N, "NOPE  ") == MV_CLIP_RO, "SAVE onto a factory clip: read-only");
    e.seqb[MV_SQ_LENUP] = 4;
    CHECK(mv_clip_load(&c, &e, MV_CLIP_N, 0) == MV_CLIP_OK && e.seq_load == 1u && e.seq_ln == 4u && e.seq_lroot == 36u &&
          e.seq_lrom == FEV0 && e.seq_lbytes == 10u && e.seqb[MV_SQ_LENUP] == 2u,
          "LOAD F1 into UPPER: from flash (no copy), 4 events, ROOT C2, 2 bars");
    mv_seq_load_rom(&e.seq, 0, e.seq_lrom, e.seq_lbytes, e.seq_ln, e.seq_lroot, emit, 0); e.seq_load = 0;   /* (the ISR) */
    {   /* its events as coded: C2 90 at 0, off 24, G2 90 at 384, off 408 */
        mv_seq_rd_t rd; uint32_t t, n, v, ok = 1, k2 = 0;
        static const uint32_t W[4][3] = {{0, 36, 90}, {24, 36, 0}, {384, 43, 90}, {408, 43, 0}};
        mv_seq_rd_start(&rd, FEV0, 10);
        while (mv_seq_rd_next(&rd, &t, &n, &v)) { ok &= k2 < 4u && t == W[k2][0] && n == W[k2][1] && v == W[k2][2]; k2++; }
        CHECK(ok && k2 == 4u, "its events as coded (%u)", k2);
    }
    CHECK(mv_clip_save(&c, &e, 0, 9, "COPY  ") == MV_CLIP_OK && c.dir[9].n == 4u && c.dir[9].len == 2u,
          "SAVE of a track playing F1: decoded into clip 10 (4 events, 2 bars)");
    CHECK(mv_clip_flush(&c) == 0, "and written");
    CHECK(mv_clip_load(&c, &e, MV_CLIP_N + 1u, 1) == MV_CLIP_EMPTY && !e.seq_load, "an empty factory clip: nothing");
    CHECK(mv_clip_load(&c, &e, MV_CLIP_ALL, 1) == MV_CLIP_EMPTY, "past the last one: nothing");

    /* 8. a record from before 7 Nov (format 1: LENGTH a 1..4 code) reads as its bars: code 4 = 8 bars */
    {
        uint8_t old[MV_CLIP_HEAD];
        mv_clip_info_t d;
        memset(old, 0, sizeof old);
        old[0] = 'C'; old[1] = 1; old[2] = 4; old[3] = 48; old[6] = 2;
        CHECK(clip_head(old, &d) && d.len == 8u && d.n == 2u, "format 1, code 4: 8 bars (%u)", d.len);
        old[1] = 2; old[2] = 11;
        CHECK(clip_head(old, &d) && d.len == 11u, "format 2: 11 bars");
        old[2] = 33;
        CHECK(!clip_head(old, &d), "format 2, 33 bars: not a clip");
    }
    /* 9. SAVE of a flash clip longer than a RAM track holds: refused */
    {
        static uint8_t big[2400];
        uint32_t k2, nb = 0;
        for (k2 = 0; k2 < 300u; k2++) { big[nb++] = 2; big[nb++] = (uint8_t)(60u | 128u); big[nb++] = 2; big[nb++] = 60; }   /* 600 events */
        e.seqb[MV_SQ_LENUP] = 8;
        mv_seq_load_rom(&e.seq, 0, big, nb, 600, 60, emit, 0);
        CHECK(mv_clip_save(&c, &e, 0, 10, "BIG   ") == MV_CLIP_LONG && !mv_clip_dirty(&c), "600 events: too long to save");
        mv_seq_clear(&e.seq, 0, MV_SQC_ALL, emit, 0);
    }

    /* 10. full 512-event clips (256 notes, 32 bars): one to a sector with room left; the second one goes elsewhere */
    wipe(); writes = 0; mv_clip_init(&c);
    e.seqb[MV_SQ_LENUP] = 32;
    fill(0, 256, 36);
    CHECK(e.seq.t[0].n == MV_SEQ_NEV, "a full track: %u events", e.seq.t[0].n);
    CHECK(mv_clip_save(&c, &e, 0, 0, "FULL 1") == MV_CLIP_OK && mv_clip_flush(&c) == 0 && c.dir[0].n == 512u, "a 512-event clip saved");
    CHECK(mv_clip_save(&c, &e, 0, 1, "FULL 2") == MV_CLIP_OK && mv_clip_flush(&c) == 0 && c.at[1] != c.at[0],
          "the second one in another sector (%u, %u)", c.at[0], c.at[1]);
    mv_clip_init(&c);
    CHECK(mv_clip_load(&c, &e, 1, 1) == MV_CLIP_OK && e.seq_ln == 512u && e.seq_lbuf[511].tick == 255u * 48u + 12u,
          "loaded back whole after a power-off");
    e.seq_load = 0;

    /* 11. filling up: clips of 250 notes in all 16 slots won't fit; FULL leaves the directory alone */
    {
        uint32_t ok = 0, full = 0;
        fill(0, 250, 40);                       /* 500 events: 2,018 B a clip, 2 to a sector, none beside a full one */
        for (k = 2; k < MV_CLIP_N; k++) {
            int rc = mv_clip_save(&c, &e, 0, k, "FILL  ");
            if (rc == MV_CLIP_OK) { ok += mv_clip_flush(&c) == 0; }
            else if (rc == MV_CLIP_FULL) { full++; CHECK(!c.dir[k].used && !mv_clip_dirty(&c), "FULL: clip %u left empty", k + 1u); }
        }
        CHECK(ok == 12u && full == 2u, "%u saved, %u refused as FULL", ok, full);
        CHECK(mv_clip_free_pct(&c) < 25u, "FREE %u%% when full", mv_clip_free_pct(&c));
        mv_clip_init(&c);
        CHECK(nused() == 2u + ok, "all %u there after a power-off", 2u + ok);
    }

    /* 12. a clip that grows past its sector's room moves (two writes: the new place, then the old one without it) */
    {
        uint32_t k0 = MV_CLIP_NONE, a, w0;
        wipe(); writes = 0; mv_clip_init(&c);
        fill(0, 100, 40);                       /* 200 events: 818 B */
        for (k = 0; k < 4u; k++) { CHECK(mv_clip_save(&c, &e, 0, k, "SMALL ") == MV_CLIP_OK && mv_clip_flush(&c) == 0, "small %u", k + 1u); }
        for (k = 0; k < 4u; k++) if (c.at[k] == 0u) k0 = k;   /* (all four fit sector 0: 4 x 820 + 8) */
        CHECK(c.at[0] == 0u && c.at[3] == 0u, "four small clips in sector 0");
        fill(0, 256, 40);                       /* clip 1 to 512 events: 2,066 B no longer fits sector 0 */
        a = c.at[0]; w0 = writes;
        snap();
        CHECK(mv_clip_save(&c, &e, 0, 0, "BIGGER") == MV_CLIP_OK && mv_clip_flush(&c) == 0 && writes == w0 + 2u && c.at[0] != a,
              "moved to sector %u: two writes", c.at[0]);
        mv_clip_init(&c);
        CHECK(c.dir[0].n == 512u && c.dir[1].used && c.dir[2].used && c.dir[3].used && c.at[1] == 0u,
              "after a power-off: the big one where it went, the rest still in sector 0");
        CHECK(c.used[0] == MV_CLIP_SHEAD + 3u * (MV_CLIP_PFX + MV_CLIP_HEAD + 800u), "sector 0 no longer holds it (%u)", c.used[0]);
        /* 13. the same move cut short: the new place written, the old one not (its copy still there) */
        {
            uint32_t t = c.at[0];
            memcpy(fsec[sec_slot(a)][a % SLOT_SECT], snap_sec[sec_slot(a)][a % SLOT_SECT], SECTOR_MAX);
            unsnap_sector(sec_slot(a), a % SLOT_SECT);   /* (sector a as before the move: the old clip 1 in it) */
            mv_clip_init(&c);
            CHECK(c.at[0] == t && c.dir[0].n == 512u, "a clip in two sectors: the newer one wins (sector %u)", c.at[0]);
            fill(0, 5, 70);
            CHECK(mv_clip_save(&c, &e, 0, 1, "SHORT ") == MV_CLIP_OK && mv_clip_flush(&c) == 0, "a save into sector 0");
            CHECK(c.used[0] == MV_CLIP_SHEAD + 3u * MV_CLIP_PFX + 3u * MV_CLIP_HEAD + 4u * (200u + 200u + 10u),
                  "which drops the stale copy (%u used)", c.used[0]);
            mv_clip_init(&c);
            CHECK(c.at[0] == t && c.dir[0].n == 512u && c.dir[1].n == 10u, "and all is right after a power-off");
        }
        (void)k0;
    }

    /* 14. the clips from before 16 Dec (3 records of 1,040 B to a slot-1 sector, 3,120 B as stored) migrated */
    {
        uint8_t o[MV_CLIP_OLDSEC];
        uint32_t s, j, ok = 1;
        wipe(); writes = 0;
        for (s = 0; s < 2u; s++) {              /* sectors 0 and 1: clips 1, 2, 3 and 4, 6 (5 empty) */
            memset(o, 0, sizeof o);
            for (j = 0; j < 3u; j++) {
                uint8_t *r = o + j * MV_CLIP_OLDREC;
                uint32_t n = (s * 3u + j) == 4u ? 0u : 4u + s * 3u + j, q;
                if ((s * 3u + j) == 4u) continue;
                r[0] = 'C'; r[1] = 2; r[2] = 2; r[3] = 48; r[4] = 1; r[6] = (uint8_t)n;
                memcpy(r + 8, "OLD   ", 6); r[11] = (uint8_t)('0' + s * 3u + j);
                for (q = 0; q < n; q++) { r[16 + 4 * q] = (uint8_t)(q * 10u); r[18 + 4 * q] = (uint8_t)(50u + q); r[19 + 4 * q] = q & 1u ? 0u : 100u; }
            }
            memcpy(fsec[MV_CLIP_SLOT][s], o, MV_CLIP_OLDSEC); flen[MV_CLIP_SLOT][s] = MV_CLIP_OLDSEC;
        }
        mv_clip_init(&c);
        CHECK(c.old == 3u && nused() == 5u && c.dir[5].n == 9u && !c.dir[4].used, "old sectors listed: 5 clips (%u)", nused());
        CHECK(mv_clip_load(&c, &e, 5, 0) == MV_CLIP_OK && e.seq_ln == 9u && e.seq_lbuf[8].note == 58u, "an old clip loads before migrating");
        e.seq_load = 0;
        snap();
        CHECK(mv_clip_migrate(&c) == 0 && c.old == 0u && !c.err, "migrated");
        CHECK(flen[MV_CLIP_SLOT][0] == MV_CLIP_SECB && flen[MV_CLIP_SLOT][1] == MV_CLIP_SECB, "the old sectors now packed ones");
        mv_clip_init(&c);
        for (k = 0; k < 6u; k++) {
            uint32_t want = k == 4u ? 0u : 4u + k;
            if (want) ok &= c.dir[k].used && c.dir[k].n == want && c.dir[k].name[3] == (char)('0' + k) && c.at[k] < MV_CLIP_NSEC;
            else ok &= !c.dir[k].used;
        }
        CHECK(ok && c.old == 0u && nused() == 5u, "after a power-off: the same 5 clips, packed");
        CHECK(mv_clip_load(&c, &e, 5, 0) == MV_CLIP_OK && e.seq_ln == 9u && e.seq_lbuf[8].note == 58u && e.seq_lbuf[8].tick == 80u,
              "and the same events");
        e.seq_load = 0;
        {   uint32_t w0 = writes;
            CHECK(mv_clip_migrate(&c) == 0 && writes == w0, "migrating again: nothing to do (%u writes)", writes - w0); }
        /* 15. a migration cut short: a power-off after sector 0's clips moved, before it was emptied */
        memcpy(fsec, snap_sec, sizeof fsec); memcpy(flen, snap_len, sizeof flen);
        mv_clip_init(&c);
        fail_next = 0;
        {   /* move sector 0's three by hand, as mv_clip_migrate would, then stop */
            for (j = 0; j < 3u; j++) {
                (void)sec_read(0);
                for (i = 0; i < MV_CLIP_OLDREC; i++) c.rec[i] = clip_sec[j * MV_CLIP_OLDREC + i];
                c.pend = (uint8_t)j;
                CHECK(mv_clip_flush(&c) == 0, "moved %u", j + 1u);
            }
        }
        mv_clip_init(&c);                       /* (the power-off: sector 0 still old) */
        CHECK(c.old == 3u && c.at[0] < MV_CLIP_NSEC && c.at[5] == (AT_OLD | 1u), "after it: sector 0's clips found packed, 6 still old");
        CHECK(mv_clip_migrate(&c) == 0 && c.old == 0u && nused() == 5u, "the next boot finishes it: 5 clips, none twice");
        mv_clip_init(&c);
        CHECK(nused() == 5u && c.dir[0].n == 4u && c.dir[5].n == 9u, "and they stay so");
    }

    printf("mv_clip_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
