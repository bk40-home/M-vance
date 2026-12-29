// SPDX-License-Identifier: GPL-3.0-only
// The bank editor's link (sim/bank/link.js; Kris 13 Nov, Part B) against two pretend devices, run with Node:
//   node sim/bank/link-test.mjs            # from the repo root (needs build/mvance-factory.syx: tools/make_bank.py)
// A pretend device does what the firmware's link does (firmware/src/mvance.c link_*, pinned by tests/link_test.py):
// a DT1 to 01 00 writes what plays (and the page then has those bytes: no echo); RQ1 01 00 links it and is answered
// with a 4-message dump (common first); while linked, each pass reports the first region that differs as one DT1.
import { readFileSync } from 'node:fs';
import { parseBankFile, perfMsgs, soundOf, soundCopy, soundEqual, applyTemp, diffMsg, tempArea, itemFromSound }
  from './bank-model.js';
import { Link, GAP_MS, RENEW_MS, SET_N } from './link.js';

let fail = 0;
const ok = (c, msg) => { console.log((c ? 'OK   ' : 'FAIL ') + msg); if (!c) fail = 1; };
const P = parseBankFile(new Uint8Array(readFileSync('build/mvance-factory.syx'))).filter((i) => i.kind === 'P');
const CUTOFF = 41;

class Device {                            // what plays, the page's copy of it, its messages out (to the link)
  constructor(sound, name) { Object.assign(this, { eng: soundCopy(sound), have: null, out: [], rx: [], name }); }
  receive(m) {                            // a message from the page
    this.rx.push(m);
    if (m[5] === 0x11) {                  // RQ1 01 00: link, dump
      this.have = soundCopy(this.eng);
      for (const x of perfMsgs(itemFromSound(this.eng), 0x01, 0x00)) this.out.push(x);
    } else if (tempArea(m) >= 0) {        // DT1 01 00: written; the page has those bytes
      applyTemp(this.eng, m);
      if (this.have) applyTemp(this.have, m);
    }
  }
  pass(to) {                              // one firmware pass: a queued dump message, else one report
    if (this.out.length) { to(this.out.shift()); return; }
    if (!this.have) return;
    const m = diffMsg(this.have, this.eng);
    if (m) { applyTemp(this.have, m); to(m); }
  }
  run(to, n = 10) { for (let i = 0; i < n; i++) this.pass(to); }
}

let t = 0;
const sim = new Device(soundOf(P[0]), 'sim');
const fm1 = new Device(soundOf(P[5]), 'fm1');
const changes = [];
const link = new Link({ simSend: (m) => sim.receive(m), onChange: (w, d) => changes.push(w + ':' + d), now: () => t });
const toPage = { sim: (m) => link.fromSim(m), fm1: (m) => link.fromFm1(m) };
const settle = (ticks = 10) => {          // devices run, the page ticks GAP_MS apart
  for (let i = 0; i < ticks; i++) { sim.run(toPage.sim); fm1.run(toPage.fm1); t += GAP_MS; link.tick(); }
  sim.run(toPage.sim); fm1.run(toPage.fm1);
};

// 1 the sim links at start; its program becomes the edit buffer
link.linkSim(); settle();
ok(soundEqual(link.cur, soundOf(P[0])) && changes.includes('adopt:sim'), 'sim linked: its program is the edit buffer');

// 2 a tile edit in the sim (a knob on the sim): into the edit buffer, not pushed back to the sim
sim.rx = []; sim.eng.up[CUTOFF] -= 3; settle();
ok(link.cur.up[CUTOFF] === sim.eng.up[CUTOFF], 'a sim edit reaches the edit buffer');
ok(sim.rx.length === 0, 'and is not echoed back to the sim');

// 3 Link FM-1: the FM-1's sound becomes the edit buffer (the hardware leads) and the sim follows
link.linkFm1((m) => fm1.receive(m)); settle();
ok(link.linked && soundEqual(link.cur, fm1.eng), 'Link FM-1: the FM-1\'s sound is the edit buffer');
ok(soundEqual(sim.eng, fm1.eng), 'the sim now plays the FM-1\'s sound');

// 4 a tile edit (sim) goes to the FM-1 as one 1-byte DT1; 5 a hardware edit comes to the sim, not back to the FM-1
fm1.rx = []; sim.eng.up[CUTOFF] = 10; settle();
ok(fm1.eng.up[CUTOFF] === 10, 'a tile edit reaches the FM-1');
ok(fm1.rx.length === 1 && fm1.rx[0].length === 13 && fm1.rx[0][8] === 0x40 && fm1.rx[0][9] === CUTOFF,
   `as one DT1 01 00 40 29 of one byte (${fm1.rx.length} message(s))`);
