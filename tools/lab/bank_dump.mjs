// SPDX-License-Identifier: GPL-3.0-only
// Patch Lab WP6 test helper: read .syx banks with the web library's own parser (sim/bank/bank-model.js) and print
// what it finds, so test_wp6.py can check the library sees exactly the sounds Patch Lab wrote.
//   node tools/lab/bank_dump.mjs <file.syx> ...      (from the repo root)
// Prints one JSON object per file: {"file": ..., "items": [{"kind", "no", "name", "up": hex, "lo": hex}, ...]},
// where up / lo are the patches as the library plays them (soundOf: the name in the upper's first 16 bytes).
import { readFileSync } from 'node:fs';
import { parseBankFile, soundOf } from '../../sim/bank/bank-model.js';

const hex = (u) => Buffer.from(u).toString('hex');
for (const f of process.argv.slice(2)) {
  const items = parseBankFile(new Uint8Array(readFileSync(f))).map((it) => {
    const s = soundOf(it);
    return { kind: it.kind, no: it.no, name: it.name, up: hex(s.up), lo: hex(s.lo) };
  });
  console.log(JSON.stringify({ file: f, items }));
}
