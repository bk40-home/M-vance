#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# JT-80x0's module for the Loom: loom/build/jt80x0.wasm. Run by the loom-port-kit's checker (its emcc stand-in);
# the recipe's make line sets APP_VER.
set -e
cd "$(dirname "$0")/.."
mkdir -p loom/build
emcc -O2 -DDINGHY_WEBSIM -DMV_LOOM=1 -DAPP_VER="\"${APP_VER:-dev}\"" -DMV_NV=12u -DMV_HOST_CORE1=1 -DMV_WT_AUD=0 \
    -Iloom/shim -Ifirmware/hal -Ifirmware/src -Ifirmware/gen \
    --no-entry -sSTANDALONE_WASM -sSTACK_SIZE=262144 -sINITIAL_MEMORY=8388608 \
    -o loom/build/jt80x0.wasm loom/mv_loom.c firmware/src/mv_dsp.c
