// From JT8000_Controller web/js/components/jt-control.js (MIT, Kris, 19 Dec 2026), unchanged.
// =============================================================================
// jt-control.js — shared base for every parameter-bound control.
//
// Markup:  <jt-knob param="filter.cutoff" size="l" label="CUTOFF" disabled></jt-knob>
//   param    dotted key from params.yaml (required)
//   label    optional legend override; default is the table's short label
//   disabled optional; greys the control and ignores input
//
// The base class owns: param lookup, bridge subscription, gesture bracketing
// and the shared drag maths. Subclasses only build markup and render a value.
// =============================================================================
import { bridge } from "../bridge/bridge.js";
import { param, snapNorm, defaultNorm, format, stepCount } from "../params.js";

/** Pixels of vertical drag for a full 0..1 sweep. */
const DRAG_PX_FULL = 200;
/** Fine control, no keyboard needed: slide the finger/mouse SIDEWAYS away from
 *  the control while dragging and the vertical drag gets finer, up to FINE_MAX×
 *  slower at FINE_PX_FULL pixels out. Shift still gives the maximum. */
const FINE_MAX = 10;
const FINE_PX_FULL = 150;

export class JtControl extends HTMLElement {
  connectedCallback() {
    if (this._built) return;          // custom elements can be re-attached
    this._built = true;

    this.p = param(this.getAttribute("param"));
    this.steps = stepCount(this.p);
    this.build();
    this._unsub = bridge.subscribe(this.p.key, (norm, source) => {
      // While the user is dragging, ignore our own echo; remote changes always win.
      if (source !== "ui" || !this._dragging) this.render(norm);
      if (source !== "snapshot") this.flash();          // no flash for the load snapshot
    });
    // Live modulation (display only). Subclasses that can show it implement renderMod().
    if (this.renderMod) this._unsubMod = bridge.subscribeMod(this.p.key, (o) => this.renderMod(o));
    this.render(bridge.get(this.p.key));
  }

  /** Value light brightens on any change, then eases back (CSS transition on .hot). */
  flash() {
    this.classList.add("hot");
    clearTimeout(this._hotT);
    this._hotT = setTimeout(() => this.classList.remove("hot"), 350);
  }

  disconnectedCallback() {
    this._unsub?.();
    this._unsubMod?.();
  }

  get disabled() {
    return this.hasAttribute("disabled");
  }

  /** Legend text: explicit label attribute, else the table label. */
  get legend() {
    return this.getAttribute("label") ?? this.p.label;
  }

  /** Formatted current value for readouts. */
  valueText(norm = bridge.get(this.p.key)) {
    return format(this.p, norm);
  }

  // --- value changes, always bracketed by a gesture ---------------------------
  setNorm(norm) {
    bridge.set(this.p.key, snapNorm(this.p, norm));
    this.render(bridge.get(this.p.key));
  }

  /** One-shot change (click, wheel, key, double-click) as its own gesture. */
  commit(norm) {
    bridge.beginGesture(this.p.key);
    this.setNorm(norm);
    bridge.endGesture(this.p.key);
  }

  resetToDefault() {
    if (!this.disabled) this.commit(defaultNorm(this.p));
  }

  /** Step size for wheel / arrow keys: one detent for stepped params, 1 % otherwise. */
  get nudge() {
    return this.steps > 1 ? 1 / (this.steps - 1) : 0.01;
  }

  // --- relative vertical drag (knob, fader) -----------------------------------
  /** Wire pointer drag on `el`. `pxFull` = pixels for a full sweep. */
  enableDrag(el, pxFull = DRAG_PX_FULL) {
    el.addEventListener("pointerdown", (e) => {
      if (this.disabled || e.button !== 0) return;
      e.preventDefault();
      el.setPointerCapture(e.pointerId);
      this._dragging = true;
      this._dragY = e.clientY;
      this._dragX0 = e.clientX;
      // Accumulate in an unsnapped value so stepped params move smoothly between detents.
      this._dragNorm = bridge.get(this.p.key);
      this.classList.add("dragging");
      bridge.beginGesture(this.p.key);
    });
    el.addEventListener("pointermove", (e) => {
      if (!this._dragging) return;
      const side = Math.min(1, Math.abs(e.clientX - this._dragX0) / FINE_PX_FULL);
      const fine = e.shiftKey ? FINE_MAX : 1 + side * (FINE_MAX - 1);
      this.classList.toggle("fine", fine > 1.5);       // readout shows a FINE badge
      const scale = pxFull * fine;
      this._dragNorm = Math.min(1, Math.max(0, this._dragNorm + (this._dragY - e.clientY) / scale));
      this._dragY = e.clientY;
      this.setNorm(this._dragNorm);
    });
    const end = () => {
      if (!this._dragging) return;
      this._dragging = false;
      this.classList.remove("dragging", "fine");
      bridge.endGesture(this.p.key);
    };
    el.addEventListener("pointerup", end);
    el.addEventListener("pointercancel", end);
    el.addEventListener("dblclick", () => this.resetToDefault());
  }

  /** Mouse wheel and arrow keys nudge by one step. */
  enableNudge(el) {
    el.addEventListener("wheel", (e) => {
      if (this.disabled) return;
      e.preventDefault();
      const k = e.shiftKey ? 0.1 : 1;
      this.commit(bridge.get(this.p.key) + Math.sign(-e.deltaY) * this.nudge * k);
    }, { passive: false });
    el.addEventListener("keydown", (e) => {
      if (this.disabled) return;
      const dir = { ArrowUp: 1, ArrowRight: 1, ArrowDown: -1, ArrowLeft: -1 }[e.key];
      if (dir) {
        e.preventDefault();
        this.commit(bridge.get(this.p.key) + dir * this.nudge);
      }
    });
  }

  // --- subclass hooks -------------------------------------------------------
  build() {}
  render(_norm) {}
}
