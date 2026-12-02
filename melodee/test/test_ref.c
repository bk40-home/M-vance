/* SPDX-License-Identifier: GPL-3.0-only */
/* The module tests' reference: JT-80x0's engine as the FM-1 builds it, from firmware/src (MV_MELODEE 0: the FX chain,
 * the reverb and both look-ahead limiters in the render; TRIANGLE from the FM-1's whole JvTRI table), one part. Each factory program with its
 * MULTI-FX and DELAY levels at 0 (the reverb is off at init) plays a C major chord for 4096 frames, then 8192 frames of
 * release, from a fresh engine. Writes int32 L R frames to argv[1] (melodee/test/run.sh). */
#include <stdio.h>
#include <string.h>
#define DINGHY_HOST 1
#define MV_PARTS 1
#define MV_SEQ 0
#define MV_XFER 0
#define MV_DEBUG 0
#define MV_UI_KIT 0
#define MV_POOL
#include "../../firmware/src/mv_dsp.c"
#include "test_scene.h"

static mv_engine_t eng;
static int32_t buf[2u * JT_T_CHUNK];

int main(int argc, char **argv)
{
    FILE *f;
    uint32_t prog, at, k;
    if (argc < 2 || !(f = fopen(argv[1], "wb"))) {
        fprintf(stderr, "test_ref: no output file\n");
        return 1;
    }
    for (prog = 0; prog < JT_T_NSCENE; prog++) {
        memset(&eng, 0, sizeof eng);
        memset(mline, 0, sizeof mline);         /* (the FM-1's lines are statics mv_engine_init leaves: a scene's
                                                   start would hear the last one's tail) */
        memset(dline, 0, sizeof dline);
        mv_engine_init(&eng);
        jt_t_patch(eng.patch.b, prog);
        (void)mv_patch_sanitize(&eng.patch);
        for (k = 0; k < 3u; k++) mv_engine_note_on(&eng, JT_T_NOTE[k], JT_T_VEL);
        for (at = 0; at < JT_T_FRAMES; at += JT_T_CHUNK) {
            if (at == JT_T_OFF)
                for (k = 0; k < 3u; k++) mv_engine_note_off(&eng, JT_T_NOTE[k]);
            memset(buf, 0, sizeof buf);
            mv_engine_render(&eng, buf, JT_T_CHUNK);
            fwrite(buf, sizeof buf, 1, f);
        }
    }
    fclose(f);
    printf("test_ref: %u scenes x %u frames\n", (unsigned)JT_T_NSCENE, JT_T_FRAMES);
    return 0;
}