fm1.rx = []; sim.rx = []; fm1.eng.pf[0] = 1; fm1.eng.up[42] = 77; settle();   // MODE -> DUAL, RESO 77 on the hardware
ok(sim.eng.pf[0] === 1 && sim.eng.up[42] === 77 && link.cur.pf[0] === 1, 'hardware edits (MODE, RESO) reach the sim');
ok(fm1.rx.length === 0, 'and are not echoed back to the FM-1');

// 6 a knob sweep in the sim: the FM-1 gets the newest value, at most one message a tick
fm1.rx = []; let ticks = 0;
for (let v = 20; v < 60; v++) { sim.eng.up[CUTOFF] = v; sim.run(toPage.sim, 1); if (v % 4 === 0) { t += GAP_MS; link.tick(); ticks++; fm1.run(toPage.fm1); } }
settle(3); ticks += 3;
ok(fm1.eng.up[CUTOFF] === 59, 'sweep: the FM-1 ends on the last value');
ok(fm1.rx.length <= ticks + 1, `sweep: paced (${fm1.rx.length} messages for 40 steps over ${ticks} ticks)`);

// 7 Edit a slot (load): the sim at once, the FM-1 paced; both end on the slot's sound
sim.rx = []; fm1.rx = [];
link.load(soundOf(P[9]));
ok(soundEqual(sim.eng, soundOf(P[9])) && sim.rx.length <= 3, `load: the sim at once (${sim.rx.length} message(s))`);
ok(fm1.rx.length <= 1, 'load: the FM-1 one message a tick');
settle(5);
ok(soundEqual(fm1.eng, soundOf(P[9])) && fm1.rx.length <= 3, `load: the FM-1 has it after a few ticks (${fm1.rx.length})`);

// 8 a bank transfer holds the FM-1 pushes; they resume after
link.hold = true; fm1.rx = []; link.load(soundOf(P[3])); settle(3);
ok(fm1.rx.length === 0, 'hold: nothing to the FM-1 during a bank transfer');
link.hold = false; settle(5);
ok(soundEqual(fm1.eng, soundOf(P[3])), 'hold released: the FM-1 catches up');

// 9 renew: after RENEW_MS both are read again; a byte the FM-1 lost is mended toward the edit buffer
fm1.eng.up[50] ^= 1; fm1.have = soundCopy(fm1.eng);   // (a change the FM-1 never reported: the dump shows it)
t += RENEW_MS; fm1.rx = []; settle(5);
ok(fm1.rx.some((m) => m[5] === 0x11), 'renew: RQ1 01 00 again');
ok(soundEqual(fm1.eng, link.cur) && soundEqual(link.cur, soundOf(P[3])), 'renew: the FM-1 mended to the edit buffer');

// 10 PRESETS on the FM-1: its reports bring the new program into the edit buffer and the sim
fm1.eng = soundOf(P[20]); settle(6);
ok(soundEqual(link.cur, soundOf(P[20])) && soundEqual(sim.eng, soundOf(P[20])), 'program change on the FM-1: page and sim follow');

// 11 unlink: edits stay in the sim
link.unlinkFm1(); fm1.rx = []; sim.eng.up[CUTOFF] = 5; settle();
ok(fm1.rx.length === 0 && link.cur.up[CUTOFF] === 5, 'unlinked: nothing to the FM-1, the sim still edits');

