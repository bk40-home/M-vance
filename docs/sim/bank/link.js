// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Kris (bk40-home)
//
// M-vance bank editor — the edit buffer, and the sim and the FM-1 linked to it (Kris 13 Nov 2026, Part B:
// fm1-port/mvance-partB-hardware-sync-proposal-2026-11-13.md, 1b 2a 4a 5a 6a).
//
// Three copies of a sound (bank-model.js soundOf): the bank's slot (the truth, kept by Store), the edit buffer `cur`
// (here), and what plays on each linked device. Both devices speak the same firmware protocol (mv_xfer.h, mvance.c
// link_*), so the sim and the FM-1 are handled alike:
//   link      RQ1 01 00: the device dumps what plays (4 DT1s, the first to the common, 01 00 00) and from then on
//             reports every change as a DT1 of the changed bytes, while it is read again every RENEW_MS
//   adopt     the first dump after linking becomes the edit buffer (the device leads: the sim's program at start,
//             the FM-1's sound when Link FM-1 is switched on)
//   report    a device's change goes into `cur` and into what we know it has (`has`), so it is not sent back
//   push      tick(): where `cur` differs from what a device has, the changed bytes go to it as DT1s to 01 00
//             (bank-model.js diffMsg: first to last changed byte of a region). The sim takes them all at once; the
//             FM-1 one a tick (the FM-1 holds one received message at a time: tick every GAP_MS, newest value only)
//   renew     every RENEW_MS: RQ1 01 00 again. That dump goes into `has` only, so a lost message is mended toward
//             the edit buffer (the page's) at the next tick
//   settings  (Kris 19 Dec 2026, F2: claude/jt80x0-settings-link-proposal-2026-12-19.md) the device's REVERB and OUT
//             GAIN, area 01 00 72 (mv_xfer.h): read after each dump (RQ1 01 00 72, answered with one DT1), reported
//             and pushed as the sound is, but kept apart from it (`st`, never in `cur`: a bank slot holds no
//             settings). A device that answers the read with a whole dump, or not at all, has older firmware: its
//             settings are left alone (stOk false). From 29 Dec 2026 also the arp, PATCH VELO, TEMPO and CLICK: how
//             many a device has is the length of its answer (stN; 8 before). What it lacks is not sent, and stays
//             here as it is
//   lead      linkFm1(send, 'fm1'): the FM-1's sound and settings come here (adopt); 'page': this edit and these
//             settings go to the FM-1 (its dump only tells what it has)
// No DOM here: the editor drives it (editor.js), and tests drive it with pretend devices (link-test.mjs).
import { soundCopy, soundNew, applyTemp, diffMsg, tempArea } from './bank-model.js';

export const GAP_MS = 35;                 // tick: at most one message to the FM-1 this often (fm1-midi.js GAP_MS)
export const RENEW_MS = 20000;            // the firmware's link lapses 30 s after the last read (mvance.c LINK_HOLD)
export const SET_N = 25;                  // the settings' bytes (mv_xfer.h MV_XF_ST_*): REVERB x 7, OUT GAIN, ARP x 9,
                                          // ARP SYNC, PATCH VELO, TEMPO (high, low 7 bits), CLICK x 4
const SET_N_MIN = 8;                      // .. of the first firmware that had them: no answer is shorter
export const SET_WAIT_MS = 1500;          // a settings read not answered in this long: older firmware

// RQ1 01 00 00 00, size 0: read what plays (and link)
function rqTemp() {
  return new Uint8Array([0xf0, 0x41, 0x10, 0x00, 0x06, 0x11, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7f, 0xf7]);
}

