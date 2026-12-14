# Patch Lab (tools/lab)

A librarian and, later, a text-to-patch generator for JP-8000 / JP-8080 sound sets.
Plan: `patch-lab/patch-lab-proposal-2026-12-09.md` (project docs). This folder holds the code only.

**The sound sets never go in the repo.** Put them, and everything made from them, under `.lab/` at the repo
root. `.gitignore` excludes that folder.

## Phase 0: inventory

```
python tools/lab/inventory.py .lab/corpus/Soundsets --out .lab/inventory
```

This reads every file under the folder: `.syx`, `.mid`, `.j8k`, WinJPLib `.pat` / `.pfm`, and `.zip` archives.
`.rar` archives are read too if `pip install rarfile` is done and 7-Zip, UnRAR or unar is on the PATH. It writes
four files to `.lab/inventory/`:

- `report.md`: totals, problems, the sounds found only in each source set, and the redundant files
- `files.csv`, `patches.csv`, `perfs.csv`: one row per file, patch and performance

It only reads: nothing in the folder is changed or deleted.

## Check the reader against the firmware

```
python tools/gen_params.py && python tools/gen_tables.py
cc -std=c99 -O2 -Ifirmware/src -Ifirmware/gen tools/mid2bank.c -o build/mid2bank
python tools/lab/test_phase0.py .lab/corpus/Soundsets
```

For every `.syx` and `.mid` on disk, this compares the bytes `jp_corpus.py` reads with what `tools/mid2bank.c`
reads. `mid2bank` parses with the firmware's own `mv_sysex_parse`. The script exits 0 when every difference is
explained.

## Tidy a working copy (prune)

```
python tools/lab/prune.py .lab/corpus/Soundsets            # dry run: what it would do
python tools/lab/prune.py .lab/corpus/Soundsets --apply    # unpack archives, remove what adds nothing
```

Only run this on a copy; keep the original elsewhere. Every action is logged to `.lab/corpus/prune-log.csv`. A
file is kept only if it adds a sound or a performance that no better-ranked file has.

## Database and duplicates (WP1 + WP2)

```
python tools/lab/store.py .lab/corpus/Soundsets             # .lab/lab.db, .lab/reports/duplicates.md / .csv
python tools/lab/test_wp1.py .lab/corpus/Soundsets          # counts, hashes, .syx round trip, best copies
python tools/lab/test_wp2.py .lab/corpus/Soundsets          # the dead-parameter rules, by rendering (about 2 min)
```

## Render and describe (WP3)

```
python tools/lab/describe.py                  # .lab/takes.db and .lab/reports/sounds.md (about 12 min on 2 cores)
python tools/lab/test_wp3.py                  # coverage, repeatability, the descriptions follow the bytes
```

`describe.py` only renders the sounds `takes.db` doesn't have yet, so later runs are quick. If the engine
sources or the description change, it stops and asks for `--refresh`.

## Families (WP5)

```
python tools/lab/families.py [--k 8]          # family table in lab.db; .lab/reports/families.md / .csv
python tools/lab/test_wp5.py [--k 8]          # rule, trees, completeness, roots, audio check
```

Run it again after every `store.py`, because a rebuild drops the family table. `.lab/factory.txt` lists the
files that hold factory patches (written with a default on the first run). A factory sound is chosen as its
family's root first, so edit the list and run `families.py` again.

## Gate 1 review (WP6)

```
python tools/lab/review.py [--families 10]    # .lab/review/: review.html, audio/, banks/, unique/
python tools/lab/test_wp6.py                  # the web library's parser reads every bank; the page is complete
```

Open `.lab/review/review.html` in a browser. Play each sound, give a verdict on each card, then use **Download
verdicts** and send the JSON file back. Every bank (`banks/*.syx`, and the clean export `unique/*.syx` with its
`index.csv`) opens in the web library (`docs/library.html`, Open…) for auditioning on the FM-1. `test_wp6.py`
needs Node.

## Labels (G0)

```
python tools/lab/tags.py                      # name and rule tags into lab.db
python tools/lab/label.py                     # .lab/label/label.html: 200 sounds for Kris to correct
python tools/lab/label.py --score g0-labels.json     # each source against Kris: .lab/reports/labels.md
python tools/lab/test_g0.py                   # names, rules, CLAP plumbing (stub), page, scoring
```

CLAP runs in WSL, where its model can be downloaded and loaded, from a virtual environment (Ubuntu 24.04 refuses
pip installs into the system Python). The setup is at the top of `embed.py`.

