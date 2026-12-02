/* SPDX-License-Identifier: GPL-3.0-only */
/* M2's module test: melodee/jt80x0_module.c built for the host (MOD_HOSTED), played through its callbacks as Melodee
 * plays a part (a fake host: part_mem, the part's patch, its stereo; Melodee's voices kept in a mod_part_v3). Checks:
 *   1. every factory program (test_scene.h) equals the FM-1 engine's render (test_ref.c's file, argv[1]) bit for bit,
 *      except those that play TRIANGLE (the module's table is cut to harmonic 40: M3, gen_jvtri.py), held to
 *      TRI_DB against it instead; with X-MOD (OSC2 bends OSC1's pitch, so a small change in OSC2's wave moves
 *      OSC1's phase from then on) their octave bands while the keys are down are held to TRI_BAND dB,
 *      JT_T_LAG frames earlier (the reference's two look-ahead limiters), on both sides, unless the reference's
 *      limiter had to act (the module's peak over 0.97 FS: the FM-1 limits it, Melodee's mixer follows the module;
 *      reported, not compared);
 *   2. blocks of any size (7, 25, 1, 32, 13 ..) give the same samples as blocks of 32 (the carry);
 *   3. a Melodee voice lives on until its JT note has finished (done()), and the part stays silent after;
 *   4. without host 5's stereo the part's out is the mean of L and R;
 *   5. a patch byte edited mid-note reaches the engine (CUTOFF moves the sound);
 *   7. (M4) every program as it is (its own FX): reported, and those without FX bit for bit; then single FX
 *      settings on Lead 01: DISTORTION and a MONO delay within 156 ms bit for bit (no Multi-FX line; with L = R the
 *      module's one line is the FM-1's two), the Multi-FX types within MFX_DB (the 16-bit line), the rest (Multi-FX
 *      with a delay: the echo of the mid; PANNING and taps past 156 ms: the module's MONO SHORT, 6a) reported;
 *   8. (M5) the module's sanitiser = the engine's mv_patch_sanitize on random and out-of-range patches; pget / pput
 *      round-trip every value of every MOD3_SK_CALL parameter; the schema: ids ascending and each one's byte a
 *      parameter's, every page's ids the schema's, the FIELD ranges the bytes';
 *   6. a preset picked as Melodee 2.0.0-beta.1 does it (its first JT_PRE bytes over the part's patch, the rest kept,
 *      then patch_changed NEW) leaves the whole program in the patch, whatever was there before; INIT first.
 *     melodee/test/run.sh builds and runs it */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "../jt80x0_module.c"
#include "test_scene.h"

#define TRI_DB 30.0                              /* a TRIANGLE program against the FM-1's: at least this (dB) */
#define TRI_BAND 2.5                             /* .. an X-MOD one's octave bands: within this (dB). Lead 14 / 19 are 1.9 /
                                                    1.1 dB off with the table cut to harmonic 40 and the same with it at 80
                                                    (gen_jvtri.py 80): X-MOD's divergence, not the table */
#define MFX_DB 60.0                              /* a Multi-FX type alone against the FM-1's (the 16-bit line): at least */
#define CEIL 31784                               /* the reference's limiter ceiling (mv_lim.c OL_CEIL) */
static int fails;
#define CHECK(c, ...) do { if (!(c)) { fails++; printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); \
    printf("\n"); } } while (0)

/* ---- the fake host */
static uint8_t mem[MOD3_NPART][sizeof(jt_part_t)];
static uint8_t patch[MOD3_NPART][MOD3_PATCH_MAX];
static int32_t lbuf[MOD3_CTL];
static int16_t sine[1025], tanh_t[257], dither[MOD3_DITH_N];
static uint16_t svf[128];
static mod_host_v3 host;
static mod_part_v3 part;
static mod_voice_v3 voice[MOD3_NVOICE];

