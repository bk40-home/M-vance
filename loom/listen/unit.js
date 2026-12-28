// SPDX-License-Identifier: GPL-3.0-only
// One JT-80x0 and its cables, as the Loom runs them (loom-port-kit manifest/FORMAT.md, "What the Loom does"): a cable's
// first write remembers the control's value; a load of the control's part forgets it; the unplug writes it back.
// Shared by the audio worklet, the fallback and the test. Block = 128 frames.
class LoomUnit {
  constructor(x, identity) {
    this.x = x; this.identity = identity; this.cables = []; this.kept = new Map(); this.phase = 0; this.testRate = 0.5;
    this.loop = 0; this.step = -1; this.t = 0; this.held = [];
    if (x._initialize) x._initialize();
    x.web_master(3600); x.web_boot();
    this.loads = {}; this.watch();
  }
  jack(id, field, value = 0) { return this.x.web_jack(id, field, value); }
  midi(st, a, b) { this.x.web_midi_in(0, (st >> 4) | st << 8 | a << 16 | b << 24); }
  watch() {                                   // a part that loaded a sound: what was remembered of it goes
    for (const { id, part } of this.identity) {
      const n = this.jack(id, 3);
      if (this.loads[part] !== undefined && this.loads[part] !== n)
        for (const [dst, k] of this.kept) if (k.part === part) this.kept.delete(dst);
      this.loads[part] = n;
    }
  }
  signal(src) {                               // 0..1, or -1..1 for a signal that swings both ways
    if (src === 0) return Math.sin(2 * Math.PI * this.phase);
    const lo = this.jack(src, 1), hi = this.jack(src, 2), v = this.jack(src, 3);
    return lo < 0 ? v / hi : (v - lo) / (hi - lo);
  }
  setCables(list) {
    for (const [dst, k] of this.kept)
      if (!list.some((c) => c.dst === dst)) { this.jack(dst, 4, k.value); this.kept.delete(dst); }
    this.cables = list;
  }
  setLoop(on) {
    this.loop = on; this.step = -1; this.t = 0;
    for (const n of this.held) this.midi(0x80, n, 0);
    this.held = [];
  }
  runLoop() {                                 // eighth notes at 120 BPM: 250 ms, held for 180
    if (!this.loop) return;
    const step = Math.floor(this.t / 11025), at = this.t % 11025;
    if (step !== this.step) {
      this.step = step;
      const n = [48, 60, 55, 63, 48, 67, 58, 60][step % 8];
      this.midi(0x90, n, 100); this.held.push(n);
    } else if (at > 7938 && this.held.length) { for (const n of this.held) this.midi(0x80, n, 0); this.held = []; }
    this.t += 128;
  }
  block() {
    this.runLoop(); this.watch();
    this.phase = (this.phase + this.testRate * 128 / 44100) % 1;
    for (const c of this.cables) {
      const lo = this.jack(c.dst, 1), hi = this.jack(c.dst, 2);
      if (!this.kept.has(c.dst)) this.kept.set(c.dst, { value: this.jack(c.dst, 3), part: this.jack(c.dst, 6) });
      const v = this.kept.get(c.dst).value + this.signal(c.src) * c.depth * (hi - lo);
      this.jack(c.dst, 4, Math.round(Math.min(hi, Math.max(lo, v))));
    }
    this.x.web_render(128);
    const m = this.x.memory.buffer;
    return [new Float32Array(m, this.x.web_out_l(), 128), new Float32Array(m, this.x.web_out_r(), 128)];
  }
  report() {
    const x = this.x, fb = new Uint16Array(x.memory.buffer, x.web_fb(), 57600).slice();
    return { fb, btn: x.web_lit_buttons(), keys: x.web_lit_keys(), dim: x.web_dim_keys(),
      cables: this.cables.map((c) => ({ dst: c.dst, now: this.jack(c.dst, 3), kept: this.kept.get(c.dst)?.value, sig: this.signal(c.src) })) };
  }
  handle(d) {
    if (d.cables) this.setCables(d.cables);
    if (d.enc) this.x.web_enc(d.enc[0], d.enc[1]);
    if (d.buttons !== undefined) this.x.web_buttons(d.buttons);
    if (d.keys !== undefined) this.x.web_keys(d.keys);
    if (d.midi) this.midi(...d.midi);
    if (d.master !== undefined) this.x.web_master(d.master * 4);
    if (d.rate) this.testRate = d.rate;
    if (d.loop !== undefined) this.setLoop(d.loop);
  }
}
