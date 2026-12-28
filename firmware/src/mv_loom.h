/* SPDX-License-Identifier: GPL-3.0-only */
/* The Loom build (mv_build.h MV_LOOM): what the Loom puts back when a cable comes out. While a cable holds a setting,
 * the engine has the cable's passing value; loom_held / loom_base (written by loom/port/port.c, LOOM_KEEP) keep the
 * setting as it was. Every copy of the sound (a program SAVE, the snapshot STOP goes back to, the settings record)
 * takes the kept value, and every load lets go of its part and counts itself. #included by mvance.c after eng.
 * MV_LOOM 0 (every other build): no code, the macros are the plain bytes. */
#pragma once
#if MV_LOOM
enum { LOOM_P_UP, LOOM_P_LO, LOOM_P_PF, LOOM_P_GL, LOOM_P_N };   /* the parts: what one load
                                                   rewrites. GL: the global settings, which no load does */
#define LOOM_GL_TEMPO MV_RV_N                   /* GL: the reverb's MV_RV_*, then TEMPO */
static uint32_t loom_loads[LOOM_P_N];
static uint8_t loom_held[LOOM_P_N][MV_NPARAMS], loom_base[LOOM_P_N][MV_NPARAMS];
static void loom_load(uint32_t part)
{
    uint32_t k;
    for (k = 0; k < MV_NPARAMS; k++) loom_held[part][k] = 0;
    loom_loads[part]++;
}
static const mv_patch_t *loom_patch(uint32_t part, const mv_patch_t *now)
{
    static mv_patch_t t[2];
    uint32_t k;
    t[part] = *now;
    for (k = 0; k < MV_NPARAMS; k++) if (loom_held[part][k]) mv_param_set(&t[part], k, loom_base[part][k]);
    return &t[part];
}
static const uint8_t *loom_perf(void)
{
    static uint8_t t[MV_PF_N];
    uint32_t k;
    for (k = 0; k < MV_PF_N; k++) t[k] = loom_held[LOOM_P_PF][k] ? loom_base[LOOM_P_PF][k] : eng.perf[k];
    return t;
}
#define LOOM_UP() loom_patch(LOOM_P_UP, &eng.patch)
#define LOOM_LO() loom_patch(LOOM_P_LO, &eng.lower)
#define LOOM_PF() loom_perf()
#define LOOM_RV(k) (loom_held[LOOM_P_GL][k] ? loom_base[LOOM_P_GL][k] : eng.rvb[k])
#define LOOM_TEMPO() (loom_held[LOOM_P_GL][LOOM_GL_TEMPO] ? loom_base[LOOM_P_GL][LOOM_GL_TEMPO] : eng.tempo)
#else
#define loom_load(part) ((void)0)
#define LOOM_UP() (&eng.patch)
#define LOOM_LO() (&eng.lower)
#define LOOM_PF() (eng.perf)
#define LOOM_RV(k) (eng.rvb[k])
#define LOOM_TEMPO() (eng.tempo)
#endif
