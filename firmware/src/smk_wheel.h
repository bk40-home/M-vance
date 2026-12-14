/* SPDX-License-Identifier: GPL-3.0-only
 * SMK-37 Pro port: Copyright (C) 2026 M. Geisler (genkigenki/makkuro)
 * (from genkigenki/sloop-fm1 smk37, as OberVave carries it) */
/* The SMK-37 Pro's pitch wheel as a bend (dinghy.c: smk_pw_bend on fm1_in.wheel[0]):
 * raw ADC reading -> 1/4096 semitone, +-SMK_PW_ST semitones. Self-calibrating: the rest (centre) is the first
 * reading, the range grows to what the wheel has reached, a dead band of SMK_PW_DEAD around the centre.
 * While the wheel rests in the dead band the centre follows a slow drift, at most one step per SMK_PW_DRIFT_MS
 * (in time, not in calls: the main loop calls this thousands of times a second, and a centre that moves that
 * fast is dragged along by a slow touch of the wheel; the spring then brings the wheel back to its real rest,
 * outside the dragged dead band, and a bend stays on whatever track is selected). No hardware here: the host
 * tests (tests/smk_wheel_test.c) run it. The mod wheel (smk_mw_value) and SMK_WHEEL_SETTLE are at the end. */
#pragma once
#include <stdint.h>

#define SMK_PW_ST 2               /* +- semitones at the end of the travel */
#define SMK_PW_DEAD 12            /* raw counts around the centre: no bend */
#define SMK_PW_SPAN0 80           /* the range assumed until the wheel goes further */
#define SMK_PW_DRIFT_MS 250u      /* the centre follows a resting wheel by one count per this */

typedef struct {
    int32_t pc, plo, phi;         /* centre, lowest and highest reading seen (pc 0: not calibrated yet) */
    uint32_t drift_ms;            /* when the centre last moved (or the wheel left the dead band) */
} smk_pw_t;

static int32_t smk_pw_bend(smk_pw_t *w, int32_t p, uint32_t now_ms)
{
    int32_t d, b, up, dn;
    if (!w->pc) {
        w->pc = p ? p : 1;
        w->plo = p - SMK_PW_SPAN0;
        w->phi = p + SMK_PW_SPAN0;
        w->drift_ms = now_ms;
    }
    if (p < w->plo)
        w->plo = p;
    if (p > w->phi)
        w->phi = p;
    d = p - w->pc;
    if (d > -SMK_PW_DEAD && d < SMK_PW_DEAD) {
        if (now_ms - w->drift_ms >= SMK_PW_DRIFT_MS) {   /* resting: the centre follows a slow drift */
            w->pc += d > 0 ? 1 : d < 0 ? -1 : 0;
            w->drift_ms = now_ms;
        }
        return 0;
    }
    w->drift_ms = now_ms;                                /* (bent: the drift waits until it rests again) */
    up = w->phi - w->pc - SMK_PW_DEAD;
    dn = w->pc - w->plo - SMK_PW_DEAD;
    b = d > 0 ? (d - SMK_PW_DEAD) * (SMK_PW_ST * 4096) / (up > 1 ? up : 1)
              : (d + SMK_PW_DEAD) * (SMK_PW_ST * 4096) / (dn > 1 ? dn : 1);
    return b < -SMK_PW_ST * 4096 ? -SMK_PW_ST * 4096 : b > SMK_PW_ST * 4096 ? SMK_PW_ST * 4096 : b;
}

/* ---- the mod wheel (fm1_in.wheel[1]) as 0..127, and when the wheels may be read (bk40-home/M-Vsynth2 #15) */
/* The mod wheel has no spring, so it can sit anywhere at power-up and its raw end-stops differ from unit to unit
 * (a unit at rest has read 620, not 0). Self-calibrating, as the pitch wheel:
 *  - the first reading is taken as the bottom (the usual place to leave it), so a wheel left down reads 0 at once;
 *  - the bottom follows any lower reading, the top is the highest reading seen, but at least SMK_MW_SPAN0 above the
 *    bottom until the wheel has gone further;
 *  - SMK_MW_DEAD counts at each end still read 0 / 127, so both ends are always reachable;
 *  - a new value needs SMK_MW_HYST counts of travel since the last one (the ADC's last-bit jitter), except 0 and 127.
 * Left anywhere else at power-up, the wheel reads 0 there and self-heals after one trip to the bottom: it never comes
 * up with vibrato on. */
#define SMK_MW_SPAN0 256          /* raw counts assumed between bottom and top until the wheel goes further */
#define SMK_MW_DEAD 8             /* raw counts at each end that read 0 / 127 */
#define SMK_MW_HYST 3             /* raw counts of travel before the value changes (not needed for 0 and 127) */
#define SMK_WHEEL_SETTLE 1000u    /* fm1_in.frames before the wheels are read: the HAL's /4 IIR starts at 0 and
                                     climbs to the wheel; a first reading taken on the way up would calibrate wrong
                                     (~1.6 s at ~625 frames a second; the host counts one a ms) */

typedef struct {
    int32_t lo, hs;               /* lowest reading (the bottom), highest reading seen */
    int32_t pr, out;              /* the reading that set the value, the value 0..127 */
    uint8_t ok;                   /* calibrated (the first reading taken) */
} smk_mw_t;

static int32_t smk_mw_value(smk_mw_t *w, int32_t p)
{
    int32_t hi, span, v;
    if (!w->ok) {
        w->ok = 1;
        w->lo = w->hs = w->pr = p;
        w->out = 0;
        return 0;
    }
    if (p < w->lo)
        w->lo = p;
    if (p > w->hs)
        w->hs = p;
    hi = w->hs > w->lo + SMK_MW_SPAN0 ? w->hs : w->lo + SMK_MW_SPAN0;
    span = hi - w->lo - 2 * SMK_MW_DEAD;
    if (span < 1)
        span = 1;
    v = ((p - w->lo - SMK_MW_DEAD) * 127 + span / 2) / span;
    v = v < 0 ? 0 : v > 127 ? 127 : v;
    if (v != w->out && (p - w->pr >= SMK_MW_HYST || w->pr - p >= SMK_MW_HYST || v == 0 || v == 127)) {
        w->out = v;
        w->pr = p;
    }
    return w->out;
}