const rsum = (b) => (128 - (b.reduce((a, c) => a + c, 0) % 128)) % 128;
// RQ1 01 00 72 00, size 8: read the settings (no link)
function rqSet() {
  const b = [0x01, 0x00, 0x72, 0x00, 0x00, 0x00, 0x00, SET_N];
  return new Uint8Array([0xf0, 0x41, 0x10, 0x00, 0x06, 0x11, ...b, rsum(b), 0xf7]);
}
// a DT1 to 01 00 72: the settings that differ (first to last, of the first n), or null
function setDiff(have, want, n) {
  let lo = 0, hi = n - 1;
  while (lo < n && have[lo] === want[lo]) lo++;
  if (lo === n) return null;
  while (have[hi] === want[hi]) hi--;
  const b = [0x01, 0x00, 0x72, lo, ...want.slice(lo, hi + 1)];
  return new Uint8Array([0xf0, 0x41, 0x10, 0x00, 0x06, 0x12, ...b, rsum(b), 0xf7]);
}
// a DT1 to 01 00 72 into st (a checked sum): true when it was one
function applySet(st, m) {
  if (tempArea(m) !== 0x72 || rsum(Array.from(m.slice(6, m.length - 2))) !== m[m.length - 2]) return false;
  const d = m.slice(10, m.length - 2);
  for (let i = 0; i < d.length && m[9] + i < SET_N; i++) st[m[9] + i] = d[i];
  return true;
}
// how many settings the answer to the read holds; 0: not the answer (a report of a change: a few bytes)
const answerN = (m) => (m[9] === 0 && m.length - 12 >= SET_N_MIN ? Math.min(m.length - 12, SET_N) : 0);
const setEqual = (a, b) => !!a && !!b && a.every((v, i) => v === b[i]);

// one linked device: send (a whole F0..F7 message to it), what it has (null: not known yet), its dump in progress
class Dev {
  constructor(send, pace) {
    Object.assign(this, { send, pace, has: null, dump: 0, adopt: false, pending: null, renewAt: 0,
                          lead: true, st: null, stN: 0, stWait: 0, stOk: null });   // stWait: when asked (0: not waiting)
  }
}

export class Link {
  // simSend(msg): a message into the sim (engine.js sysexIn). onChange(why, dev): the edit buffer changed
  // ('adopt' | 'edit'), or a device was linked / unlinked ('link'). now(): ms (tests pass their own clock)
  constructor({ simSend, onChange = () => {}, now = () => Date.now() }) {
    this.cur = soundNew();                // the edit buffer
    this.onChange = onChange; this.now = now;
    this.sim = new Dev(simSend, false);
    this.fm1 = null;                      // linked: a Dev sending through the FM-1 output, paced
    this.hold = false;                    // a bank transfer to the FM-1 is running: no pushes to it meanwhile
    this.st = null;                       // the settings (REVERB, OUT GAIN) as the page has them (null: not known)
    this.stBase = null;                   // .. as last adopted (stEdited: changed since)
  }

