/* SPDX-License-Identifier: GPL-3.0-only (from genkigenki/sloop-fm1 smk37; OberVave: SMK_PW_ST 2) */
/* SMK-37 Pro pitch wheel (firmware/src/smk_wheel.h): the bend is back to 0 once the wheel rests again, however
 * it was moved. v0.1 moved the centre by one count every 200 calls; the main loop calls it some 10 000 to
 * 50 000 times a second, so a slow touch dragged the centre along, the spring brought the wheel back outside
 * the dragged dead band and a bend of several semitones stayed on, on whichever synth track was selected:
 * switching tracks took it off one track and put it on the next ("track 1 transposes when I change track"). */
#include <stdio.h>
#include "../firmware/src/smk_wheel.h"
static int fails;
static void check(int ok, const char *what) { printf("smk_wheel: %-66s %s\n", what, ok ? "ok" : "FAIL"); fails += !ok; }

/* v0.1 (main.c smk_wheels before the fix): the centre's drift counted in calls */
typedef struct { int32_t pc, plo, phi, rest; } old_t;
static int32_t old_bend(old_t *w, int32_t p)
{
    int32_t d, b;
    if (!w->pc) {
        w->pc = p;
        w->plo = p - SMK_PW_SPAN0;
        w->phi = p + SMK_PW_SPAN0;
    }
    if (p < w->plo) w->plo = p;
    if (p > w->phi) w->phi = p;
    d = p - w->pc;
    if (d > -SMK_PW_DEAD && d < SMK_PW_DEAD) {
        b = 0;
        if (++w->rest > 200) {
            w->pc += d > 0 ? 1 : d < 0 ? -1 : 0;
            w->rest = 0;
        }
    } else {
        w->rest = 0;
        b = d > 0 ? (d - SMK_PW_DEAD) * (SMK_PW_ST * 4096) / (w->phi - w->pc - SMK_PW_DEAD > 1 ? w->phi - w->pc - SMK_PW_DEAD : 1)
                  : (d + SMK_PW_DEAD) * (SMK_PW_ST * 4096) / (w->pc - w->plo - SMK_PW_DEAD > 1 ? w->pc - w->plo - SMK_PW_DEAD : 1);
        b = b < -SMK_PW_ST * 4096 ? -SMK_PW_ST * 4096 : b > SMK_PW_ST * 4096 ? SMK_PW_ST * 4096 : b;
    }
    return b;
}

#define CALLS_PER_MS 20           /* main loop: ui_input() + smk_wheels() some 20 000 times a second */
#define REST 540
static uint32_t now;
static smk_pw_t nw;
static old_t ow;
static int32_t nb, ob;
/* move the wheel linearly from a to b over ms milliseconds (the ADC's /4 IIR: a reading every 2.4 ms) */
static void move(int32_t a, int32_t b, uint32_t ms)
{
    uint32_t t, c;
    int32_t f = a;
    for (t = 0; t < ms; t++, now++) {
        int32_t raw = ms ? a + (b - a) * (int32_t)t / (int32_t)ms : b;
        if (t % 2u == 0u)
            f += (raw - f) / 4;
        for (c = 0; c < CALLS_PER_MS; c++) {
            nb = smk_pw_bend(&nw, f, now);
            ob = old_bend(&ow, f);
        }
    }
}
static void reset(void)
{
    smk_pw_t z = {0};
    old_t zo = {0};
    nw = z;
    ow = zo;
    now = 1000;
    move(REST, REST, 500);                      /* calibrated at rest */
}

