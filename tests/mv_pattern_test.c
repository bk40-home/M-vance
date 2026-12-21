/* SPDX-License-Identifier: GPL-3.0-only */
/* The PATTERN clips and SEQ GATE (Kris 13 Dec: claude/jt80x0-seq-bass-gate-proposal-2026-12-13.md, 1a 2c 4a 6a):
 *   A  firmware/gen/mv_pclips.h as made by tools/patterns/gen_pattern_mids.py: every clip decodes to its count, inside
 *      its LENGTH, in tick order; the bass lines on ROOT C4 with every note paired; the gates notes-free, ROOT none,
 *      CC 85 points only; Gate 16ths exactly (127 / 0 every 1/32)
 *   B  numbering: user clips 1..16, then P1..P32, then the factory clips F1..; LOAD of a P clip plays it from flash
 *   C  SEQ GATE in the engine: a gate clip's level reaches the part at its tick (the block it falls in), the gain
 *      follows a quarter of the way a block (no jump), shut is silent, STOP / MUTE / CLEAR AUTO / LOAD open it, MIDI's
 *      CC 85 (mv_engine_gate) sets it; a part with no gate keeps 32768 (nothing changes)
 *   D  a P bass line under TRANSPOSE: the key moves it
 *   cc -std=c99 -O2 -Wall -Wextra -Ifirmware/src -Ifirmware/hal -Ifirmware/gen tests/mv_pattern_test.c -o t -lm */
#include <stdio.h>
#include <string.h>
#include "store.h"

static uint8_t fsec[NSLOT][SLOT_SECT][SECTOR_MAX];   /* the flash (as tests/mv_clip_test.c) */
static uint32_t flen[NSLOT][SLOT_SECT];
static int slot_sec_load(uint32_t i, uint32_t k, void *p, uint32_t n)
{
    if (i >= NSLOT || k >= SLOT_SECT || !flen[i][k] || flen[i][k] != n) return -1;
    memcpy(p, fsec[i][k], n);
    return 0;
}
static int slot_sec_save(uint32_t i, uint32_t k, const void *p, uint32_t n)
{
    memcpy(fsec[i][k], p, n); flen[i][k] = n;
    return 0;
}

#include "mv_patch.c"
#include "mv_pitch.c"
#include "mv_osc.c"
#include "mv_env.c"
#include "mv_lfo.c"
#include "mv_filter.c"
#include "mv_fx.c"
#include "mv_reverb.c"
#include "mv_arp.c"
#include "mv_seq.c"
#include "mv_ramp.c"
#include "mv_lim.c"
#include "mv_voice.c"
#define MV_FCLIPS_TEST                          /* the real PATTERN set, and two factory clips of the test's own */
#include "mv_fclips.h"
#include "mv_pclips.h"
static const uint8_t FEV0[10] = {1, 36 | 128, 90, 48, 36, 208, 5, 43 | 128, 48, 43};
#define MV_FCLIP_N 2u
static const mv_fclip_t MV_FCLIPS[MV_FCLIP_N] = {{"TEST BASS", 2, 36, 4, 10, FEV0}, {"EMPTY", 1, 0xFF, 0, 0, FEV0}};
#include "mv_clip.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                                                  printf(__VA_ARGS__); printf("\n"); } } while (0)

static mv_engine_t e;
static mv_clip_t c;
static int32_t buf[2 * MV_CTL];
#define NBASS 22u                               /* patterns.txt: 22 BASS lines, then the gates (Kris 21 Dec) */

static int32_t block(void)                      /* one 16-frame block; its peak |L| */
{
    uint32_t i;
    int32_t pk = 0;
    memset(buf, 0, sizeof buf);
    mv_engine_render(&e, buf, MV_CTL);
    for (i = 0; i < MV_CTL; i++) { int32_t a = buf[2 * i] < 0 ? -buf[2 * i] : buf[2 * i]; if (a > pk) pk = a; }
    return pk;
}
static void blocks(uint32_t n) { while (n--) (void)block(); }

static struct { uint32_t part, note, vel; } lg[4096];
static uint32_t nl;
static void cap(void *ctx, uint32_t part, uint32_t note, uint32_t vel)
{
    (void)ctx;
    if (nl < 4096u) { lg[nl].part = part; lg[nl].note = note; lg[nl].vel = vel; }
    nl++;
}

