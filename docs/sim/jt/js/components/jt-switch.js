// From JT8000_Controller web/js/components/jt-switch.js (MIT, Kris, 19 Dec 2026), unchanged.
// =============================================================================
// jt-switch.js — rubber push button(s) with red LEDs.
//
//   <jt-switch param="mix.osc_sync"></jt-switch>
//       Toggle param: one button, one LED above it.
//
//   <jt-switch param="lfo1.waveform" mode="cycle"></jt-switch>
//       Small select (≤ 6 options): the button steps through the options and
//       an LED column names them — the classic hardware selector. Tapping an
//       option name selects it directly.
//   Add `nobutton` to show the LED column only (tap to select),
//   `cols="2"` to lay the LEDs out in a grid, and `icons` to draw waveform
//   symbols instead of names (SIN/TRI/SAW/SQR/S&H/NOISE; unknown names fall
//   back to text). `short="A|B|C"` replaces the option names with shorter
//   printed labels (same order), to fit narrow sections.
// =============================================================================
import { JtControl } from "./jt-control.js";

/** Waveform symbols, 22×12 polylines. */
const ICONS = {
  "SIN":   "M1,6 C4,-1 7,-1 9,6 S14,13 17,6 S20,1 21,3",
  "TRI":   "M1,10 L5,2 L9,10 L13,2 L17,10 L21,2",
  "SAW":   "M1,10 L7,2 L7,10 L14,2 L14,10 L21,2",
  "SQR":   "M1,10 L1,2 L7,2 L7,10 L14,10 L14,2 L21,2",
  "S&H":   "M1,8 L4,8 L4,3 L8,3 L8,10 L11,10 L11,5 L15,5 L15,9 L18,9 L18,2 L21,2",
  "NOISE": "M1,6 L2,3 L3,9 L4,4 L5,8 L6,2 L7,10 L8,5 L9,7 L10,3 L11,9 L12,4 L13,8 L14,2 L15,9 L16,5 L17,8 L18,3 L19,7 L20,4 L21,6",
};
const icon = (name) => ICONS[name]
  ? `<svg class="icon" viewBox="0 0 22 12" aria-label="${name}"><path d="${ICONS[name]}"/></svg>`
  : `<span>${name}</span>`;

export class JtSwitch extends JtControl {
  build() {
    this.classList.add("jt-ctl");
    this._cycle = this.getAttribute("mode") === "cycle" && this.p.type === "select";

    const short = this.getAttribute("short")?.split("|");
    const names = this.p.options.map((o, i) => short?.[i] ?? o);
    const leds = this._cycle
      ? `<ul class="led-list" style="--cols:${this.getAttribute("cols") ?? 1}">${names
          .map((o, i) => `<li><jt-led></jt-led>${this.hasAttribute("icons") ? icon(this.p.options[i]) : `<span>${o}</span>`}</li>`)
          .join("")}</ul>`
      : `<jt-led></jt-led>`;

    this.innerHTML = `
      <div class="jt-legend">${this.legend}</div>
      <div class="switch-body ${this._cycle ? "cycle" : ""}">
        ${this._cycle ? leds : ""}
        <div class="switch-stack">
          ${this._cycle ? "" : leds}
          <button class="rubber" aria-label="${this.p.name}"
            ${this._cycle && this.hasAttribute("nobutton") ? "hidden" : ""}></button>
        </div>
      </div>`;
    this._leds = [...this.querySelectorAll("jt-led")];

    const btn = this.querySelector(".rubber");
    btn.addEventListener("click", () => {
      if (this.disabled) return;
      const n = this.steps;
      const idx = Math.round(this._norm * (n - 1));
      this.commit(((idx + 1) % n) / (n - 1));    // wraps: last option -> first
    });
    this.enableNudge(btn);

    // Cycle mode: tapping an option's LED or name selects it directly.
    if (this._cycle) {
      this.querySelectorAll(".led-list li").forEach((li, i) =>
        li.addEventListener("click", () => !this.disabled && this.commit(i / (this.steps - 1)))
      );
    }
  }

  render(norm) {
    this._norm = norm;
    if (this._cycle) {
      const idx = Math.round(norm * (this.steps - 1));
      this._leds.forEach((l, i) => l.toggleAttribute("on", i === idx));
    } else {
      this._leds[0].toggleAttribute("on", norm >= 0.5);
    }
  }
}
customElements.define("jt-switch", JtSwitch);
