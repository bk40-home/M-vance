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

static inline void jt_t_patch(uint8_t *b, uint32_t prog)
{
    uint32_t i;
    for (i = 0; i < 248u; i++) b[i] = MV_FACTORY[prog][i];
    b[JT_T_MFX_LEVEL] = 0;
    b[JT_T_DLY_LEVEL] = 0;
}
