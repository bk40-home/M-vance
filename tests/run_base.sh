#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Kris (bk40-home)
# JT-80x0 on fm1-base (app/), on this computer: fm1-kit's fk_base tests; both simulators built and every FM-1 script of
# tests/scripts played on both, screens, sound, MIDI and saved flash compared (tests/base_same.py); the USB host
# (app/tests/usb*.txt); then the tests that go through the whole app (bank, sequences, link, automation) on the fm1-base
# one (tests/base_host.py stands in for Dinghy's).
# Needs the submodules base/ and third_party/fm1-kit, and Python's numpy and Pillow.
#   sh tests/run_base.sh [script ..]        about 3 minutes; with names: those scripts only
#   JOBS=4                                  scripts played at once (default: the computer's cores)
set -e
cd "$(dirname "$0")/.."
OUT=build/base_same
SIM=app/build/host/jt80x0_host
rm -rf "$OUT" && mkdir -p "$OUT"
[ -n "$1" ] || DINGHY="$PWD/firmware" FM1_BASE="$PWD/base" sh third_party/fm1-kit/firmware/fk_base/tests/run.sh
python3 base/tools/build.py app --host > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log"; exit 1; }
cc -O2 -Wall -Wno-unused-function -DDINGHY_HOST -DMV_NV=12u -DMV_HOST_CORE1=1 -DAPP_VER='"0.0"' -Ifirmware/hal -Ifirmware/src \
    -Ifirmware/gen -o "$OUT/dinghy" tests/base_dinghy.c firmware/src/mv_dsp.c
python3 tests/base_same.py "$OUT/dinghy" "$SIM" "$OUT" "$@"
[ -z "$1" ] || exit 0
for t in usb usb_clock; do
    "$SIM" "app/tests/$t.txt" "$OUT" > "$OUT/$t.log" || { grep FAIL "$OUT/$t.log"; exit 1; }
    echo "app/tests/$t.txt: ok"
done
for t in xfer_test seq_xfer_test link_test panel_lower_test seq_auto_host_test seq_ramp_host_test; do
    FM1BASE_SIM="$SIM" python3 "tests/$t.py" "$PWD/tests/base_host.py" > "$OUT/$t.log" 2>&1 || { grep -i "fail\|error" "$OUT/$t.log"; exit 1; }
    tail -1 "$OUT/$t.log"
done
echo "run_base: all passed"
