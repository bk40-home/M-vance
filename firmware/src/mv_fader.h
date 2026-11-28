/* SPDX-License-Identifier: GPL-3.0-only */
/* The SMK-37's four faders as parameter controls (Kris 28 Nov: claude/smk37-bt-faders-pads-plan-2026-11-28.md,
 * M-vance issue #6). Pure logic, no hardware: the banks' defaults, the assignment encoding, and pickup.
 *
 *   banks      MV_FD_NB banks of 4 faders: PERF, F-ENV, A-ENV, MIX, FX. FADER BANK steps them (mvance.c); the
 *              FADERS page (GLO) assigns a fader of the bank shown to any parameter on the pages (mv_ui.c)
 *   stored     one byte a fader, kept in the settings: 0 the bank's default, MV_FD_EMPTY nothing, 1..247 a patch
 *              byte, MV_FD_RV + k the reverb's setting k. A record from before the faders has 0s: the defaults
 *   pickup     a fader acts once it reaches the parameter's value (or passes it), as the knobs never jump: a bank
 *              change, a program change or a knob / MIDI edit of the parameter lets it go again
 *
 * Values here are 0..127 positions (mv_ui.c scales a parameter's own range to them). Header-only, static: the
 * unity build includes it once (mv_ui.c), the unit test (tests/mv_fader_test.c) on its own. */
#pragma once
#include <stdint.h>

#define MV_FD_NB 5u                     /* banks */
#define MV_FD_EMPTY 0xFFu               /* a fader assigned to nothing */
#define MV_FD_RV 248u                   /* the reverb's settings: MV_FD_RV + MV_RV_* (248..254) */
#define MV_FD_NEAR 2u                   /* a fader this close to the value picks it up at once */

static const char *const MV_FD_NAME[MV_FD_NB] = {"PERF", "F-ENV", "A-ENV", "MIX", "FX"};
/* the defaults, in the stored encoding (patch bytes: mv_params.h; REVERB LEVEL is the reverb's setting 0) */
static const uint8_t MV_FD_DEF[MV_FD_NB][4] = {
    {41, 42, 54, 57},                   /* PERF: CUTOFF, RESO, AMP ATTACK, AMP RELEASE */
    {47, 48, 49, 50},                   /* F-ENV: ATTACK DECAY SUSTAIN RELEASE */
    {54, 55, 56, 57},                   /* A-ENV: ATTACK DECAY SUSTAIN RELEASE */
    {23, 22, 31, 37},                   /* MIX: OSC BALANCE, X-MOD, OSC 1 CTRL 1, OSC 2 CTRL 1 */
    {62, 66, 65, MV_FD_RV + 0u},        /* FX: MULTI-FX LEVEL, DELAY LEVEL, DELAY FEEDBACK, REVERB LEVEL */
};

/* a stored byte as assigned (fad: MV_FD_NB x 4, bank-major): the bank's default for 0 */
static inline uint32_t mv_fd_code(const uint8_t *fad, uint32_t bank, uint32_t f)
{
    const uint8_t c = fad[(bank % MV_FD_NB) * 4u + (f & 3u)];
    return c ? c : MV_FD_DEF[bank % MV_FD_NB][f & 3u];
}

typedef struct {
    uint8_t pos[4];                     /* each fader's last position (0xFF: none read yet) */
    uint8_t set[4];                     /* what this fader last set the parameter to (0..127) */
    uint8_t picked;                     /* bit f: fader f has the parameter */
} mv_fader_t;

static inline void mv_fader_init(mv_fader_t *s)
{
    uint32_t f;
    for (f = 0; f < 4u; f++) { s->pos[f] = 0xFFu; s->set[f] = 0; }
    s->picked = 0;
}

static inline void mv_fader_drop(mv_fader_t *s) { s->picked = 0; }   /* every fader lets go (a bank change) */

/* fader f now at pos (0..127), the parameter at cur (0..127): 1 = set the parameter to pos. Picked, it follows
 * pos, unless the parameter moved away from what it last set (a knob, MIDI, another program): then it lets go.
 * Not picked, it picks up when it is within MV_FD_NEAR of cur or has passed it since its last position */
static inline int mv_fader_step(mv_fader_t *s, uint32_t f, uint32_t pos, uint32_t cur)
{
    const uint32_t bit = 1u << (f & 3u), was = s->pos[f & 3u];
    f &= 3u;
    if ((s->picked & bit) && cur != s->set[f]) s->picked &= (uint8_t)~bit;
    s->pos[f] = (uint8_t)pos;
    if (!(s->picked & bit)) {
        const uint32_t d = pos > cur ? pos - cur : cur - pos;
        const int crossed = was != 0xFFu && ((was <= cur && cur <= pos) || (pos <= cur && cur <= was));
        if (d <= MV_FD_NEAR || crossed) s->picked |= (uint8_t)bit;
        else return 0;
    }
    return pos != cur;
}

/* after a set: what the parameter reads now (0..127; a parameter with few steps lands on the nearest one) */
static inline void mv_fader_did(mv_fader_t *s, uint32_t f, uint32_t now) { s->set[f & 3u] = (uint8_t)now; }