```
~/venvs/patchlab/bin/python tools/lab/embed.py           # every sound (about 20-40 min on CPU), then the clap tags
~/venvs/patchlab/bin/python tools/lab/embed.py --query "dark evolving pad"      # text search
```

`test_wp2.py`, `describe.py` and `test_wp3.py` build the M-vance host engine. That needs the `third_party/fm1-kit` submodule
(`git submodule update --init third_party/fm1-kit`) and the generated headers.

## Probes trained on the labels (C1)

Zero-shot CLAP is weak on synth words, so a small classifier per tag is trained on Kris's labels, using CLAP's audio
embedding, the WP3 descriptors and the masked bytes. Scored by nested cross-validation; adopted only where it adds recall
over the rules. Needs numpy and scipy only (no torch): runs in any Python, after `embed.py`.

```
python tools/lab/probe.py                     # report: .lab/reports/probe.md, adopted tags in probe-tags.json
python tools/lab/probe.py --write             # ... and .lab/models/probe.npz, tag rows with source "probe"
python tools/lab/test_probe.py                # synthetic checks
```

## Text search (G1)

A description in, the best existing sounds out: one per family, filtered by category / effects / voice words, ranked by
CLAP plus a bonus per matching tag. Needs the CLAP text encoder (WSL venv). Run tags.py, embed.py and probe.py --write
first.

```
~/venvs/patchlab/bin/python tools/lab/search.py "dark evolving pad with slow chorus"
~/venvs/patchlab/bin/python tools/lab/search.py "fat mono bass with glide, no delay" -n 8
python tools/lab/test_g1.py .lab              # parser, filters, ranking; then the whole path with a stub encoder
```

Results go to `.lab/search/<query>/`: `results.html` (players), `results.syx` (the results as one bank),
`audio/`, `results.json`.

## Generate new versions (G2)

Search by synthesis: the top G1 results are the starting points; CMA-ES moves a few of their continuous settings
until CLAP hears the description better. Since G2b: pitch never moves; only the (at most 6) settings the description's
words point to move (filter and tone if none do); a result is kept only if it clearly beats its start and still does
at notes 48 and 72, otherwise the start is returned as "no better version". About 30 s per start on a laptop CPU. Needs `cma` in the venv (`~/venvs/patchlab/bin/pip install cma`).

```
~/venvs/patchlab/bin/python tools/lab/generate.py "dark evolving pad with slow chorus"      # 4 starts, 150 renders each
python tools/lab/test_g2.py .lab              # knobs, mapping, names; then a short run with a stub encoder
```

Each result is paired with its start; the bank holds start, result, start, result.

## Learned generator (G3)

A small transformer over the patch's 72 one-byte parameters, trained to fill in hidden parameters given a CLAP
embedding of the sound (masked-parameter modelling). At run time the condition is the CLAP embedding of a description.

```
python tools/lab/g3data.py                                    # G3-0: .lab/g3/dataset.npz (5,885 sounds, split by family)
~/venvs/patchlab/bin/python tools/lab/test_g3.py .lab         # checks on synthetic data + the real set (a few minutes)
~/venvs/patchlab/bin/python tools/lab/g3train.py              # G3-1: .lab/models/g3.pt and .lab/g3/train.md (1-3 h, CPU)
```

`train.md` ends with three checks against a baseline (each parameter guessed from its own histogram). The model kept
is the one best at generating every parameter from the condition alone. Ctrl+C during training keeps the best so far.

Creating patches (G3-2): 64 candidates from the model, built on INIT, filtered by the description's hard words and
for copies (at least 6 live settings away from any library patch), rendered, scored by CLAP and the tags; the best n
kept, each with its nearest library patch named. On the page: Mode "Create new patches (G3)" (on once the model
loads), or:

```
~/venvs/patchlab/bin/python tools/lab/g3gen.py "dark evolving pad with slow chorus" -n 8
python tools/lab/test_g3gen.py
```

## Controls (design refresh, 10 Dec)

A description is read into controls the page shows for editing (`controls.py`):
- **category**;
- **sliders** for eight measured attributes (brightness, attack, decay, sustain, release, movement, wobble, width),
  each a corpus percentile 0..1, used only when ticked;
- **switches** (mono, glide, supersaw, unison, chorus, flanger, phaser, delay): either / on / off.

Search ranks the library by how close each sound's measured attributes are to the sliders (plus CLAP's cosine to the
text, lighter). Create pins the switches while sampling (so "mono with glide, no delay" always holds) and ranks the
renders the same way. Each result shows its measured value against each ticked slider.