// ---- the settings, area 01 00 72 (Kris 19 Dec 2026, F2): a pretend device with newer firmware ----
const rs = (b) => (128 - (b.reduce((x, y) => x + y, 0) % 128)) % 128;
const setMsg = (off, d) => { const b = [1, 0, 0x72, off, ...d]; return new Uint8Array([0xf0, 0x41, 0x10, 0, 6, 0x12, ...b, rs(b), 0xf7]); };
class Device2 extends Device {            // + REVERB x 7 and OUT GAIN: read (no link), written (held in range), reported
  constructor(sound, name, set) { super(sound, name); this.set = Uint8Array.from(set); this.setHave = null; }
  receive(m) {
    if (m[5] === 0x11 && m[8] === 0x72) { this.rx.push(m); this.out.push(setMsg(0, this.set)); return; }   // (as many as it has)
    if (m[5] === 0x12 && m[8] === 0x72) {
      this.rx.push(m);
      const d = m.slice(10, m.length - 2);
      for (let i = 0; i < d.length && m[9] + i < this.set.length; i++) {
        const k = m[9] + i; this.set[k] = k === 6 ? (d[i] ? 1 : 0) : k === 7 ? Math.min(d[i], 2) : d[i];
        if (this.setHave) this.setHave[k] = this.set[k];
      }
      return;
    }
    if (m[5] === 0x11) this.setHave = Uint8Array.from(this.set);   // (a read of what plays links: it has them)
    super.receive(m);
  }
  pass(to) {
    if (this.out.length || !this.have) { super.pass(to); return; }
    const m = diffMsg(this.have, this.eng);
    if (m) { applyTemp(this.have, m); to(m); return; }
    for (let k = 0; k < this.set.length; k++) if (this.set[k] !== this.setHave[k]) { this.setHave[k] = this.set[k]; to(setMsg(k, [this.set[k]])); return; }
  }
}
{
  t = 0;
  const sim2 = new Device2(soundOf(P[0]), 'sim', [10, 20, 30, 40, 50, 60, 0, 1]);
  const fmA = new Device2(soundOf(P[5]), 'fm1', [90, 80, 70, 60, 50, 40, 1, 2]);
  const ch = [];
  const L = new Link({ simSend: (m) => sim2.receive(m), onChange: (w, d) => ch.push(w + ':' + d), now: () => t });
  const run = (n = 12) => { for (let i = 0; i < n; i++) { sim2.run((m) => L.fromSim(m)); fmA.run((m) => L.fromFm1(m)); t += GAP_MS; L.tick(); } };
  L.linkSim(); run();
  ok(L.st && [...L.st.slice(0, 8)].join() === '10,20,30,40,50,60,0,1' && !L.stEdited, 'settings: the sim\'s read at start');
  ok(!('st' in L.cur) && Object.keys(L.cur).join() === 'up,lo,pf', 'settings: never part of the edit buffer (a bank sound)');
  sim2.set[0] = 99; run();
  ok(L.st[0] === 99 && L.stEdited, 'settings: a sim turn reaches the page, and counts as an edit');
  // Link FM-1, the FM-1 leading: its sound and settings come here and to the sim
  L.linkFm1((m) => fmA.receive(m)); run(20);
  ok(L.stLinked && [...L.st.slice(0, 8)].join() === '90,80,70,60,50,40,1,2' && [...sim2.set].join() === '90,80,70,60,50,40,1,2',
     'settings: Link FM-1 reads the FM-1\'s, the sim follows');
  ok(!L.stEdited && soundEqual(L.cur, fmA.eng), 'and they are the new starting point (no edit)');
  // a turn on the sim's REVERB (the panel's cell) goes to the FM-1; a turn on the FM-1 comes to the sim; no echoes
  fmA.rx = []; sim2.rx = []; sim2.set[1] = 5; run();
  ok(fmA.set[1] === 5 && fmA.rx.length === 1 && fmA.rx[0][8] === 0x72, `settings: a page turn reaches the FM-1 (${fmA.rx.length} msg)`);
  fmA.rx = []; sim2.rx = []; fmA.set[7] = 0; run();
  ok(sim2.set[7] === 0 && L.st[7] === 0 && fmA.rx.length === 0, 'settings: an FM-1 turn reaches the page and sim, not echoed');
  // paced with the sound: one message a tick to the FM-1
  fmA.rx = []; sim2.eng.up[CUTOFF] = 3; sim2.set[2] = 7; sim2.run((m) => L.fromSim(m), 3); t += GAP_MS; L.tick();
  ok(fmA.rx.length === 1, 'settings: paced with the sound (one message a tick)');
  run(); ok(fmA.set[2] === 7 && fmA.eng.up[CUTOFF] === 3, 'and both arrive');
  L.unlinkFm1(); run();
  // Link FM-1, the page leading: this edit and these settings go to the FM-1; its sound is not adopted
  const fmB = new Device2(soundOf(P[7]), 'fm1', [1, 2, 3, 4, 5, 6, 0, 0]);
  const want = soundCopy(L.cur), wantSt = [...L.st.slice(0, 8)].join();
  ch.length = 0; L.linkFm1((m) => fmB.receive(m), 'page');
  for (let i = 0; i < 30; i++) { sim2.run((m) => L.fromSim(m)); fmB.run((m) => L.fromFm1(m)); t += GAP_MS; L.tick(); }
  ok(soundEqual(fmB.eng, want) && soundEqual(L.cur, want) && !ch.includes('adopt:fm1') && ch.includes('linked:fm1'),
     'lead page: the FM-1 gets this edit, nothing adopted');
  ok([...fmB.set].join() === wantSt && [...L.st.slice(0, 8)].join() === wantSt, 'lead page: the FM-1 gets these settings');
  L.unlinkFm1();
  // ---- the arp, PATCH VELO, TEMPO and CLICK (Kris 29 Dec 2026): 25 settings; an FM-1 that has 8 ----
  {
    const full = (x) => Array.from({ length: SET_N }, (_, i) => (i === 6 ? 0 : i === 7 ? 1 : (i + x) % 100));
    const sim3 = new Device2(soundOf(P[0]), 'sim', full(1)), f25 = new Device2(soundOf(P[5]), 'fm1', full(40)), f8 = new Device2(soundOf(P[6]), 'fm1', full(70).slice(0, 8));
    const ev = [];
    const K = new Link({ simSend: (m) => sim3.receive(m), onChange: (w, d) => ev.push(w + ':' + d), now: () => t });
    const go = (dev, n = 20) => { for (let i = 0; i < n; i++) { sim3.run((m) => K.fromSim(m)); if (dev) dev.run((m) => K.fromFm1(m)); t += GAP_MS; K.tick(); } };
    K.linkSim(); go(null);
    ok(K.st.length === SET_N && K.st.join() === full(1).join() && !K.stHas(8), 'all 25 read from the sim; not linked, none is the FM-1\'s');
    K.linkFm1((m) => f25.receive(m)); go(f25);
    ok(sim3.set.join() === full(40).join() && K.stHas(0) && K.stHas(SET_N - 1) && !ev.includes('st-part:fm1'), 'an FM-1 with 25: all come here and to the sim');
    f25.rx = []; sim3.set[0x13] = 1; sim3.set[0x14] = 0; go(f25);
    ok(f25.set[0x13] === 1 && f25.set[0x14] === 0, 'TEMPO turned here: both its bytes there');
    f25.rx = []; f25.set[8] = 1; go(f25);
    ok(sim3.set[8] === 1 && f25.rx.length === 0, 'ARP turned there: here, not echoed');
    f25.set[0x12] = 55; f25.setHave[0x12] = 55; t += RENEW_MS; go(f25);       // (a report that got lost)
    ok(f25.set[0x12] === K.st[0x12], 'a lost message is put right at the next renewal');
    K.unlinkFm1(); sim3.set[9] = 77; go(null);
    const mine = [...K.st];
    K.linkFm1((m) => f8.receive(m)); f8.rx = []; go(f8, 40);
    ok(K.stLinked && K.stHas(7) && !K.stHas(8) && ev.filter((e) => e === 'st-part:fm1').length === 1, 'an FM-1 with 8: the others are not its own, said once');
    ok(K.st.slice(0, 8).join() === full(70).slice(0, 8).join() && [...K.st.slice(8)].join() === mine.slice(8).join() && !K.stEdited, '  its 8 come here, the rest stays');
    f8.rx = []; sim3.set[10] = 3; sim3.set[2] = 9; go(f8);
    const w = f8.rx.filter((m) => m[5] === 0x12 && m[8] === 0x72);
    ok(f8.set[2] === 9 && w.length === 1 && w[0][9] + w[0].length - 12 <= 8, '  and only those are sent to it');
    // a report between the read and its answer is not taken for the answer
    const f = new Device2(soundOf(P[5]), 'fm1', full(40)); let held = null;
    K.unlinkFm1(); K.linkFm1((m) => { if (m[5] === 0x11 && m[8] === 0x72 && !held) { held = m; K.fromFm1(setMsg(0, [1])); } f.receive(m); }); go(f);
    ok(held && K.fm1.stN === SET_N && K.st.join() === full(40).join(), 'a report before the answer: not taken for it');
  }
  // an FM-1 on older firmware (answers the settings read with a dump): its settings left alone, no endless reads
  const old = new Device(soundOf(P[8]), 'fm1');
  L.linkFm1((m) => old.receive(m));
  for (let i = 0; i < 40; i++) { sim2.run((m) => L.fromSim(m)); old.run((m) => L.fromFm1(m)); t += GAP_MS; L.tick(); }
  ok(L.linked && L.stOld && !L.stLinked, 'older FM-1 firmware: linked, settings marked not available');
  ok(old.rx.filter((m) => m[5] === 0x11).length <= 3, `and read a bounded number of times (${old.rx.filter((m) => m[5] === 0x11).length})`);
  // an FM-1 that never answers the settings read: given up after SET_WAIT_MS
  const mute = new Device(soundOf(P[8]), 'fm1'); mute.receive = function (m) { if (!(m[5] === 0x11 && m[8] === 0x72)) Device.prototype.receive.call(this, m); };
  L.unlinkFm1(); L.linkFm1((m) => mute.receive(m));
  for (let i = 0; i < 60; i++) { mute.run((m) => L.fromFm1(m)); t += GAP_MS; L.tick(); }
  ok(L.linked && L.stOld, 'no answer to the settings read: older firmware, after SET_WAIT_MS');
}

process.exit(fail);
