# JT-80x0 as a Melodee synth module

The M-vance JT-80x0 engine (`firmware/src`), built unchanged as a synth module for Melodee 2.0 on the M-VAVE FM-1,
using Kerem Kilic's [melodee-module-sdk](https://github.com/keremimo/melodee-module-sdk). The plan and the decisions
behind it are in the project doc `jt80x0-melodee-module-proposal-2026-11-30.md`.

| | |
|---|---|
| Slug / name | `jt80x0` / JT-80x0 (permanent: presets and songs point at it) |
| Voices | JT's own allocation, 8 voices; Melodee's voices act as keys |
| Mode | SINGLE only (no DUAL / SPLIT) |
| Patch | the JP's 248 bytes, named by bytes 0..15 |
| Presets | INIT plus the 64 factory programs |
| Pages | every parameter the engine plays (147), on 41 pages by section; HOME = CUTOFF, RESO, OSC1 CTRL1, FILTER ENV DEPTH |
| FX | Multi-FX as on the FM-1 (Q13 line); the delay is one line, MONO SHORT up to 156 ms, whatever type the patch picks |
| Reverb, arp, sequencer | Melodee's own |

## What differs from the FM-1 firmware

- **TRIANGLE (JvTRI)** uses a 7.5 KB table (top level 40 harmonics) instead of the FM-1's 60 KB one. The 11 programs
  that use it stay above 48 dB of the FM-1's output; X-MOD programs are compared by octave band.
- **Delay:** one mono line held to 156 ms. Patches set to a stereo or longer delay play a short mono echo instead.
- **Reverb:** none in the module. Use Melodee's send.

## Build

From WSL (needs the SDK checkout beside the repo and the JieLi toolchain):

```sh
sh melodee/build.sh            # engine copy, presets, schema, host tests, jt80x0.mmod, --check
TEST=0 sh melodee/build.sh     # without the host tests
```

From Windows: run `melodee\melodee.ps1` (right-click > Run with PowerShell). It tests, builds in WSL and installs over
USB MIDI. Options: `-NoInstall`, `-NoTest`, `-NoPause`. The transcript goes to `melodee\melodee.log`.

## Generated files (committed, so the module builds without Python edits)

| File | Made by | From | In the image? |
|---|---|---|---|
| `jt_presets.h` | `gen_presets.py` | the factory bank | yes (fingerprints and preset tails, ~1 KB) |
| `jt_jvtri.h` | `gen_jvtri.py` | FM-1 `mv_jvtri.h` level 0 | yes (7.5 KB) |
| `jt_ranges.h` | `gen_schema.py` | `firmware/gen/mv_params.h` | yes (1 KB: the sanitiser and pget / pput) |
| `jt_schema.h` | `gen_schema.py` | `firmware/gen/mv_params.h` | no (host build only; the builder writes the SCHM chunk) |

Change a parameter in the YAML and the chain is `tools/gen_params.py` then `sh melodee/build.sh`.

## Tests (`test/run.sh`, run by build.sh)

- `test_ref.c` renders every scene through the FM-1 engine as built for the FM-1.
- `test_module.c` renders the same scenes through the module behind a fake host and compares:
  - programs without TRIANGLE: bit for bit (32 frames later: two look-ahead limiters);
  - TRIANGLE programs: ≥ 30 dB SNR, or octave bands within 2.5 dB for X-MOD;
  - single FX scenes: the exact ones bit for bit, the Multi-FX ones ≥ 60 dB;
  - preset picks (65 × 65), edits after a pick, odd block sizes, held voices, mono fallback;
  - the module's sanitiser against `mv_patch_sanitize` on 20,000 patches; every `pget` / `pput` value; the schema's
    ids and pages.

## Release

Copy `jt80x0.mmod` to `JT80X0-<yyyy-mm-dd>.mmod` for a release. Always install the signed build that `--check` passed.
