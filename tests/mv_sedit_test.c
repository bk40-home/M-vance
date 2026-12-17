/* SPDX-License-Identifier: GPL-3.0-only */
/* SEQ EDIT (firmware/src/mv_sedit.c, Kris 16 Dec 2026: step 2 of claude/jt80x0-seq-update-combined-plan-2026-12-16.md):
 * a track in and back out unchanged (a note over the loop's end, points kept), the cursor's walk (each note of a step,
 * then the empty steps), the edits on the selection, a pitch never over itself, delete / undo / redo, step entry
 * (a chord, then one step on; ROOT from the first note), SLIDE, a full track.
 *   cc -std=c99 -O2 -Wall -Ifirmware/src -Ifirmware/hal -Ifirmware/gen tests/mv_sedit_test.c -o mv_sedit_test */
#include <stdio.h>
#include <string.h>
#include "mv_sedit.c"

static int fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); \
                                                  printf(__VA_ARGS__); printf("\n"); } } while (0)

static mv_sed_t s;
static mv_seq_ev_t ev[MV_SEQ_NEV], out[MV_SEQ_NEV];
static uint32_t nev;
static void put(uint32_t t, uint32_t n, uint32_t v) { ev[nev].tick = (uint16_t)t; ev[nev].note = (uint8_t)n; ev[nev].vel = (uint8_t)v; nev++; }
static int32_t find(uint32_t on, uint32_t note)
{
    uint32_t i;
    for (i = 0; i < s.nn; i++) if (s.n[i].on == on && s.n[i].note == note) return (int32_t)i;
    return -1;
}
static const mv_sed_note_t *at(uint32_t on, uint32_t note) { int32_t i = find(on, note); return i < 0 ? 0 : &s.n[i]; }
static uint32_t cur_note(void) { return s.cur < 0 ? 999u : s.n[s.cur].note; }

