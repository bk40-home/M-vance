/* SPDX-License-Identifier: GPL-3.0-only */
/* M2's module test: melodee/jt80x0_module.c built for the host (MOD_HOSTED), played through its callbacks as Melodee
 * plays a part (a fake host: part_mem, the part's patch, its stereo; Melodee's voices kept in a mod_part_v3). Checks:
 *   1. every factory program (test_scene.h) equals the FM-1 engine's render (test_ref.c's file, argv[1]) bit for bit,
 *      JT_T_LAG frames earlier (the reference's two look-ahead limiters), on both sides, unless the reference's
 *      limiter had to act (the module's peak over 0.97 FS: the FM-1 limits it, Melodee's mixer follows the module;
 *      reported, not compared);
 *   2. blocks of any size (7, 25, 1, 32, 13 ..) give the same samples as blocks of 32 (the carry);
 *   3. a Melodee voice lives on until its JT note has finished (done()), and the part stays silent after;
 *   4. without host 5's stereo the part's out is the mean of L and R;
 *   5. a patch byte edited mid-note reaches the engine (CUTOFF moves the sound);
 *   6. a preset picked as Melodee 2.0.0-beta.1 does it (its first JT_PRE bytes over the part's patch, the rest kept,
 *      then patch_changed NEW) leaves the whole program in the patch, whatever was there before; INIT first.
 *     melodee/test/run.sh builds and runs it */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../jt80x0_module.c"
#include "test_scene.h"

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

static int32_t L[JT_T_FRAMES], R[JT_T_FRAMES], L2[JT_T_FRAMES], R2[JT_T_FRAMES], ref[2u * JT_T_FRAMES];

int main(int argc, char **argv)
{
    static const uint32_t B32[] = {32}, BODD[] = {7, 25, 1, 32, 13, 32, 19, 3, 31, 16, 9};
    FILE *f;
    uint32_t prog, i, exact = 0, limited = 0, ringing = 0;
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
    fclose(f);
    printf("test_module: %u of %u programs bit for bit as the FM-1 engine (%u passed its limiter: not compared); "
           "%u still in their release at the end\n", exact, JT_T_NPROG, limited, ringing);
    CHECK(exact + limited == JT_T_NPROG, "programs differ");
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

    printf(fails ? "test_module: %d FAILED\n" : "test_module: all passed\n", fails);
    return fails != 0;
}
