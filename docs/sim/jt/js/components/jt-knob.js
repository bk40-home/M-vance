// From JT8000_Controller web/js/components/jt-knob.js (MIT, Kris, 19 Dec 2026), unchanged.
// =============================================================================
// jt-knob.js — rotary control with a live value light.
//
//   <jt-knob param="filter.cutoff" size="l|m|s" ends="OSC1|OSC2"></jt-knob>
//   ends (optional) prints small labels at the two ends of the travel.
//
// Drawn as one small SVG per knob (cheap to update — only two path `d`
// attributes and one rotation change per frame):
//   printed scale   21 white ticks round the outside
//   value arc       cyan, hugging the skirt, from the zero point (min, or centre if bipolar) to the value;
//                   brightens while the value is changing (.hot)
//   mod arc         thin white arc outside the ticks, from the value to value+modulation, with a moving dot;
//                   only shown while something modulates this parameter
//   knob            black knurled skirt, light cap, white pointer line
// 270° travel.
// =============================================================================
import { JtControl } from "./jt-control.js";

const SWEEP = 270;
const START = -135;                 // degrees at norm 0 (0° = 12 o'clock)
// Radii in the 100×100 viewBox; the knob body is 66.7 wide (radius ≈ 33.3).
const R_ARC = 37.5;                 // value arc: hugs the skirt, inside the ticks
const R_TICK0 = 41, R_TICK1 = 45;   // printed ticks
const R_MOD = 49.5;                 // mod arc: just outside the ticks
const N_TICKS = 21;

/** Point on a circle centred at 50,50; deg from 12 o'clock, clockwise. */
function pt(r, deg) {
  const a = (deg * Math.PI) / 180;
  return [50 + r * Math.sin(a), 50 - r * Math.cos(a)];
}

/** SVG arc path between two angles (either order). Empty string if zero length. */
function arc(r, d0, d1) {
  if (Math.abs(d1 - d0) < 0.2) return "";
  const [a, b] = d0 < d1 ? [d0, d1] : [d1, d0];
  const [x0, y0] = pt(r, a), [x1, y1] = pt(r, b);
  return `M${x0.toFixed(2)},${y0.toFixed(2)} A${r},${r} 0 ${b - a > 180 ? 1 : 0} 1 ${x1.toFixed(2)},${y1.toFixed(2)}`;
}

const ang = (norm) => START + SWEEP * Math.min(1, Math.max(0, norm));

/** Printed ticks, built once. */
function ticks(bipolar) {
  let s = "";
  for (let i = 0; i < N_TICKS; i++) {
    const d = START + (SWEEP * i) / (N_TICKS - 1);
    const major = i === 0 || i === N_TICKS - 1 || (bipolar && i === (N_TICKS - 1) / 2);
    const [x0, y0] = pt(R_TICK0, d), [x1, y1] = pt(major ? R_TICK1 + 2.5 : R_TICK1, d);
    s += `<line x1="${x0.toFixed(2)}" y1="${y0.toFixed(2)}" x2="${x1.toFixed(2)}" y2="${y1.toFixed(2)}"${major ? ' class="major"' : ""}/>`;
  }
  return s;
}

export class JtKnob extends JtControl {
  build() {
    this.classList.add("jt-ctl");
    this.dataset.size = this.getAttribute("size") ?? "m";
    this._zero = this.p.bipolar ? 0.5 : 0;
    this.innerHTML = `
      <div class="jt-legend">${this.legend}</div>
      <div class="knob" tabindex="0" role="slider" aria-label="${this.p.name}">
        <svg viewBox="0 0 100 100" aria-hidden="true">
          <g class="k-ticks">${ticks(this.p.bipolar)}</g>
          ${this.endLabels()}
          <path class="k-track" d="${arc(R_ARC, START, START + SWEEP)}"/>
          <path class="k-value"/>
          <path class="k-mod"/>
          <circle class="k-mod-dot" r="2.6" cx="50" cy="50" visibility="hidden"/>
        </svg>
        <div class="k-body"><div class="k-rot"><i class="k-pointer"></i></div></div>
      </div>
      <div class="jt-readout"></div>`;
    this._value = this.querySelector(".k-value");
    this._modArc = this.querySelector(".k-mod");
    this._modDot = this.querySelector(".k-mod-dot");
    this._rot = this.querySelector(".k-rot");
    this._readout = this.querySelector(".jt-readout");
    this._norm = 0;
    this._mod = 0;
    const knob = this.querySelector(".knob");
    this.enableDrag(knob);
    this.enableNudge(knob);
  }

  /** Small printed labels at both ends of the travel (e.g. OSC1 / OSC2). */
  endLabels() {
    const ends = this.getAttribute("ends");
    if (!ends) return "";
    const [lo, hi] = ends.split("|");
    return `<text class="k-end" x="8" y="104" text-anchor="middle">${lo}</text>` +
           `<text class="k-end" x="92" y="104" text-anchor="middle">${hi}</text>`;
  }

  render(norm) {
    this._norm = norm;
    this._rot.style.transform = `rotate(${ang(norm).toFixed(2)}deg)`;
    this._value.setAttribute("d", arc(R_ARC, ang(this._zero), ang(norm)));
    this._readout.textContent = this.valueText(norm);
    if (this._mod) this.renderMod(this._mod);      // mod arc hangs off the value
  }

  renderMod(offset) {
    this._mod = offset;
    if (!offset) {
      this._modArc.setAttribute("d", "");
      this._modDot.setAttribute("visibility", "hidden");
      return;
    }
    const end = ang(this._norm + offset);
    this._modArc.setAttribute("d", arc(R_MOD, ang(this._norm), end));
    const [x, y] = pt(R_MOD, end);
    this._modDot.setAttribute("cx", x.toFixed(2));
    this._modDot.setAttribute("cy", y.toFixed(2));
    this._modDot.setAttribute("visibility", "visible");
  }
}
customElements.define("jt-knob", JtKnob);