```
python tools/lab/test_controls.py             # parsing, switch constraints, percentiles, the sampler's allow
```

## Words, ratings and taste (step 2, V1 + V2)

- **Vocabulary** (`vocab.py`): about 250 built-in words and phrases ("lush", "airy", "punchy", "hoover", "cinematic",
  ...) each set part of the controls. The page shows the words it read (your own outlined) and the ones it did not
  know (dashed): set the controls the way you mean it and **Save word**; your words live in `.lab/words.json` and
  win over built-in ones.
- **Ratings** (`feedback.py`): 👍 / 👎 under each Search or Create result, and **nudge** (brighter, darker, more or less
  movement, longer, shorter, wider, narrower, softer or harder attack). Kept in `.lab/feedback.db`.
- **Nudges teach words**: each nudge moves the description's words that set that attribute by 5 (saved as your
  words), so "lush" comes to mean what you mean by it.
- **Taste**: from 12 ratings (3 of each kind) a small model learns what you like (measured attributes, distance to
  the sliders, the CLAP sound). It reports how many unseen ratings it predicts against plain guessing, and reranks
  only when it beats guessing.

```
python tools/lab/test_feedback.py             # vocabulary, store, word tuning, taste model
```

## Structure and Similar (13 Dec)

The structure of a patch is read straight from its bytes, so it is exact. Switches: sync, ring, x-mod and noise.
Pickers: OSC1 wave, OSC2 wave, filter type and slope. Words such as "sync", "x-mod", "ring mod", "moog" and "24db" set
them, and "no sync" turns sync off. Search keeps only patches built that way; Create pins them in every candidate.

**similar** on any result finds library patches built the same way (OSC1 and OSC2 waves, filter, sync, ring,
x-mod), ranked by how close they sound (0.6 x CLAP + 0.4 x the measured attributes), one per family. When fewer
than asked match exactly, the match is loosened step by step, and the title says what was kept. An exact copy
under another name is left out.

## Favourites and Variations (F1, F2: 13 Dec)

**Favourite banks (F1).** Add your best banks on the page (side panel, **Add bank...**: one or more .syx / .mid
files) or from the command line:

    python tools/lab/favourites.py add "path/Alan_Marcero_-_Trance_Soundset_A.mid" [more files]
    python tools/lab/favourites.py list
    python tools/lab/favourites.py remove "Alan Marcero - Trance Soundset A"

The sounds are kept in `.lab/favourites.json`, which stays on this computer (git-ignored). Left out: incomplete
patches, INIT copies, and a sound already held by another bank. A performance part still called INIT PATCH is
shown as "<performance name> U" or "L". Tick **Favourites only** (Search) and Search and Similar take only these
sounds. Create does not use it yet: training toward the favourites is step 3 (F3).

**Variations (F2).** New patches made from one patch: pick a favourite (Bank, Patch) in Variations mode, or press
**vary** on any result. The model hides the chosen **Amount** of the source's live settings (15, 25, 40 or 60 %,
each candidate a little more or less) and fills them back in, conditioned on how the source sounds. A hidden setting
always comes back different, so the Amount is what changes.

- Kept as the source has it: OSC1 and OSC2 waves, filter type and slope, sync, ring, voice mode; x-mod stays off or
  on. Set switches still pin.
- Never a copy: each result is at least 6 live settings from the source, from every library patch and from the
  other results.
- Ranked by how like the source it sounds: 0.6 x CLAP cosine + 0.4 x closeness of the measured attributes. Ticked
  sliders move that target, and the taste model's bonus applies once it is active.
- Named after the source with a mark ("LD SUPERSAW ~1"). The source plays at the top of the list (not in the bank).
  **More** gives a fresh batch of the same source.

Before sharing a variation of a commercial patch, rename it, and prefer the higher Amounts: a close version is
arguably still the original designer's work.

## Bank Builder (13 Dec)