static void *fake_part_mem(uint32_t k, uint32_t bytes)
{
    return k < MOD3_NPART && bytes <= sizeof mem[0] ? mem[k] : 0;
}
static uint8_t *fake_patch(const mod_part_v3 *t) { return patch[t->index]; }
static int32_t *fake_stereo(const mod_part_v3 *t) { (void)t; return lbuf; }
static const void *fake_table(uint32_t id)
{
    return id == MOD3_T_SINE ? (const void *)sine : id == MOD3_T_TANH_Q15 ? (const void *)tanh_t :
           id == MOD3_T_SVF_G ? (const void *)svf : 0;
}

/* a fresh part (its memory zero, as when it picks the synth) playing factory program prog */
static void part_reset(uint32_t prog)
{
    uint32_t k;
    memset(mem, 0, sizeof mem);
    memset(voice, 0, sizeof voice);
    memset(&part, 0, sizeof part);
    part.voices = voice;
    part.vsize = sizeof(mod_voice_v3);
    for (k = 0; k < MOD3_NVOICE; k++) voice[k].index = (uint8_t)k;
    memset(patch[0], 0, sizeof patch[0]);
    jt_t_patch(patch[0], prog);
}

/* Melodee's side of one block: keys, the part's work, voices that finished, then the part's sound */
static void keys_down(void)
{
    uint32_t k;
    for (k = 0; k < 3u; k++) {
        mod_voice_v3 *v = &voice[k];
        v->note = JT_T_NOTE[k]; v->vel = (uint8_t)JT_T_VEL; v->gate = 1; v->active = 1;
        mod_jt80x0.eng->note_on(&part, v);
    }
}
static void keys_up(void) { uint32_t k; for (k = 0; k < 3u; k++) voice[k].gate = 0; }
static uint32_t block(int32_t *l, int32_t *r, uint32_t n)
{
    int32_t out[MOD3_CTL];
    uint32_t k, live = 0, i;
    mod_jt80x0.eng->block(&part);
    for (k = 0; k < MOD3_NVOICE; k++) {
        mod_voice_v3 *v = &voice[k];
        if (v->active && !v->gate && mod_jt80x0.eng->done(&part, v)) v->active = 0;
        live += v->active;
    }
    memset(out, 0, sizeof out);
    mod_jt80x0.eng->post(&part, out, n, 0);
    for (i = 0; i < n; i++) {
        if (host.version >= 5u) { l[i] = lbuf[i]; r[i] = out[i] - lbuf[i]; }
        else { l[i] = out[i]; r[i] = out[i]; }
    }
    return live;
}
/* the scene in blocks of `sizes` (cycled), into l / r (JT_T_FRAMES each); the live voices at the end */
static uint32_t play(uint32_t prog, const uint32_t *sizes, uint32_t nsizes, int32_t *l, int32_t *r)
{
    uint32_t at = 0, s = 0, live = 0, n;
    part_reset(prog);
    keys_down();
    while (at < JT_T_FRAMES) {
        n = sizes[s++ % nsizes];
        if (at < JT_T_OFF && at + n > JT_T_OFF) n = JT_T_OFF - at;   /* (the keys go up on the frame, as the ref's) */
        if (at + n > JT_T_FRAMES) n = JT_T_FRAMES - at;
        if (at == JT_T_OFF) keys_up();
        live = block(l + at, r + at, n);
        at += n;
    }
    return live;
}

/* the levels (dB) of x's octave bands 62.5 Hz .. 16 kHz (8 bands) while the keys are down: 4 Hann windows of 2048 */
#define NBAND 8u
#define TPI 6.283185307179586
static void bands(const int32_t *x, uint32_t step, double *db)
{
    double e[NBAND] = {0}, re, im, w;
    uint32_t win, k, i, b;
    for (win = 0; win < 4u; win++) {
        const uint32_t at = 1024u + win * 512u * 1u;
        for (k = 3; k < 768u; k++) {             /* (bin k: k x 21.5 Hz) */
            re = im = 0;
            for (i = 0; i < 2048u; i++) {
                w = 0.5 - 0.5 * cos(TPI * i / 2048.0);
                re += w * x[step * (at + i)] * cos(TPI * k * i / 2048.0);
                im -= w * x[step * (at + i)] * sin(TPI * k * i / 2048.0);
            }
            b = (uint32_t)floor(log2(k * 44100.0 / 2048.0 / 62.5));
            if (b < NBAND) e[b] += re * re + im * im;
        }
    }
    for (b = 0; b < NBAND; b++) db[b] = 10.0 * log10(e[b] + 1.0);
}