  // link a device: read what plays; its dump becomes the edit buffer (adopt)
  #open(d) {
    d.has = null; d.dump = 0; d.adopt = d.lead; d.pending = null; d.st = null; d.stN = 0; d.stWait = 0;
    d.renewAt = this.now() + RENEW_MS;
    d.send(rqTemp());
  }
  linkSim() { this.#open(this.sim); }
  linkFm1(send, lead = 'fm1') {
    this.fm1 = new Dev(send, true); this.fm1.lead = lead !== 'page';
    this.#open(this.fm1); this.onChange('link', 'fm1');
  }
  unlinkFm1() { this.fm1 = null; this.onChange('link', 'fm1'); }   // (the FM-1's link lapses by itself in 30 s)
  get linked() { return !!(this.fm1 && this.fm1.has); }
  get stLinked() { return !!(this.fm1 && this.fm1.st && this.st); }   // the FM-1's settings follow the page's
  get stOld() { return !!(this.fm1 && this.fm1.stOk === false); }     // the FM-1's firmware has no settings area
  stHas(k) { return this.stLinked && k < this.fm1.stN; }              // .. this one of them (its byte in area 72)
  get stEdited() { return !!(this.st && this.stBase && !setEqual(this.st, this.stBase)); }

  // the edit buffer becomes this sound (Edit a slot, Revert, Compare, ▶): pushed at once to the sim, paced to the FM-1
  load(sound) { this.cur = soundCopy(sound); this.tick(); this.onChange('edit', 'page'); }

  fromSim(m) { this.#take(this.sim, 'sim', m); }
  fromFm1(m) { if (this.fm1) this.#take(this.fm1, 'fm1', m); }

  // a DT1 to 01 00 from a device: part of a dump (after its common) or a report of a change
  #take(d, name, m) {
    const area = tempArea(m);
    if (area < 0) return;
    if (area === 0x72) { this.#takeSet(d, name, m); return; }
    if (area === 0x00) {                  // a dump begins (reports never carry the common): 3 messages follow
      if (d.stWait) { d.stWait = 0; if (d.stOk === null) { d.stOk = false; this.onChange('st-old', name); } }   // (the settings read, answered with a
                                          // dump: older firmware)
      d.dump = 3;
      if (d.adopt || !d.has) d.pending = soundNew();
      return;
    }
    if (d.dump > 0) {                     // a dump: the device's whole sound
      d.dump--;
      if (d.pending) {
        applyTemp(d.pending, m);
        if (d.dump === 0) {
          d.has = d.pending; d.pending = null;
          if (d.adopt) {                  // adopted: the device's sound is the edit buffer
            d.adopt = false;
            this.cur = soundCopy(d.has);
            this.onChange('adopt', name);
          } else this.onChange('linked', name);   // (lead 'page': the edit goes to it at the next ticks)
        }
      } else if (d.has) applyTemp(d.has, m);   // a renewal: what it has (the edit buffer wins, mended at tick)
      if (d.dump === 0 && d.stOk !== false) { d.stWait = this.now() || 1; d.send(rqSet()); }   // then its settings
      return;
    }
    if (!d.has) return;                   // (before its first dump: nothing to apply to)
    if (applyTemp(d.has, m) && applyTemp(this.cur, m)) this.onChange('edit', name);
  }

  // a DT1 to 01 00 72: the answer to the settings read (the device's settings: adopted if it leads), or a report
  #takeSet(d, name, m) {
    if (d.stWait || !d.st) {
      const st = new Uint8Array(SET_N), n = answerN(m), first = d.stOk === null;
      if (!d.stWait || !n) return;        // (a report before the read's answer: the answer brings it)
      if (!applySet(st, m)) return;
      d.stWait = 0; d.stOk = true; d.st = st; d.stN = n;
      if (!this.st || (d.lead && d === this.fm1) || (d === this.sim && !this.stBase)) {
        for (let k = n; this.st && k < SET_N; k++) st[k] = this.st[k];   // (what it lacks: as here)
        this.st = Uint8Array.from(st); this.stBase = Uint8Array.from(st);
        this.onChange('st', name);
      }
      if (first && n < SET_N) this.onChange('st-part', name);
      return;
    }
    if (applySet(d.st, m) && this.st && applySet(this.st, m)) this.onChange('st', name);
  }

  // every GAP_MS: push the differences, renew the links
  tick() {
    const t = this.now();
    for (const d of [this.sim, this.fm1]) {
      if (!d) continue;
      if (d.stWait && t - d.stWait >= SET_WAIT_MS) {
        d.stWait = 0;
        if (d.stOk === null) { d.stOk = false; this.onChange('st-old', d === this.sim ? 'sim' : 'fm1'); }
      }
      if (t >= d.renewAt && !d.adopt && !d.stWait) { d.renewAt = t + RENEW_MS; d.send(rqTemp()); }
      if (!d.has || d.dump > 0 || (d.pace && this.hold)) continue;   // (not known yet, mid-dump, or a transfer)
      let sent = false;
      for (let k = 0; k < 3; k++) {       // the sim: every region now; the FM-1: one message a tick
        const m = diffMsg(d.has, this.cur);
        if (!m) break;
        d.send(m); sent = true;
        applyTemp(d.has, m);
        if (d.pace) break;
      }
      if (d.st && this.st && !d.stWait && !(d.pace && sent)) {   // the settings (after the sound)
        const m = setDiff(d.st, this.st, d.stN);
        if (m) { d.send(m); applySet(d.st, m); }
      }
    }
  }
}
