#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# M2's host tests (melodee/test/test_module.c): the FM-1 engine's reference render, then the module played through its
# callbacks against it. Needs melodee/engine/ (melodee/build.sh copies it) and the SDK (MELODEE_SDK).
#   sh melodee/test/run.sh
set -e
cd "$(dirname "$0")"
SDK=${MELODEE_SDK:-../../../melodee-module-sdk}
W="-std=c11 -O1 -Wall -Wextra -Werror -Wdouble-promotion -Wno-unused-function"
OUT=${TMPDIR:-/tmp}/jt80x0-test
mkdir -p "$OUT"
cc $W -I../../firmware/gen test_ref.c -o "$OUT/test_ref"
cc $W -DMOD_HOSTED -I"$SDK" test_module.c -o "$OUT/test_module" -lm
"$OUT/test_ref" "$OUT/ref.raw"
"$OUT/test_module" "$OUT/ref.raw"