/* the module (l, r) against the reference (JT_T_LAG later): frames that differ, the difference in dB (both sides),
 * and the worst octave band apart (L) */
static uint32_t cmp_ref(const int32_t *rf, const int32_t *l, const int32_t *r, double *db, double *band)
{
    double s = 0, e = 0, br[NBAND], bm[NBAND];
    uint32_t i, bad = 0, b;
    for (i = 0; i + JT_T_LAG < JT_T_FRAMES; i++) {
        double a0 = rf[2u * (i + JT_T_LAG)], a1 = rf[2u * (i + JT_T_LAG) + 1u];
        bad += l[i] != rf[2u * (i + JT_T_LAG)] || r[i] != rf[2u * (i + JT_T_LAG) + 1u];
        s += a0 * a0 + a1 * a1;
        e += (a0 - l[i]) * (a0 - l[i]) + (a1 - r[i]) * (a1 - r[i]);
    }
    *db = e > 0 ? 10.0 * log10(s / e) : 200.0;
    *band = 0;
    if (band != db) {
        bands(rf + 2u * JT_T_LAG, 2u, br);
        bands(l, 1u, bm);
        for (b = 0; b < NBAND; b++) *band = fabs(br[b] - bm[b]) > *band ? fabs(br[b] - bm[b]) : *band;
    }
    return bad;
}
static int32_t peak_of(const int32_t *l, const int32_t *r)
{
    int32_t p = 0;
    uint32_t i;
    for (i = 0; i < JT_T_FRAMES; i++) { p = abs(l[i]) > p ? abs(l[i]) : p; p = abs(r[i]) > p ? abs(r[i]) : p; }
    return p;
}

static int32_t L[JT_T_FRAMES], R[JT_T_FRAMES], L2[JT_T_FRAMES], R2[JT_T_FRAMES], ref[2u * JT_T_FRAMES];

