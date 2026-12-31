#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# JT-80x0 as a Melodee synth module (Kris 30 Nov 2026, claude/jt80x0-melodee-module-proposal-2026-11-30.md, 4a): the
# engine copied flat from firmware/ into melodee/engine/ (git-ignored: the FM-1's source stays the one source), the
# presets made from the factory bank (gen_presets.py), the schema and ranges from the parameter table (gen_schema.py),
# the host tests (test/run.sh), then the Melodee SDK's builder.
# Needs the SDK checkout (MELODEE_SDK, default ../melodee-module-sdk next to this repo) and the JieLi toolchain
# (JIELI_TOOLCHAIN, default ~/.jieli/toolchain).
#   sh melodee/build.sh          ->  melodee/jt80x0.mmod, then mod_build.py --check
#   TEST=0 sh melodee/build.sh   ->  the same without the host tests
set -e
cd "$(dirname "$0")/.."
ROOT=$(pwd)
SDK=${MELODEE_SDK:-$ROOT/../melodee-module-sdk}
[ -f "$SDK/mod_build.py" ] || { echo "melodee/build.sh: no Melodee module SDK at $SDK (set MELODEE_SDK)"; exit 1; }
M="$ROOT/melodee"
mkdir -p "$M/engine"
# the engine: what mv_dsp.c includes and the headers they need, the generated tables, and TRIANGLE's table cut to the
# module's size (melodee/jt_jvtri.h, made by gen_jvtri.py: the FM-1's mv_jvtri.h is 60 KB)
for f in firmware/src/mv_*.c firmware/src/mv_*.h firmware/gen/mv_tables.h firmware/gen/mv_rv_tables.h \
         firmware/gen/mv_params.h firmware/gen/mv_hsaw.h; do
    cp "$f" "$M/engine/"
done
cp "$M/jt_jvtri.h" "$M/engine/mv_jvtri.h"
python3 "$M/gen_presets.py"
python3 "$M/gen_schema.py"
if [ "${TEST:-1}" != 0 ]; then MELODEE_SDK="$SDK" sh "$M/test/run.sh"; fi
export JIELI_TOOLCHAIN="${JIELI_TOOLCHAIN:-$HOME/.jieli/toolchain}"
python3 "$SDK/mod_build.py" "$M/jt80x0_module.c" -o "$M/jt80x0.mmod"
python3 "$SDK/mod_build.py" --check "$M/jt80x0.mmod"
