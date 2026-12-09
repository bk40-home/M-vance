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
| `test_tail.py` | The tail-address fix in the firmware, `make_bank.py` and the web library (needs `build/mid2bank`, Node) |