A 64-slot user bank made from your favourite banks, picked by ear. Open **Bank Builder** at the top of the
Patch Lab page (or http://localhost:8766/bank), type a name and press **Make a bank**. Filling all 64 slots takes
about a minute.

- **Layout:** 1-16 leads, 17-28 pads and strings, 29-40 basses, 41-48 plucks and arps, 49-56 sync and sequence,
  57-64 FX and other. Each slot's kind can be changed, which gives it a new source.
- **Each slot** offers its favourite, marked *original*, plus three new patches bred from it. A breed takes one to
  three whole sections (oscillators, filter, amp, LFOs, effects) from a similar favourite and the rest from the
  slot's favourite, then nudges 2-4 settings. It must be at least 6 live settings from every library patch and from
  both parents, and must sound. Each favourite family supplies at most one slot, so a reused patch cannot fill
  two slots. Sources are taken from your favourite banks in turn.
- **On each slot:** click a candidate to keep it (the pick is used until you do). **new** makes three more breeds,
  **source** gives the slot a different favourite, **vary** adds two Variations of the kept one (needs the G3 model),
  the arrow moves the slot up, and the lock keeps the slot out of refills. The name box is the exported name.
- **Export** writes `bank-perf.syx` and `bank.mid` (64 performances: JP-8080, JT-8000 and M-vance read these as a
  bank) and `bank-user.syx` (64 user patches). The page says which slots are originals: a bank with any is for your
  own use only.

Banks are kept in `.lab/banks/<name>/` (local, git-ignored). Breeding needs no PyTorch; vary does.

## In the browser

Double-click `tools/lab/start-lab.bat` (Windows; it starts the server in WSL with the venv), or in WSL:

```
~/venvs/patchlab/bin/python tools/lab/serve.py          # http://localhost:8766, opens the browser
```

The server loads CLAP and the engine in the background as it starts (the page shows "loading", then "ready").
Type a description, choose Search (G1) or Generate (G2), play the results, download the bank or open it in the bank
editor (plays it in the browser, or on the FM-1). The page uses the fm1-kit themes (`docs/sim/theme.css`), the same
as the simulator and the library. Runs are kept in `.lab/runs/`. The page (`lab.html`) uses only the JSON interface described in `serve.py`,
so a browser-only version later swaps that interface and keeps the page.

## Files

| File | What it is for |
|---|---|
| `jp_corpus.py` | Reads files and archives into patch and performance records; identity hashes; range check; INIT detection; best-copy order |
| `inventory.py` | Phase 0 report |
| `prune.py` | Reduces a working copy to the files that add something |
| `dead.py` | WP2: dead-parameter rules and the D2 hash |
| `store.py` | WP1: the SQLite database; WP2: the duplicate report |
| `describe.py` | WP3: three probe renders per sound, readable summary and descriptor vector |
| `families.py` | WP5: families of tweaked patches, derivation trees with readable diffs |
| `review.py` | WP6: the Gate 1 review page, review banks, the clean-bank export |
| `bank_dump.mjs` | WP6 test helper: reads banks with the web library's own parser |
| `test_phase0.py` | Phase 0 acceptance: agreement with the firmware parser |
| `test_wp1.py` | WP1 acceptance |
| `test_wp2.py` | WP2 acceptance: renders each rule |
| `test_wp3.py` | WP3 acceptance |
| `test_wp5.py` | WP5 acceptance |
| `test_wp6.py` | WP6 acceptance |
| `tags.py` | G0: tags from names and rules |
| `embed.py` | G0: CLAP embeddings, zero-shot tags, text search (WSL) |
| `label.py` | G0: the labelling page; scores each tag source against Kris's labels |
| `test_g0.py` | G0 acceptance (CLAP plumbing with a stub encoder) |
| `probe.py` | C1: per-tag classifiers and a category classifier trained on the labels |
| `test_probe.py` | C1 checks on synthetic data |
| `search.py` | G1: text search, with a page and a bank of the results |
| `test_g1.py` | G1 checks (stub encoder for the end-to-end part) |
| `generate.py` | G2: search by synthesis from the best G1 results |
| `test_g2.py` | G2 checks |
| `g3data.py`, `g3model.py`, `g3train.py` | G3: training set, model and sampler, training |
| `test_g3.py` | G3 checks |
| `g3gen.py`, `test_g3gen.py` | G3-2: create patches from a description; its checks |
| `controls.py`, `test_controls.py` | Category, slider and switch controls; their checks |
| `vocab.py`, `feedback.py`, `test_feedback.py` | Words (built-in and yours), ratings, taste; their checks |
| `preview.py` | The phrase each result plays on the page |
| `bank.py`, `bank.html`, `test_bank.py` | The Bank Builder: breeding, slots and export; its page; its checks |
| `favourites.py`, `test_favourites.py` | F1: favourite banks; checks for them, the favourites filter and the Variations sampler |
| `serve.py`, `lab.html`, `start-lab.bat` | The Patch Lab page: a local server and the page it serves |
| `test_tail.py` | The tail-address fix in the firmware, `make_bank.py` and the web library (needs `build/mid2bank`, Node) |
