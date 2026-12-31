/* SPDX-License-Identifier: GPL-3.0-only */
/* M-vance DSP: the engine's parts in ONE translation unit of their own, compiled at -O2 (tools/build.py), while
 * the app and the platform (mvance.c: USB, flash, the screen) stay at -Os.
 *
 * Why apart: Dinghy builds its unity file at -Os because -O2 there (with usb.c) made USB-MIDI out babble and
 * broke updates (OberVave's finding). The DSP has no such ties: it touches no hardware and only C objects, so it
 * can take -O2 (unrolled inner loops, more in registers) without the platform seeing it. mvance.c includes only
 * the headers and calls mv_engine_* / mv_cc_apply / mv_patch_*; platform.c starts the second core
 * through mv_core1_start. DINGHY_VIBE (the VIBE FM build, vibe/jt80x0): no hardware here either, one core. */
/* The second core (Melodee's, hal/fm1_multicore.h + src/audio_worker.h; as M-Vsynth2's vs_dsp.c): CPU1 polls a mailbox
 * from RAM. Stage D0: it starts and idles; the engine does not hand it voices yet (MV_PAR_* are unused until D1).
 * The only hardware this file touches. Not on a computer, in a browser, or as an fm1-dock module (the dock's host
 * firmware owns CPU1): those are one core */
#include <stdint.h>                              /* uint32_t for the mv_core1_* accessors on every build path */
#ifdef MV_FM1BASE                              /* on fm1-base: its second core (docs/SECOND-CORE.md there), as M-Vsynth2's vs_dsp.c */
#include "plat.h"
static void (*volatile c2_fn)(void *);          /* the job, for the other core: plat_cpu2_run hands over a number only */
static void *volatile c2_ctx;
static volatile uint32_t c2_ticks, c2_wait;
static void c2_job(uint32_t arg)
{
    const uint32_t t0 = plat_ticks24();
    (void)arg;
    c2_fn(c2_ctx);
    c2_ticks += plat_ticks24() - t0;
}
static int c2_submit(void (*fn)(void *), void *ctx)
{
    if (!plat_cpu2_on()) return 0;
    c2_fn = fn; c2_ctx = ctx;
    plat_cpu2_sync();
    return plat_cpu2_run(c2_job, 0);
}
static int c2_join(void)                        /* 1: its results are in; 0: given up, the job dropped */
{
    const uint32_t t0 = plat_ticks24();
    const int ok = plat_cpu2_wait() == 0;
    c2_wait += plat_ticks24() - t0;
    return ok;
}
#define MV_PAR_SUBMIT(fn, ctx) c2_submit((fn), (ctx))
#define MV_PAR_JOIN() c2_join()
#define MV_PAR_CHECK() ((void)0)                /* (fm1-base checks each job itself) */
int mv_core1_start(uint32_t power_ok, uint32_t early) { (void)power_ok; (void)early; return plat_cpu2_set(1) == 0; }
int mv_core1_online(void) { return plat_cpu2_on(); }
uint32_t mv_core1_job_ticks(void) { return c2_ticks; }
uint32_t mv_core1_wait_ticks(void) { return c2_wait; }
#elif !defined(DINGHY_HOST) && !defined(DINGHY_WEBSIM) && !defined(DINGHY_DOCK) && !defined(DINGHY_VIBE) && \
    !defined(DINGHY_MELODEE)
#include "fm1_time.h"
#include "fm1_dual.h"
#if MELODEE_DUAL_CORE
#include "fm1_multicore.h"
#define MV_PAR_SUBMIT(fn, ctx) audio_worker_submit((fn), (ctx))   /* 1: CPU1 took the job */
#define MV_PAR_JOIN() audio_worker_join()      /* 1: its results are in; 0: CPU1 retired (one core from now) */
#define MV_PAR_CHECK() audio_worker_check()    /* between blocks: retire a CPU1 that faulted or misread */
int mv_core1_start(uint32_t power_ok, uint32_t early)   /* platform.c, at boot: 1 online */
{
    return fm1_core1_boot_allowed(power_ok, early) ? fm1_multicore_start() : 0;
}
int mv_core1_online(void);                     /* (declared in mv_voice.h; here so D0 stood alone) */
int mv_core1_online(void) { return audio_worker_online; }
#if MELODEE_AUDIO_PROFILE
uint32_t mv_core1_job_ticks(void)  { return audio_worker.job_ticks; }   /* CPU1 render time, wrapping tick sum */
uint32_t mv_core1_wait_ticks(void) { return audio_worker.wait_ticks; }  /* CPU0 time spent waiting at the join */
#else
uint32_t mv_core1_job_ticks(void)  { return 0u; }
uint32_t mv_core1_wait_ticks(void) { return 0u; }
#endif
#endif
#endif
#ifndef MV_PAR_SUBMIT
#ifndef MV_HOST_CORE1
#define MV_HOST_CORE1 0                         /* 1: report a second core (tests/run_docs.sh: the FM-1's 12-voice panel
                                                   on the host; every voice still renders on the one thread) */
#endif
int mv_core1_online(void);
int mv_core1_online(void) { return MV_HOST_CORE1; }
uint32_t mv_core1_job_ticks(void)  { return 0u; }
uint32_t mv_core1_wait_ticks(void) { return 0u; }
#endif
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
#include "mv_ramp.c"                            /* the automation's ramps (Kris 19 Dec): the main loop's CCs, and the
                                                   ISR's SEQ GATE ramps (Kris 21 Dec); every build */
#include "mv_lim.c"
#include "mv_voice.c"
#ifdef MV_RATE_RT
#include "mv_rate.c"                            /* the VIBE FM build: the rate's sets (mv_rate.h), after both rates' tables */
#endif
