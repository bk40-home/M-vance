class LoomProcessor extends AudioWorkletProcessor {
  constructor(o) {
    super(); this.n = 0; this.queue = [];
    const { wasm, identity } = o.processorOptions;
    this.port.onmessage = (e) => { if (this.unit) this.unit.handle(e.data); else this.queue.push(e.data); };
    WebAssembly.instantiate(wasm).then((r) => {
      this.unit = new LoomUnit(r.instance.exports, identity);
      for (const d of this.queue) this.unit.handle(d);
      this.port.postMessage({ ready: 1 });
    }).catch((e) => this.port.postMessage({ error: String(e) }));
  }
  process(_, out) {
    if (!this.unit) return true;
    const [l, r] = this.unit.block();
    out[0][0].set(l); if (out[0][1]) out[0][1].set(r);
    if (++this.n % 12 === 0) this.port.postMessage(this.unit.report());
    return true;
  }
}
registerProcessor('jt80x0-loom', LoomProcessor);
