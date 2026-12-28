/* SPDX-License-Identifier: GPL-3.0-only */
/* The Loom build has no JavaScript: the simulator's calls out go nowhere, and its yield returns at once (app_main runs
 * one pass a call, mv_build.h MV_APP_STEP). */
#pragma once
#define EMSCRIPTEN_KEEPALIVE
#define EM_JS(ret, name, args, ...) static ret name args { }
#define emscripten_sleep(ms) ((void)0)
