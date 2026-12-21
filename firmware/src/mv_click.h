/* SPDX-License-Identifier: GPL-3.0-only */
/* JT-80x0 metronome (Kris 3 Dec 2026: claude/jt80x0-metro-init-local-proposal-2026-12-03.md, B1-B4, "design is good").
 *
 *   SOUND    a short decaying sine: 1.6 kHz on a bar's first beat (the accent), 1 kHz on the others; 6 ms time
 *            constant, 40 ms long. A "magic circle" oscillator (x += k y, y -= k x: exact pitch from k = 2 sin(pi f/fs),
 *            no table) whose state decays by d each frame, so the envelope is the oscillator's own. It starts at y = 0:
 *            no step at its start
 *   WHERE    added into the engine's output AFTER the output limiter (mv_engine_render's last step), so the click never
 *            pumps the limiter and never goes through the FX or the reverb; held to the Q15 range there
 *   WHEN     the engine's seq_block: a beat the sequencer's ticks cross (CLICK ON: while it runs; REC: while a track is
 *            armed and it runs), and the COUNT-IN's four beats before a REC from stopped (mv_voice.c)
 *   SETTINGS the engine's ckb[] (global, kept in flash beside the KEYS settings; the panel's SEQ 4/4 CLICK page):
 *            MV_CK_MODE OFF / REC / ON, MV_CK_LEVEL 0..127 (127: half of full scale), MV_CK_COUNT OFF / 1 BAR;
 *            MV_CK_GDEPTH 0..127 (Kris 21 Dec): SEQ GATE's depth, on this page's free slot (mv_voice.c: a gate level g is
 *            heard as 127 - GDEPTH x (127 - g) / 127; 127 the gates as written, 0 no gating)
 *
 * Header only (static inline: every build that has the engine has it, no file list to change). Integers only (the
 * engine's file is built without the FPU's flags), int64 for the oscillator's products. ISR only. RAM: 20 bytes. */
#pragma once
#include <stdint.h>

enum { MV_CK_MODE, MV_CK_LEVEL, MV_CK_COUNT, MV_CK_GDEPTH, MV_CK_N };   /* the settings (ckb[]) */
enum { MV_CKM_OFF, MV_CKM_REC, MV_CKM_ON, MV_CKM_N };            /* MV_CK_MODE */
static const uint8_t MV_CK_MIN[MV_CK_N] = {0, 0, 0, 0};
static const uint8_t MV_CK_MAX[MV_CK_N] = {MV_CKM_N - 1u, 127, 1, 127};
static const uint8_t MV_CK_DEF[MV_CK_N] = {MV_CKM_OFF, 80, 0, 80};   /* OFF: nothing changes until it is set; GATE
                                                                   DEPTH 80 (Kris 21 Dec: the gates were too strong) */
#define MV_CK_BEATS 4u                                           /* beats a bar (4/4, the sequencer's) and the COUNT-IN's */

typedef struct {
    int32_t x, y;                               /* the oscillator (Q30 of the Q15 output: y >> 15 is the sample) */
    int32_t k;                                  /* 2 sin(pi f / fs), Q30: this click's pitch */
    uint16_t left;                              /* frames still to play (0: silent) */
    uint16_t at;                                /* the frame of this render call it starts at (seq_block's block) */
    uint8_t hi;                                 /* the rate's constants: 0 44.1 kHz, 1 48 kHz */
} mv_click_t;

/* the rate's constants (44.1 kHz; 48 kHz for the VIBE FM build): k at 1 kHz / 1.6 kHz, the decay per frame (6 ms),
 * the length in frames (40 ms) */
static const int32_t MV_CK_K1[2] = {152852926, 140452151}, MV_CK_K2[2] = {244242007, 224473166};
static const int32_t MV_CK_D[2] = {1069691501, 1070020019};
static const uint16_t MV_CK_LEN[2] = {1764, 1920};

static inline void mv_click_init(mv_click_t *c, uint32_t fs)
{
    c->x = c->y = 0; c->k = 0; c->left = 0; c->at = 0;
    c->hi = (uint8_t)(fs >= 46000u);
}

/* a click from frame `at` of the current render call (a beat; accent: the bar's first), at level 0..127 */
static inline void mv_click_hit(mv_click_t *c, int accent, uint32_t level, uint32_t at)
{
    if (!level) return;
    c->k = accent ? MV_CK_K2[c->hi] : MV_CK_K1[c->hi];
    c->x = (int32_t)(level > 127u ? 127u : level) * (16384 * 32768 / 127);   /* 127: 0.5 FS (Q30 of Q15) */
    c->y = 0;
    c->left = MV_CK_LEN[c->hi];
    c->at = (uint16_t)at;
}

static inline int mv_click_ringing(const mv_click_t *c) { return c->left != 0u; }

/* the click into out (n stereo frames, L R, Q15, added and held to +-32767) from its start frame; then from frame 0 */
static inline void mv_click_add(mv_click_t *c, int32_t *out, uint32_t n)
{
    uint32_t i = c->at;
    const int64_t k = c->k, d = MV_CK_D[c->hi];
    int64_t x = c->x, y = c->y;
    for (; i < n && c->left; i++, c->left--) {
        int32_t s, *o = out + 2u * i;
        x += (k * y) >> 30;
        y -= (k * x) >> 30;
        x = (x * d) >> 30;
        y = (y * d) >> 30;
        s = (int32_t)(y >> 15);
        o[0] += s; o[1] += s;
        if (o[0] > 32767) o[0] = 32767; else if (o[0] < -32767) o[0] = -32767;
        if (o[1] > 32767) o[1] = 32767; else if (o[1] < -32767) o[1] = -32767;
    }
    c->x = (int32_t)x; c->y = (int32_t)y; c->at = 0;
}
