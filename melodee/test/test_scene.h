/* SPDX-License-Identifier: GPL-3.0-only */
/* What M2's two host tests play (test_ref.c, test_module.c): each factory program, its MULTI-FX and DELAY levels at 0,
 * a C major chord at velocity 100 for JT_T_OFF frames, then release to JT_T_FRAMES. */
#pragma once
#include <stdint.h>
#include "../../firmware/gen/mv_factory.h"

#define JT_T_NPROG MV_NPROG
#ifndef JT_T_CHUNK
#define JT_T_CHUNK 256u                          /* the reference's render calls (the FM-1's half buffer) */
#endif
#define JT_T_OFF 4096u                           /* the keys up (a multiple of JT_T_CHUNK and of Melodee's 32) */
#define JT_T_FRAMES 12288u
#define JT_T_VEL 100u
#define JT_T_LAG 32u                             /* the reference's two look-ahead limiters: 16 frames each */
#define JT_T_MFX_LEVEL 62u                       /* (mv_params.h: MV_P_MFX_LEVEL's byte) */
#define JT_T_DLY_LEVEL 66u                       /* (MV_P_DLY_LEVEL's) */
static const uint8_t JT_T_NOTE[3] = {60, 64, 67};

/* scenes: 0 .. NPROG-1 every program with its FX levels at 0 (M2's pass), NPROG .. 2 NPROG-1 every program as it is
 * (its own FX), then JT_T_SYN: one program with one FX setting each (M4's checks) */
typedef struct {
    uint8_t prog, mt, ml, dt, dtime, dfb, dl;  /* the program (0-based), MULTI-FX type / level, DELAY type / time /
                                                  feedback / level */
    uint8_t exact;                              /* 1: the module must be bit for bit (no Multi-FX line, one line = two) */
    const char *what;
} jt_t_syn_t;
static const jt_t_syn_t JT_T_SYN[] = {
    {12, 0, 0, 0, 0, 0, 0, 1, "no FX"},
    {12, 12, 100, 0, 0, 0, 0, 1, "DISTORTION 100"},
    {12, 12, 127, 3, 80, 50, 60, 1, "DISTORTION 127 + MONO SHORT 98 ms"},
    {12, 0, 0, 3, 100, 60, 80, 1, "MONO SHORT 123 ms"},
    {12, 0, 0, 4, 15, 90, 100, 1, "MONO LONG 148 ms"},
    {12, 0, 100, 0, 0, 0, 0, 0, "SUPER CHORUS SLW 100"},
    {12, 4, 100, 0, 0, 0, 0, 0, "FLANGER SLOW 100"},
    {12, 7, 127, 0, 0, 0, 0, 0, "DEEP PHASING SLW 127"},
    {12, 10, 100, 0, 0, 0, 0, 0, "FREEZE PHASE 1 100"},
    {12, 0, 100, 3, 100, 60, 80, 0, "SUPER CHORUS + MONO SHORT"},
    {12, 0, 0, 0, 100, 60, 80, 0, "PANNING L->R 492 ms"},
    {12, 0, 0, 4, 100, 60, 80, 0, "MONO LONG 984 ms"},
};
#define JT_T_NSYN (sizeof JT_T_SYN / sizeof *JT_T_SYN)
#define JT_T_NSCENE (2u * JT_T_NPROG + JT_T_NSYN)

static inline uint32_t jt_t_prog(uint32_t scene)
{
    return scene < 2u * JT_T_NPROG ? scene % JT_T_NPROG : JT_T_SYN[scene - 2u * JT_T_NPROG].prog;
}
static inline void jt_t_patch(uint8_t *b, uint32_t scene)
{
    uint32_t i, prog = jt_t_prog(scene);
    for (i = 0; i < 248u; i++) b[i] = MV_FACTORY[prog][i];
    if (scene < JT_T_NPROG) {
        b[JT_T_MFX_LEVEL] = 0;
        b[JT_T_DLY_LEVEL] = 0;
    } else if (scene >= 2u * JT_T_NPROG) {
        const jt_t_syn_t *y = &JT_T_SYN[scene - 2u * JT_T_NPROG];
        b[61] = y->mt; b[62] = y->ml; b[63] = y->dt; b[64] = y->dtime; b[65] = y->dfb; b[66] = y->dl;
    }
}