int main(void)
{
    uint32_t k, i;
    /* ---- A: the clips as made ---- */
    CHECK(MV_PCLIP_N == 32u, "32 PATTERN clips (%u)", MV_PCLIP_N);
    for (k = 0; k < MV_PCLIP_N; k++) {
        const mv_fclip_t *f = &MV_PCLIPS[k];
        mv_seq_rd_t r;
        uint32_t t, n, v, cnt = 0, last = 0, order = 1, inside = 1, notes = 0, pts = 0, other = 0, first = 0xFF;
        uint8_t on[128] = {0};
        int paired = 1;
        mv_seq_rd_start(&r, f->ev, f->bytes);
        while (mv_seq_rd_next(&r, &t, &n, &v)) {
            cnt++;
            if (t < last) order = 0;
            last = t;
            if (t >= f->bars * MV_SEQ_BAR) inside = 0;
            if (v & MV_SEQ_PT) { pts++; if (n != MV_SEQ_GATE_CC) other++; continue; }
            notes++;
            if (v && first == 0xFF) first = n;
            if ((on[n] != 0) == (v != 0)) paired = 0;
            on[n] = v != 0;
        }
        for (i = 0; i < 128u; i++) if (on[i]) paired = 0;
        CHECK(cnt == f->n && order && inside, "P%u %s: %u of %u events, in order, inside %u bars", k + 1, f->name, cnt,
              f->n, f->bars);
        if (k < NBASS)
            CHECK(f->root == 60u && first == 60u && paired && !pts, "P%u %s: ROOT C4, first note C4, paired, no points",
                  k + 1, f->name);
        else
            CHECK(f->root == 0xFFu && !notes && pts == f->n && !other && f->bars >= 1u && f->bars <= 2u,
                  "P%u %s: a gate: no notes, no ROOT, %u CC 85 points, 1 or 2 bars", k + 1, f->name, pts);
    }
    {   /* Gate 16ths (P23, Kris 21 Dec): 2 bars; each 1/32 point, the opens LIN-shaped (tick offset 1) ramping to a
           floor of 20 .. 45, never 0; bar 1 floors 30 */
        const mv_fclip_t *f = &MV_PCLIPS[NBASS];
        mv_seq_rd_t r;
        uint32_t t, n, v, j = 0, ok = 1, lo = 127, lin = 0;
        mv_seq_rd_start(&r, f->ev, f->bytes);
        while (mv_seq_rd_next(&r, &t, &n, &v)) {
            v &= 127u;
            if ((t / 4u * 4u) % 12u) ok = 0;                          /* (each on a 1/32's grid line) */
            if (v == 127u && t % 4u == 1u) lin++;                     /* (an open ramping LIN to its floor) */
            if (v < 127u) { if (t % 4u) ok = 0; if (v < lo) lo = v; if (t < MV_SEQ_BAR && v != 30u) ok = 0; }
            j++;
        }
        CHECK(!strcmp(f->name, "GATE 16THS") && f->bars == 2u && j >= 60u && lin >= 28u && ok && lo >= 20u,
              "P23 GATE 16THS: 2 bars, %u points, %u LIN opens, floors from %u (never shut)", j, lin, lo);
    }

    /* ---- B: numbering, LOAD ---- */
    {
        uint32_t num;
        CHECK(MV_CLIP_N == 16u && MV_CLIP_ALL == MV_CLIP_N + 32u + 2u, "all clips: 16 + 32 + 2 (%u)", MV_CLIP_ALL);   /* (12 user before 16 Dec) */
        CHECK(mv_clip_tag(0, &num) == 0 && num == 1u && mv_clip_tag(MV_CLIP_N - 1u, &num) == 0 && num == MV_CLIP_N, "1..16: user clips");
        CHECK(mv_clip_tag(MV_CLIP_N, &num) == 'P' && num == 1u && mv_clip_factory(MV_CLIP_N) == &MV_PCLIPS[0], "17: P1");
        CHECK(mv_clip_tag(MV_CLIP_N + 31u, &num) == 'P' && num == 32u && mv_clip_factory(MV_CLIP_N + 31u) == &MV_PCLIPS[31], "48: P32");
        CHECK(mv_clip_tag(MV_CLIP_N + 32u, &num) == 'F' && num == 1u && mv_clip_factory(MV_CLIP_N + 32u) == &MV_FCLIPS[0], "49: F1");
        CHECK(mv_clip_tag(MV_CLIP_N + 33u, &num) == 'F' && num == 2u && !mv_clip_factory(MV_CLIP_N + 34u) &&
              !mv_clip_factory(MV_CLIP_N - 1u), "50: F2, then none");
        mv_engine_init(&e);
        mv_clip_init(&c);
        CHECK(mv_clip_load(&c, &e, MV_CLIP_N + 5u, MV_PART_LO) == MV_CLIP_OK && e.seq_lrom == MV_PCLIPS[5].ev
              && e.seq_lroot == 60u && e.seqb[MV_SQ_LENLO] == 2u, "LOAD P6 (PSY ROLL) > L: from flash, ROOT C4, 2 bars");
        CHECK(mv_clip_save(&c, &e, MV_PART_UP, MV_CLIP_N, "XXXXXX") == MV_CLIP_RO, "SAVE onto P1: read only");
    }

    /* ---- C: SEQ GATE in the engine ---- */
    {
        uint32_t nb, b, wrong = 0, chg = 0, jump = 0, slow = 0, firstok = 1;
        int32_t prev_g, pk, open_pk = 0, shut_pk = 0;
        mv_engine_init(&e);
        mv_clip_init(&c);
        CHECK(e.part[0].gate_t == 127u && e.part[0].gate_g == 32768 && e.part[1].gate_g == 32768, "init: open");
        e.patch.b[B_OSC1_WAVE] = 5; e.patch.b[B_BALANCE] = 0; e.patch.b[B_CUTOFF] = 127; e.patch.b[B_RESO] = 0;
        e.patch.b[B_AENV_A] = 0; e.patch.b[B_AENV_S] = 127; e.patch.b[B_AENV_R] = 0; e.patch.b[B_AMP_LEVEL] = 127;
        e.arp_beat = 22050u;                    /* 120 BPM: a tick 229.7 frames, a 1/32 (12 ticks) 2756 */
        e.ckb[MV_CK_GDEPTH] = 127;              /* GATE DEPTH full: the gates as written (Kris 21 Dec: 80 by default) */
        mv_engine_note_on(&e, 57, 100);         /* A3 held */
        blocks(200);
        CHECK(e.part[0].gate_g == 32768, "no gate loaded: 32768 (nothing changes)");
        {   /* the mechanism with a hard gate of its own (the old GATE 16THS: 127 / 0 each 1/32, 1 bar), in RAM */
            static mv_seq_ev_t hard[32];
            for (b = 0; b < 32u; b++) { hard[b].tick = (uint16_t)(12u * b); hard[b].note = MV_SEQ_GATE_CC; hard[b].vel = (uint8_t)(MV_SEQ_PT | (b & 1u ? 0u : 127u)); }
            e.seqb[MV_SQ_LENUP] = 1;
            mv_seq_load(&e.seq, MV_PART_UP, hard, 32, MV_SEQ_NOROOT, seq_emit, &e);
        }
        e.seq_run = 1;
        nb = 2u * 4u * 22050u / MV_CTL;          /* 2 bars */
        prev_g = e.part[0].gate_g;
        for (b = 0; b < nb; b++) {
            uint32_t want, tk;
            const uint32_t t_was = e.part[0].gate_t;
            pk = block();
            tk = e.seq.ticks ? e.seq.ticks - 1u : 0u;   /* the last tick played */
            want = (tk % MV_SEQ_BAR) / 12u & 1u ? 0u : 127u;
            if (e.part[0].gate_t != want) wrong++;
            if (e.part[0].gate_t != t_was) {
                chg++;
                /* the first block after an edge: a quarter of the way, not a jump */
                if (t_was == 127u && e.part[0].gate_g != 32768 - 32768 / 4) firstok = 0;
            }
            if (prev_g - e.part[0].gate_g > 32768 / 4 + 1 || e.part[0].gate_g - prev_g > 32768 / 4 + 1) jump++;
            prev_g = e.part[0].gate_g;
            if (e.part[0].gate_t == 0u && tk % 12u >= 8u) {   /* late in a shut 1/32: fully shut by now */
                if (e.part[0].gate_g != 0) slow++;
                if (pk > shut_pk) shut_pk = pk;
            }
            if (e.part[0].gate_t == 127u && tk % 12u >= 8u && pk > open_pk) open_pk = pk;
        }
        CHECK(wrong <= 2u, "the gate follows the clip tick for tick (%u blocks off, of %u)", wrong, nb);
        CHECK(chg >= 63u && chg <= 64u, "an edge each 1/32: %u in 2 bars (64 1/32s)", chg);
        CHECK(firstok && !jump, "edges ramp: 1/4 of the way a block (first steps ok %d, %u jumps)", firstok, jump);
        CHECK(!slow, "shut within 8 ticks of an edge (%u late)", slow);
        CHECK(open_pk > 3000 && shut_pk * 100 < open_pk, "shut is silent: peak %d shut, %d open", shut_pk, open_pk);
        e.seq_run = 0; blocks(40);
        CHECK(e.part[0].gate_t == 127u && e.part[0].gate_g == 32768, "STOP: open (%u, %d)", e.part[0].gate_t,
              e.part[0].gate_g);
        e.seq_run = 1; blocks(400);
        e.seqb[MV_SQ_MUTEUP] = 1; blocks(300);
        CHECK(e.part[0].gate_t == 127u && e.part[0].gate_g == 32768, "MUTE: open");
        e.seqb[MV_SQ_MUTEUP] = 0; blocks(300);
        for (b = 0, k = 0; b < 600u; b++) { (void)block(); k |= e.part[0].gate_t == 0u; }
        CHECK(k, "unmuted: gating again");
        e.seq_clear[0] = MV_SQC_AUTO; blocks(2);
        CHECK(e.part[0].gate_t == 127u, "CLEAR AUTO: open");
        for (b = 0, k = 0; b < 600u; b++) { (void)block(); k |= e.part[0].gate_t != 127u; }
        CHECK(!k, "cleared: no points, stays open");
        mv_engine_gate(&e, MV_PART_UP, 64u); blocks(40);
        CHECK(e.part[0].gate_t == 64u && e.part[0].gate_g == 64 * 258, "MIDI CC 85 = 64: half (%d)", e.part[0].gate_g);
        mv_engine_gate(&e, MV_PART_UP, 200u);
        CHECK(e.part[0].gate_t == 127u, "CC above 127: open");
        CHECK(e.part[1].gate_t == 127u && e.part[1].gate_g == 32768, "LOWER untouched throughout");
        e.seq_run = 0; blocks(40);
        /* the factory GATE 16THS (P23) played: it ramps (many levels between its points), never below 20 */
        CHECK(mv_clip_load(&c, &e, MV_CLIP_N + NBASS, MV_PART_UP) == MV_CLIP_OK, "LOAD P23 (GATE 16THS) > U");
        e.seq_run = 1; blocks(20);
        {
            uint32_t seen[128] = {0}, nd = 0, lo = 127;
            for (b = 0; b < 2u * 4u * 22050u / MV_CTL; b++) {
                (void)block();
                if (!seen[e.part[0].gate_t]) { seen[e.part[0].gate_t] = 1; nd++; }
                if (e.part[0].gate_t < lo) lo = e.part[0].gate_t;
            }
            CHECK(nd >= 30u && lo >= 20u, "P23 played: %u levels (ramps), lowest %u", nd, lo);
        }
        e.seq_run = 0; blocks(40);
    }

    /* ---- D: a P bass line under TRANSPOSE ---- */
    {
        static mv_seq_t s;
        uint8_t set[MV_SQ_N];
        uint32_t ons = 0, at65 = 0;
        for (k = 0; k < MV_SQ_N; k++) set[k] = MV_SQ_DEF[k];
        set[MV_SQ_LENUP] = 1; set[MV_SQ_XPOSE] = MV_SQX_UP;
        mv_seq_init(&s);
        mv_seq_load_rom(&s, MV_PART_UP, MV_PCLIPS[2].ev, MV_PCLIPS[2].bytes, MV_PCLIPS[2].n, MV_PCLIPS[2].root, cap, 0);
        CHECK(mv_seq_xpose_on(&s, set, MV_PART_UP), "P3 ROLLING 16THS: TRANSPOSE on (it has a ROOT)");
        mv_seq_transpose(&s, MV_PART_UP, 65);   /* F4: +5 (ROOT C4: C4 plays it as written), the line on F4 */
        mv_seq_start(&s); nl = 0;
        for (k = 0; k < 400u; k++) mv_seq_tick(&s, set, 22050u / MV_SEQ_PPQN + 1u, 22050u, ~0u, cap, 0);
        for (i = 0; i < nl && i < 4096u; i++) if (lg[i].vel && !(lg[i].vel & MV_SEQ_PT)) { ons++; at65 += lg[i].note == 65u; }
        CHECK(ons >= 12u && at65 == ons, "the key F4 moves it: %u of %u note-ons on F4", at65, ons);
    }

    printf("mv_pattern_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
