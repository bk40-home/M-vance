# JT-80x0's port for the Loom (mutiny.audio)

82 controls and 11 signals of JT-80x0 for the Loom's cables, checked with
[loom-port-kit](https://github.com/les-audio/loom-port-kit) 2026-12-23.3. Browser only: the FM-1's firmware is the same
with or without it (`MV_LOOM` 0).

| File | |
|---|---|
| `port/port.c`, `port/manifest.json` | the port: `web_jack`, and the names of its patch points |
| `mv_loom.c`, `shim/emscripten.h`, `build.sh` | the browser module: the simulator's platform (`sim/mv_websim.c`) behind the Loom's calls |
| `recipe.json` | the kit's recipe: copy it to `check/recipes/jt80x0.json` |
| `source.sh` | the source archive the recipe pins; `release.yml` attaches it to each release |
| `listen/` | a page to hear cables on: `python3 loom/listen/build.py MODULE.wasm OUT.html` |

## Check it
In the kit's folder (WSL, node 20+, Python 3.11+), with this repository as M-vance:

    cp M-vance/loom/recipe.json check/recipes/jt80x0.json
    node check/check.mjs M-vance/loom/port --source M-vance          # work in progress
    node check/check.mjs M-vance/loom/port                           # the release the recipe pins

## The port
- **Appended to** `loom/mv_loom.c`: it takes in `firmware/src/mvance.c` whole, so the engine, the panel and their
  setters are in reach.
- **Main loop:** `app_main` never returns, so the Loom build enters it once a pass, as the fm1-dock module does
  (`MV_APP_STEP`, `mv_build.h`).
- **Roles:** pump = UPPER's amp envelope, hit = its gate, note = its newest note, beat = the sequencer's 1/16 (MIDI start and
  clock run it). filter = UPPER's cutoff, level = its amp level, space = the reverb's level.
- **Loads:** `prog_to_engine` (PRESETS, a program change, SAVE > FACTORY) rewrites UPPER, LOWER and the performance; SAVE > INIT
  rewrites the part being edited. Each of the three parts has its own count (`mv_loom.h`).
- **Copies of the sound:** SAVE > WRITE, the snapshot the sequencer's STOP goes back to, and the settings record (REVERB, TEMPO).
  Each takes the value from before the cable.
- **Notes of the checker:** it lists controls that do not change the starting sound. That is expected where the program has
  nothing for them to act on (LFO 2 needs the mod wheel, an effect needs its level up, a time needs a depth). A reload of the
  same program is seen, as the counts show it.

## For the person patching it
- It sounds at once: play notes, or tap the keys. Program 1 is a DUAL, so UPPER and LOWER both sound; LOWER is silent in a SINGLE.
- Try: an LFO into Upper · Cutoff. The filter should sweep; unplug, and the cutoff is back where it was.
- While a cable is in, HOME shows EDITED and SAVE is lit: the sound does differ from its slot.
- A cable and the sequencer's own automation on one control: the last write wins, and STOP goes back to the program's value.
- Not in the browser: Bluetooth, key velocity, SysEx. Storage is lost on reload.
