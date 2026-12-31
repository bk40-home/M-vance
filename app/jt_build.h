/* SPDX-License-Identifier: GPL-3.0-only */
/* Copyright (C) 2026 Kris Bishop (bk40-home) */
/* the fm1-base build's switches, first in each of its units (app.c, dsp.c, fltx.c) */
#pragma once
#if defined(__has_include)
#if __has_include("build_defs.h")
#include "build_defs.h"                          /* build-base.sh's: JT_VERSION, MV_DEFS */
#endif
#endif
#ifndef MV_FM1BASE
#define MV_FM1BASE 1
#endif
#ifndef MV_NV
#define MV_NV 12u                                /* as tools/build.py's BOARD_DEFS for the FM-1 */
#endif
#ifndef MV_FLTX_APART
#define MV_FLTX_APART 1                          /* mv_fltx.c is a unit of its own (float): fltx.c */
#endif