/* the mod wheel (smk_mw_value, issue #15): reads its range as it goes, never comes up with vibrato on */
static int32_t mw_run(smk_mw_t *w, int32_t a, int32_t b, int32_t steps)   /* a to b in steps readings */
{
    int32_t i, v = 0;
    for (i = 0; i <= steps; i++)
        v = smk_mw_value(w, a + (b - a) * i / (steps ? steps : 1));
    return v;
}
static void mod_wheel(void)
{
    smk_mw_t w = {0};
    int32_t v, i, changes, last;
    check(smk_mw_value(&w, 620) == 0, "mod: left at the bottom at power-up (620): 0");
    check(mw_run(&w, 620, 1000, 200) == 127, "mod: up to the top (1000): 127");
    v = mw_run(&w, 1000, 810, 50);
    check(v > 55 && v < 70, "mod: half way (810 of 620..1000): about 64");
    check(mw_run(&w, 810, 620, 50) == 0, "mod: back to the bottom: 0");
    for (i = 0, changes = 0, last = mw_run(&w, 620, 810, 50); i < 1000; i++) {   /* the ADC's last bits */
        v = smk_mw_value(&w, 810 + (i % 5) - 2);
        changes += v != last;
        last = v;
    }
    check(changes == 0, "mod: +-2 counts of jitter at rest: no new values");
    check(mw_run(&w, 810, 1000 - SMK_MW_DEAD + 2, 30) == 127, "mod: within SMK_MW_DEAD of the top: 127");
    check(mw_run(&w, 1000, 620 + SMK_MW_DEAD - 2, 30) == 0, "mod: within SMK_MW_DEAD of the bottom: 0");
    for (i = 620, changes = 0, last = 0; i <= 1000; i++) {
        v = smk_mw_value(&w, i);
        changes += v != last;
        last = v;
    }
    check(changes >= 100, "mod: a slow sweep steps through (nearly) every value");

    {
        smk_mw_t t = {0};                       /* left at the top at power-up: 0 there, right after a trip down */
        check(smk_mw_value(&t, 1000) == 0, "mod: left at the top at power-up: 0 (no vibrato at power-up)");
        check(mw_run(&t, 1000, 620, 100) == 0, "mod: ... down to the bottom: 0");
        check(mw_run(&t, 620, 1000, 100) == 127, "mod: ... and up again: 127 at the top");
    }
    {
        smk_mw_t f = {0};                       /* a unit with the full ADC range: learnt as it goes */
        (void)smk_mw_value(&f, 3);
        check(mw_run(&f, 3, 1020, 300) == 127 && mw_run(&f, 1020, 3, 300) == 0, "mod: a 3..1020 wheel: 0..127");
        v = mw_run(&f, 3, 512, 100);
        check(v > 58 && v < 70, "mod: ... its middle: about 64");
    }
}

int main(void)
{
    char b[96];
    reset();
    check(nb == 0 && ob == 0, "at rest: no bend");
    move(REST, REST + 100, 60);                 /* a quick bend to the top */
    move(REST + 100, REST + 100, 200);
    check(nb == SMK_PW_ST * 4096, "a quick bend to the top: +SMK_PW_ST semitones (OberVave: 2)");
    move(REST + 100, REST, 40);                 /* the spring */
    move(REST, REST, 1000);
    check(nb == 0, "let go: back to 0");

    reset();                                    /* the report: a slow touch of the wheel, then the spring */
    move(REST, REST + 60, 1500);
    move(REST + 60, REST + 60, 300);
    move(REST + 60, REST, 40);
    move(REST, REST, 3000);
    snprintf(b, sizeof b, "v0.1: a slow touch leaves a bend at rest (%d/4096 st)", (int)ob);
    check(ob != 0, b);                          /* (shows the fault: the old algorithm sticks) */
    check(nb == 0, "fixed: a slow touch, then let go: back to 0");

    reset();                                    /* very slow, in both directions */
    move(REST, REST - 70, 4000);
    move(REST - 70, REST, 30);
    move(REST, REST, 2000);
    check(nb == 0, "fixed: a very slow bend down, then let go: back to 0");

    reset();                                    /* a held bend stays */
    move(REST, REST + 50, 100);
    move(REST + 50, REST + 50, 5000);
    check(nb > 0, "fixed: a bend held for 5 s stays");
    move(REST + 50, REST, 40);
    move(REST, REST, 1000);
    check(nb == 0, "fixed: ... and goes when let go");

    reset();                                    /* the rest drifts (temperature, supply): followed */
    move(REST, REST + 8, 20000);
    move(REST + 8, REST + 8, 5000);
    move(REST + 8, REST + 20, 60000);
    move(REST + 20, REST + 20, 5000);
    check(nb == 0 && nw.pc >= REST + 15, "fixed: a slow drift of the rest is followed (no bend)");

    mod_wheel();
    printf("smk_wheel: %s\n", fails ? "FAILED" : "all ok");
    return fails != 0;
}