int main(int argc, char **argv)
{
    static const uint32_t B32[] = {32}, BODD[] = {7, 25, 1, 32, 13, 32, 19, 3, 31, 16, 9};
    FILE *f;
    uint32_t prog, i, exact = 0, limited = 0, ringing = 0, ntri = 0;
    double tri_worst = 1e9;
    if (argc < 2 || !(f = fopen(argv[1], "rb"))) {
        printf("test_module: no reference file (run test_ref first)\n");
        return 1;
    }
    host.version = 6; host.size = sizeof host;
    host.table = fake_table; host.part_mem = fake_part_mem; host.patch = fake_patch; host.stereo = fake_stereo;
    host.dither = dither;
    sine[0] = 1; tanh_t[0] = 1; svf[0] = 1;
    CHECK(mod_jt80x0.bind(&host, 0) == 0, "bind refused");
    printf("test_module: jt_part_t %u B (the part's working memory), .bss here %u B of buffers\n",
           (unsigned)sizeof(jt_part_t), (unsigned)sizeof jt_buf);

    /* 1, 3: every program against the FM-1 engine */
    for (prog = 0; prog < JT_T_NPROG; prog++) {
        int32_t peak = 0;
        uint32_t live, bad = 0, first = 0;
        if (fread(ref, sizeof ref, 1, f) != 1) { CHECK(0, "reference file short at program %u", prog + 1u); break; }
        live = play(prog, B32, 1, L, R);
        for (i = 0; i < JT_T_FRAMES; i++) {      /* (the module's own peak: the reference's is after its limiter) */
            peak = abs(L[i]) > peak ? abs(L[i]) : peak;
            peak = abs(R[i]) > peak ? abs(R[i]) : peak;
        }
        for (i = 0; i + JT_T_LAG < JT_T_FRAMES; i++)
            if (L[i] != ref[2u * (i + JT_T_LAG)] || R[i] != ref[2u * (i + JT_T_LAG) + 1u]) { if (!bad++) first = i; }
        for (i = 0; i < JT_T_LAG; i++) CHECK(ref[2u * i] == 0 && ref[2u * i + 1u] == 0, "reference starts loud");
        if (MV_FACTORY[prog][30] == 6u || MV_FACTORY[prog][33] == 2u) {   /* TRIANGLE (OSC1 wave 6, OSC2 wave 2) */
            double s = 0, e = 0, db;
            for (i = 0; i + JT_T_LAG < JT_T_FRAMES; i++) {
                double a = ref[2u * (i + JT_T_LAG)], b = L[i];
                s += a * a; e += (a - b) * (a - b);
            }
            db = e > 0 ? 10.0 * log10(s / e) : 200.0;
            ntri++;
            if (MV_FACTORY[prog][22]) {          /* X-MOD: the bands */
                double br[NBAND], bm[NBAND], worst = 0;
                uint32_t b;
                bands(ref + 2u * JT_T_LAG, 2u, br);
                bands(L, 1u, bm);
                for (b = 0; b < NBAND; b++) worst = fabs(br[b] - bm[b]) > worst ? fabs(br[b] - bm[b]) : worst;
                CHECK(worst <= TRI_BAND, "program %u (%s, TRIANGLE + X-MOD): an octave band %.1f dB off", prog + 1u,
                      mod_presets_[prog + 1u].row.name, worst);
                printf("test_module: program %2u %-16s TRIANGLE + X-MOD: octave bands within %.2f dB of the FM-1's "
                       "(samples %.1f dB)\n", prog + 1u, mod_presets_[prog + 1u].row.name, worst, db);
                continue;
            }
            if (peak <= CEIL) {                  /* (the FM-1's limiter not acting: comparable) */
                tri_worst = db < tri_worst ? db : tri_worst;
                CHECK(db >= TRI_DB, "program %u (%s, TRIANGLE): %.1f dB from the FM-1's", prog + 1u,
                      mod_presets_[prog + 1u].row.name, db);
            }
            printf("test_module: program %2u %-16s TRIANGLE %5.1f dB from the FM-1's\n", prog + 1u,
                   mod_presets_[prog + 1u].row.name, db);
            continue;
        }
        if (!bad) exact++;
        else if (peak > CEIL) limited++;
        else CHECK(0, "program %u (%s): %u frames differ from the FM-1 engine, the first at %u (%d %d, ref %d %d)",
                   prog + 1u, mod_presets_[prog + 1u].row.name, bad, first, L[first], R[first],
                   ref[2u * (first + JT_T_LAG)], ref[2u * (first + JT_T_LAG) + 1u]);
        if (live) {
            ringing++;                           /* (a long release still sounding: its voices must be its own) */
            for (i = 0; i < 3u; i++) CHECK(!voice[i].active || !voice[i].gate, "a voice held after its key went up");
        } else {
            /* (TONE's shelves can settle into a +-1..2 LSB cycle after the voices end: the FM-1 engine does the
             * same, bit for bit above; anything louder with no voice is a fault) */
            CHECK(abs(L[JT_T_FRAMES - 1u]) <= 2 && abs(R[JT_T_FRAMES - 1u]) <= 2, "program %u: sound with no voice left",
                  prog + 1u);
        }
    }

    /* 7: M4, every program as it is, then the single FX settings */
    {
        uint32_t sc, nfx = 0, nex = 0;
        for (sc = JT_T_NPROG; sc < JT_T_NSCENE; sc++) {
            const uint32_t prog = jt_t_prog(sc);
            uint8_t b[248];
            double db, band;
            uint32_t bad, tri = MV_FACTORY[prog][30] == 6u || MV_FACTORY[prog][33] == 2u;
            int32_t pk;
            if (fread(ref, sizeof ref, 1, f) != 1) { CHECK(0, "reference file short at scene %u", sc); break; }
            play(sc, B32, 1, L, R);
            jt_t_patch(b, sc);
            pk = peak_of(L, R);
            bad = cmp_ref(ref, L, R, &db, &band);
            if (sc < 2u * JT_T_NPROG) {          /* a program as it is */
                const uint32_t fx = b[62] || b[66];
                if (!fx && !tri && pk <= CEIL)
                    CHECK(!bad, "program %u (%s) has no FX: %u frames differ", prog + 1u, mod_presets_[prog + 1u].row.name, bad);
                if (fx) {
                    nfx++;
                    printf("test_module: FX  %2u %-16s MFX %2u/%3u DLY %u %3u/%3u/%3u: %5.1f dB, bands within %4.2f dB%s\n",
                           prog + 1u, mod_presets_[prog + 1u].row.name, b[61], b[62], b[63], b[64], b[65], b[66], db, band,
                           pk > CEIL ? " (the FM-1 limits it)" : tri ? " (TRIANGLE)" : "");
                }
            } else {                             /* a single FX setting */
                const jt_t_syn_t *y = &JT_T_SYN[sc - 2u * JT_T_NPROG];
                const uint32_t mfx_only = y->ml && y->mt < 12u && !y->dl;
                printf("test_module: FX  %-34s %s: %5.1f dB, bands within %4.2f dB\n", y->what,
                       !bad ? "bit for bit" : "differs", db, band);
                CHECK(pk <= CEIL, "%s: over the limiter's ceiling (pick a quieter scene)", y->what);
                if (y->exact) { CHECK(!bad, "%s: %u frames differ (bit for bit expected)", y->what, bad); nex += !bad; }
                if (mfx_only) CHECK(db >= MFX_DB, "%s: %.1f dB from the FM-1's (want %.0f)", y->what, db, MFX_DB);
            }
        }
        printf("test_module: FX: %u programs use FX (reported above); %u single settings bit for bit\n", nfx, nex);
    }
    fclose(f);
    printf("test_module: %u of %u programs bit for bit as the FM-1 engine (%u passed its limiter: not compared; %u play "
           "TRIANGLE, the worst %.1f dB); %u still in their release at the end\n", exact, JT_T_NPROG, limited, ntri,
           tri_worst, ringing);
    CHECK(exact + limited + ntri == JT_T_NPROG, "programs differ");
    CHECK(exact >= JT_T_NPROG / 2u, "too few compared exactly (%u)", exact);

    /* 2: any block size = blocks of 32 */
    for (prog = 0; prog < JT_T_NPROG; prog += 9u) {
        play(prog, B32, 1, L, R);
        play(prog, BODD, sizeof BODD / sizeof *BODD, L2, R2);
        CHECK(!memcmp(L, L2, sizeof L) && !memcmp(R, R2, sizeof R), "program %u: odd block sizes change the sound",
              prog + 1u);
    }

    /* 3: a voice lives while its key is down, whatever the engine */
    part_reset(0);
    keys_down();
    for (i = 0; i < 64u; i++) block(L, R, 32);
    for (i = 0; i < 3u; i++) CHECK(!mod_jt80x0.eng->done(&part, &voice[i]), "a held voice reported done");

    /* 4: mono without host 5 */
    host.version = 4;
    play(12, B32, 1, L2, R2);
    host.version = 6;
    play(12, B32, 1, L, R);
    for (i = 0; i < JT_T_FRAMES; i++)
        if (L2[i] != ((L[i] + R[i]) >> 1)) { CHECK(0, "mono at %u: %d, want %d", i, L2[i], (L[i] + R[i]) >> 1); break; }

    /* 5: CUTOFF edited mid-note reaches the sound */
    {
        int64_t e0 = 0, e1 = 0;
        part_reset(12);
        patch[0][41] = 127;
        keys_down();
        for (i = 0; i < 32u; i++) block(L, R, 32);
        for (i = 0; i < 32u; i++) { block(L, R, 32); e0 += (int64_t)L[0] * L[0]; }
        patch[0][41] = 10;                       /* (the host writes the part's patch: an edit) */
        for (i = 0; i < 32u; i++) block(L, R, 32);
        for (i = 0; i < 32u; i++) { block(L, R, 32); e1 += (int64_t)L[0] * L[0]; }
        CHECK(((jt_part_t *)mem[0])->e.patch.b[41] == 10, "the edit did not reach the engine");
        CHECK(e1 < e0, "CUTOFF 127 -> 10 did not quieten the sound (%lld -> %lld)", (long long)e0, (long long)e1);
    }

    /* 6: the presets, as Melodee picks one: its first JT_PRE bytes copied over the part's patch, the rest kept
     * (schema.c patch_set), then the module told (MOD3_PATCH_NEW). Every preset after every other one: whole */
    CHECK(JT_NPRESETS == JT_T_NPROG + 1u, "%u presets", JT_NPRESETS);
    CHECK(!strcmp(mod_presets_[0].row.name, "INIT"), "INIT first");
    {
        uint32_t a, b, bad = 0;
        static uint8_t want[JT_T_NPROG + 1u][248];
        memcpy(want[0], MV_PATCH_INIT, 248);
        for (b = 0; b < JT_T_NPROG; b++) memcpy(want[b + 1u], MV_FACTORY[b], 248);
        for (a = 0; a <= JT_T_NPROG; a++)
            for (b = 0; b <= JT_T_NPROG; b++) {
                uint8_t p[MOD3_PATCH_MAX];
                memset(p, 0, sizeof p);
                memcpy(p, want[a], 248);                    /* (the part's patch: preset a) */
                memcpy(p, mod_presets_[b].patch, JT_PRE);   /* (preset b picked) */
                mod_jt80x0.eng->patch_changed(&part, p, MOD3_PATCH_NEW, 0xFFFFu);
                if (memcmp(p, want[b], 248) && !bad++)
                    CHECK(0, "preset %u picked after %u: not the whole program", b, a);
            }
        CHECK(!bad, "%u preset picks wrong", bad);
        printf("test_module: %u x %u preset picks whole (rows of %u bytes)\n", JT_T_NPROG + 1u, JT_T_NPROG + 1u,
               JT_PRE);
    }
    {   /* a preset picked while the module was not told (its code not in SRAM): the part's patch has INIT's bytes past
         * JT_PRE, the engine plays the preset whole all the same */
        part_reset(40);
        memcpy(patch[0], MV_PATCH_INIT, 248);
        memcpy(patch[0], mod_presets_[41].patch, JT_PRE);   /* (Pad 01, no patch_changed) */
        block(L, R, 32);
        CHECK(!memcmp(((jt_part_t *)mem[0])->e.patch.b, MV_FACTORY[40], 248), "Pad 01 without patch_changed: not whole");
        patch[0][41] = 30;                       /* (an edit after it: the edit reaches the engine, the tail stays) */
        block(L, R, 32);
        CHECK(((jt_part_t *)mem[0])->e.patch.b[41] == 30 &&
              !memcmp(((jt_part_t *)mem[0])->e.patch.b + JT_PRE, MV_FACTORY[40] + JT_PRE, 248u - JT_PRE),
              "an edit after an untold pick");
        memcpy(patch[0], MV_FACTORY[3], 248);   /* (a whole patch after it: its own bytes, all of them) */
        block(L, R, 32);
        CHECK(!memcmp(((jt_part_t *)mem[0])->e.patch.b, MV_FACTORY[3], 248), "a whole patch after an untold pick");
    }
    {   /* an edit or a sound that is no preset: left alone */
        uint8_t p[MOD3_PATCH_MAX], q[MOD3_PATCH_MAX];
        memset(p, 0, sizeof p);
        memcpy(p, MV_FACTORY[5], 248);
        p[41] ^= 1;
        memcpy(q, p, sizeof q);
        mod_jt80x0.eng->patch_changed(&part, p, MOD3_PATCH_NEW, 0xFFFFu);
        CHECK(!memcmp(p, q, sizeof p), "a patch that is no preset was changed");
        mod_jt80x0.eng->patch_changed(&part, p, MOD3_PATCH_EDIT, 41);
        CHECK(!memcmp(p, q, sizeof p), "an edit was changed");
    }

    /* 8: M5, the sanitiser, pget / pput, the schema */
    {
        uint32_t n, i, k, bad = 0, rng = 0x12345678u, calls = 0;
        for (n = 0; n < 20000u; n++) {
            mv_patch_t a;
            uint8_t b[248];
            for (i = 0; i < 248u; i++) {
                rng ^= rng << 13; rng ^= rng >> 17; rng ^= rng << 5;
                a.b[i] = n < 64u ? MV_FACTORY[n][i] : (uint8_t)(n & 1u ? rng : rng & 0x7Fu);
            }
            memcpy(b, a.b, 248);
            (void)mv_patch_sanitize(&a);
            jt_sanitize(b);
            if (memcmp(a.b, b, 248) && !bad++) CHECK(0, "sanitize differs on patch %u", n);
        }
        CHECK(!bad, "the module's sanitiser differs from mv_patch_sanitize on %u patches", bad);
        for (k = 0; k < sizeof JT_SCH_PARAM / sizeof *JT_SCH_PARAM; k++) {
            const mod_sch_param_src *q = &JT_SCH_PARAM[k];
            uint8_t b[248];
            int32_t v;
            CHECK(!k || q->id > JT_SCH_PARAM[k - 1u].id, "schema ids not ascending at %u", q->id);
            CHECK(q->id < 248u && JT_AT[q->id] < JT_NPARAM, "schema id %u is no parameter's byte", q->id);
            if (q->kind == MOD3_SK_FIELD) {
                CHECK(JT_RANGE[JT_AT[q->id]][1] == 1u && q->min == JT_RANGE[JT_AT[q->id]][2] &&
                      q->max == JT_RANGE[JT_AT[q->id]][3], "FIELD %u's range", q->id);
                continue;
            }
            memcpy(b, MV_PATCH_INIT, 248);
            for (v = q->min; v <= q->max; v++) {
                (void)mod_jt80x0.eng->pput(&part, b, q->id, v);
                calls++;
                if (mod_jt80x0.eng->pget(&part, b, q->id) != v) { CHECK(0, "pput / pget %u: %d", q->id, v); break; }
            }
            CHECK(q->def == mod_jt80x0.eng->pget(&part, MV_PATCH_INIT, q->id), "CALL %u's default", q->id);
        }
        for (k = 0; k < sizeof JT_SCH_PAGE / sizeof *JT_SCH_PAGE; k++)
            for (i = 0; i < 4u; i++) {
                uint32_t id = JT_SCH_PAGE[k].id[i], j, found = id == 0xFFFFu;
                for (j = 0; j < sizeof JT_SCH_PARAM / sizeof *JT_SCH_PARAM && !found; j++) found = JT_SCH_PARAM[j].id == id;
                CHECK(found, "page %s: id %u is no parameter", JT_SCH_PAGE[k].title, id);
            }
        printf("test_module: sanitiser = mv_patch_sanitize on 20000 patches; %u pget / pput round trips; %u parameters "
               "on %u pages\n", calls, (unsigned)(sizeof JT_SCH_PARAM / sizeof *JT_SCH_PARAM),
               (unsigned)(sizeof JT_SCH_PAGE / sizeof *JT_SCH_PAGE));
    }

    printf(fails ? "test_module: %d FAILED\n" : "test_module: all passed\n", fails);
    return fails != 0;
}
