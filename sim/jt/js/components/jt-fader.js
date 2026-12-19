// From JT8000_Controller web/js/components/jt-fader.js (MIT, Kris, 19 Dec 2026), unchanged.
// =============================================================================
// jt-fader.js — vertical slider, as used for envelopes and filter.
//
//   <jt-fader param="env_amp.attack" label="A"></jt-fader>
//
// Recessed slot with a cyan value line from the bottom up to the cap (the
// same value light as the knobs), printed ticks to the left, black cap with
// a white line. Live modulation shows as a white bar from the value
// (renderMod). Relative drag anywhere on the fader — no jump on click.
// =============================================================================
import { JtControl } from "./jt-control.js";

export class JtFader extends JtControl {
  build() {
    this.classList.add("jt-ctl");
    let marks = "";
    for (let i = 0; i <= 10; i++)
      marks += `<i class="${i % 5 === 0 ? "major" : ""}" style="bottom:${i * 10}%"></i>`;
    this.innerHTML = `
      <div class="jt-legend">${this.legend}</div>
      <div class="fader" tabindex="0" role="slider" aria-label="${this.p.name}">
        <div class="fader-scale">${marks}</div>
        <div class="fader-slot"><div class="fader-fill"></div><div class="fader-mod"></div></div>
        <div class="fader-cap"><div class="fader-line"></div></div>
      </div>
      <div class="jt-readout"></div>`;
    this._fader = this.querySelector(".fader");
    this._readout = this.querySelector(".jt-readout");
    // Full sweep = the travel length, so the cap tracks the pointer 1:1.
    this.enableDrag(this._fader, parseFloat(getComputedStyle(this).getPropertyValue("--fader-h")) || 96);
    this.enableNudge(this._fader);
  }

  render(norm) {
    // One CSS variable drives both the cap position and the fill height.
    this._fader.style.setProperty("--pos", norm.toFixed(4));
    this._readout.textContent = this.valueText(norm);
  }

  /** Live modulation: a white bar from the value to value+offset inside the slot. */
  renderMod(offset) {
    this._fader.style.setProperty("--mod", offset.toFixed(4));
    this._fader.classList.toggle("modded", offset !== 0);
  }
}
customElements.define("jt-fader", JtFader);