int main(void)
{
    const uint32_t L = 2u * MV_SEQ_BAR, G = 24u;   /* 2 bars, 1/16 */
    uint32_t i, m, ok;
    /* 1. in and out: C E G at 0 (a 1/16), D at step 4 held over the loop's end into the next bar 1, a point at 48 */
    put(0, 60, 100); put(0, 64, 90); put(0, 67, 80); put(10, 70, 0x80u | 64u);
    put(12, 62, 0);                             /* (D's off, a loop on: by tick, before its on) */
    put(24, 60, 0); put(24, 64, 0); put(24, 67, 0);
    put(96, 62, 110);
    mv_sed_load(&s, 0, ev, nev, L, G, MV_SEQ_NOROOT, 0);
    CHECK(s.nn == 4u && s.npt == 1u, "4 notes, 1 point (%u, %u)", s.nn, s.npt);
    CHECK(at(96, 62) && at(96, 62)->len == L - 96u + 12u, "D held over the loop's end: %u ticks", at(96, 62) ? at(96, 62)->len : 0u);
    CHECK(at(0, 64) && at(0, 64)->vel == 90u && at(0, 64)->len == 24u, "E: velocity and length");
    m = mv_sed_events(&s, out);
    ok = m == nev;
    for (i = 0; ok && i < m; i++) ok = out[i].tick == ev[i].tick && out[i].note == ev[i].note && out[i].vel == ev[i].vel;
    CHECK(ok, "back out exactly as it came in (%u events)", m);
    CHECK(mv_sed_root(&s) == 60u, "no ROOT: the first note's (C)");

    /* 2. the cursor: C E G at step 0, then empty steps, D at step 4 */
    CHECK(s.pos == 0u && cur_note() == 60u && mv_sed_nsel(&s) == 1u, "starts on C, it alone selected");
    mv_sed_cursor(&s, 1); CHECK(cur_note() == 64u, "K1: E");
    mv_sed_cursor(&s, 1); CHECK(cur_note() == 67u, "K1: G");
    mv_sed_cursor(&s, 1); CHECK(s.pos == G && s.cur == -1 && mv_sed_nsel(&s) == 0u, "K1: step 2, empty");
    mv_sed_cursor(&s, 3); CHECK(s.pos == 4u * G && cur_note() == 62u, "K1 x3: step 5, D");
    mv_sed_cursor(&s, -4); CHECK(s.pos == 0u && cur_note() == 67u, "back: step 1's last note, G");
    mv_sed_cursor(&s, -3); CHECK(s.pos == L - G && s.cur == -1, "back past the start: the last step");
    mv_sed_cursor(&s, 1); CHECK(s.pos == 0u && cur_note() == 60u, "on again: round to C");

    /* 3. SEL + K1, then the edits on the selection */
    mv_sed_grow(&s, 2); CHECK(mv_sed_nsel(&s) == 3u, "SEL + K1 x2: the chord selected (%u)", mv_sed_nsel(&s));
    mv_sed_pitch(&s, 2); CHECK(at(0, 62) && at(0, 66) && at(0, 69) && cur_note() == 62u, "K2 +2: D F# A, the cursor with it");
    mv_sed_vel(&s, -10); CHECK(at(0, 66)->vel == 80u && at(0, 62)->vel == 90u, "SEL + K2 -10: each its own");
    mv_sed_length(&s, 1); CHECK(at(0, 62)->len == 48u, "K4 +1: a 1/8");
    mv_sed_move(&s, 2); CHECK(at(48, 62) && at(48, 66) && s.pos == 48u, "K3 +2: two steps on, the cursor with it");
    mv_sed_move(&s, -3); CHECK(at(L - 24u, 62) && s.pos == L - 24u, "K3 -3: round the loop to the last step");
    mv_sed_move(&s, 1); CHECK(at(0, 62) && s.pos == 0u, "and back to step 1");
    /* 4. undo: back before the moves (one step for the whole gesture of one kind), undo again: redo */
    mv_sed_undo(&s); CHECK(at(0, 62) && at(0, 62)->len == 48u && s.nn == 4u, "undo: the moves gone");
    mv_sed_undo(&s); CHECK(at(0, 62), "undo again: redo");
    /* 5. a pitch never over itself on the way out: D held over the end ends where the D now at 0 starts; the moves
     * past it left its own length whole */
    CHECK(at(96, 62)->len == L - 96u + 12u, "D at step 5 kept whole in the edit (%u)", at(96, 62)->len);
    m = mv_sed_events(&s, out);
    for (i = 0, ok = 0; i < m; i++) if (out[i].note == 62u && !out[i].vel && out[i].tick == 0u) ok++;
    CHECK(ok == 1u, "out: D at step 5 ends at 0, where the next D starts");
    /* 6. delete the chord, undo */
    mv_sed_delete(&s); CHECK(s.nn == 1u && s.cur == -1, "REC: the chord deleted, the step empty");
    mv_sed_undo(&s); CHECK(s.nn == 4u, "undo: back");

    /* 7. step entry into an empty track: C E G held together, then up: a chord on step 1, the cursor on step 2 */
    mv_sed_load(&s, 1, ev, 0, L, G, MV_SEQ_NOROOT, 0);
    CHECK(s.nn == 0u && s.pos == 0u && s.cur == -1, "empty");
    mv_sed_key(&s, 60, 100, 1); mv_sed_key(&s, 64, 90, 1); mv_sed_key(&s, 67, 80, 1);
    CHECK(s.nn == 3u && mv_sed_nsel(&s) == 3u && cur_note() == 60u, "three keys: a chord, selected, the cursor on C");
    mv_sed_key(&s, 64, 0, 0); mv_sed_key(&s, 60, 0, 0);
    CHECK(s.pos == 0u, "keys still down: the cursor stays");
    mv_sed_key(&s, 67, 0, 0);
    CHECK(s.pos == G && s.cur == -1, "the last key up: one step on");
    mv_sed_key(&s, 62, 100, 1); mv_sed_key(&s, 62, 0, 0);
    CHECK(at(G, 62) && s.pos == 2u * G, "D on step 2, then step 3");
    CHECK(mv_sed_root(&s) == 60u, "ROOT: the first note");
    m = mv_sed_events(&s, out);
    CHECK(m == 8u && out[0].tick == 0u && out[0].vel && out[3].tick == 24u && out[3].vel == 0 && out[6].note == 62u,
          "out: ons at 0, then at 24 the offs before D's on");
    {   /* the order at one tick: offs, then ons */
        ok = 1;
        for (i = 1; i < m; i++) if (out[i].tick == out[i - 1u].tick && !out[i].vel && out[i - 1u].vel) ok = 0;
        CHECK(ok, "at the same tick an off never after an on");
    }
    mv_sed_undo(&s); CHECK(s.nn == 3u, "undo: the D gone (one step a chord)");

    /* 8. SLIDE: C E G at 0, D F A at a bar: the first chord to the second + 1 tick */
    nev = 0;
    put(0, 60, 100); put(0, 64, 100); put(0, 67, 100); put(96, 60, 0); put(96, 64, 0); put(96, 67, 0);
    put(384, 62, 100); put(384, 65, 100); put(384, 69, 100); put(480, 62, 0); put(480, 65, 0); put(480, 69, 0);
    mv_sed_load(&s, 0, ev, nev, L, G, 60, 0);
    mv_sed_grow(&s, 2); mv_sed_slide(&s);
    CHECK(at(0, 60)->len == 385u && at(0, 67)->len == 385u && at(384, 62)->len == 96u, "SLIDE: to 385 ticks (overlap 1)");
    m = mv_sed_events(&s, out);
    CHECK(out[3].tick == 384u && out[3].vel && out[6].tick == 385u && !out[6].vel, "D F A start before C E G end");
    mv_sed_undo(&s); CHECK(at(0, 60)->len == 96u, "undo: SLIDE gone");
    /* the same pitch next: cut where it starts on the way out (no overlap of itself) */
    mv_sed_pitch(&s, 2); mv_sed_grow(&s, 2); mv_sed_slide(&s);
    m = mv_sed_events(&s, out);
    for (i = 0, ok = 0; i < m; i++) if (out[i].note == 62u && !out[i].vel && out[i].tick == 384u) ok++;
    CHECK(at(0, 62)->len == 385u && ok == 1u, "D to D: out, cut at the next D");

    /* 9. full: 255 notes and 2 points: the next key refused */
    nev = 0;
    for (i = 0; i < 255u; i++) { put(i * 12u, 40u + i % 40u, 100); put(i * 12u + 6u, 40u + i % 40u, 0); }
    put(3000, 7, 0x80u | 1u); put(3004, 7, 0x80u | 2u);
    for (i = 1; i < nev; i++) {                 /* (by tick) */
        mv_seq_ev_t x = ev[i]; uint32_t j;
        for (j = i; j > 0u && ev[j - 1u].tick > x.tick; j--) ev[j] = ev[j - 1u];
        ev[j] = x;
    }
    mv_sed_load(&s, 0, ev, nev, 32u * MV_SEQ_BAR, G, 60, 0);
    CHECK(s.nn == 255u && s.npt == 2u, "255 notes, 2 points");
    mv_sed_cursor(&s, 1);
    mv_sed_key(&s, 100, 100, 1);
    CHECK(s.full && s.nn == 255u, "a key past 512 events: refused");
    mv_sed_key(&s, 100, 0, 0);
    {   /* SELECT ALL (SEL + F#, Kris 17 Dec): every note, the notes themselves untouched (nothing to hand back) */
        const uint32_t cv = s.cver;
        mv_sed_all(&s);
        CHECK(mv_sed_nsel(&s) == s.nn && s.cver == cv, "SELECT ALL: %u of %u, no change to hand back", mv_sed_nsel(&s), s.nn);
    }

    printf("mv_sedit_test: %d checks, %d failed\n", checks, fails);
    return fails != 0;
}
