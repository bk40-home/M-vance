// From JT8000_Controller web/js/components/jt-wheel.js (MIT, Kris, 19 Dec 2026), unchanged.
// =============================================================================
// jt-wheel.js — on-screen pitch bend and mod wheels (system column, 10 Dec 2026).
//
//   <jt-wheel kind="bend" label="BEND"></jt-wheel>   springs back to centre on release
//   <jt-wheel kind="mod"  label="MOD"></jt-wheel>    stays where it is left; double-click -> 0
//
// For playing without a controller (S2a). Drag up/down (mouse or touch, pointer
// capture), the mouse wheel (MOD only) or the arrow keys. Values are MIDI, not
// parameters (S6a): MOD 0..127 (CC1), BEND 0..16383 (centre 8192); they go out
// through bridge.perf() only when they change, at most once per animation
// frame, and are never saved. A wheel from elsewhere (a real controller, the
// host) moves the on-screen one through the plugin's status feed (wheel.mod /
// wheel.bend) — display only, nothing is sent back.
//
// Cost: one transform per change; no animation loop except the ~80 ms
// spring-back of BEND.
// =============================================================================
import { bridge } from "../bridge/bridge.js";

const SPRING_MS = 80;          // BEND back to centre after release
const ECHO_HOLD_MS = 250;      // ignore the status feed this long after our own send
const TRAVEL = 0.9;            // a drag of 90 % of the wheel's height = full range

export class JtWheel extends HTMLElement {
  connectedCallback() {
    if (this._built) return;
    this._built = true;

    this._kind = this.getAttribute("kind") === "bend" ? "bend" : "mod";
    this._max = this._kind === "bend" ? 16383 : 127;
    this._rest = this._kind === "bend" ? 8192 : 0;
    this._v = this._rest;
    this._sentAt = 0;
    const label = this.getAttribute("label") ?? this._kind.toUpperCase();

    this.innerHTML = `
      <div class="wheel" tabindex="0" role="slider" aria-label="${label}"
           aria-valuemin="0" aria-valuemax="${this._max}">
        <div class="wheel-ribs"></div>
        <div class="wheel-mark"></div>
      </div>
      <div class="jt-legend">${label}</div>`;
    this._wheel = this.querySelector(".wheel");
    this._ribs = this.querySelector(".wheel-ribs");
    this._mark = this.querySelector(".wheel-mark");

    // --- drag ------------------------------------------------------------
    this._wheel.addEventListener("pointerdown", (e) => {
      e.preventDefault();
      this._wheel.setPointerCapture(e.pointerId);
      this._wheel.focus({ preventScroll: true });
      cancelAnimationFrame(this._spring);
      this._spring = 0;
      this._held = true;
      this._y0 = e.clientY;
      this._v0 = this._v;
      // getBoundingClientRect is in screen px, so the canvas scale is included.
      this._px = this._wheel.getBoundingClientRect().height * TRAVEL;
    });
    this._wheel.addEventListener("pointermove", (e) => {
      if (!this._held) return;
      const d = (this._y0 - e.clientY) / this._px;          // up = more
      this.setValue(this._v0 + d * this._max);
    });
    const release = () => {
      if (!this._held) return;
      this._held = false;
      if (this._kind === "bend") this.springBack();
    };
    this._wheel.addEventListener("pointerup", release);
    this._wheel.addEventListener("pointercancel", release);
    this._wheel.addEventListener("lostpointercapture", release);

    // --- double-click: back to rest ----------------------------------------
    this._wheel.addEventListener("dblclick", () => this.setValue(this._rest));

    // --- mouse wheel: MOD only (a bend that springs back needs a hand on it) -
    this._wheel.addEventListener("wheel", (e) => {
      if (this._kind !== "mod") return;
      e.preventDefault();
      this.setValue(this._v + (e.deltaY < 0 ? 4 : -4));
    }, { passive: false });

    // --- keys ----------------------------------------------------------------
    this._wheel.addEventListener("keydown", (e) => {
      const step = this._kind === "bend" ? 512 : 4;
      if (e.key === "ArrowUp") { this.setValue(this._v + step); e.preventDefault(); e.stopPropagation(); }
      if (e.key === "ArrowDown") { this.setValue(this._v - step); e.preventDefault(); e.stopPropagation(); }
    });
    this._wheel.addEventListener("keyup", (e) => {
      if (this._kind === "bend" && (e.key === "ArrowUp" || e.key === "ArrowDown")) this.springBack();
    });

    // --- follow wheels from elsewhere (display only) ---------------------------
    this._unsub = bridge.onStatus((st) => {
      const w = st?.wheel?.[this._kind];
      if (typeof w !== "number" || w < 0) return;
      if (this._held || this._spring || performance.now() - this._sentAt < ECHO_HOLD_MS) return;
      this.setValue(w, false);
    });

    this.render();
  }

  disconnectedCallback() {
    this._unsub?.();
    cancelAnimationFrame(this._spring);
    cancelAnimationFrame(this._raf);
    // Never leave a bend hanging when the page goes away.
    if (this._kind === "bend" && this._v !== this._rest) bridge.perf("bend", this._rest);
  }

  /** New value (clamped, whole numbers). send = false: display only. */
  setValue(v, send = true) {
    v = Math.max(0, Math.min(this._max, Math.round(v)));
    if (v === this._v) return;
    this._v = v;
    this.render();
    if (!send) return;
    this._sentAt = performance.now();
    if (!this._raf) {
      this._raf = requestAnimationFrame(() => {        // one message per frame at most
        this._raf = 0;
        bridge.perf(this._kind, this._v);
      });
    }
  }

  /** BEND: glide back to exactly 8192 over SPRING_MS, then send the centre. */
  springBack() {
    const from = this._v, t0 = performance.now();
    if (from === this._rest) return;
    const step = (now) => {
      const k = Math.min(1, (now - t0) / SPRING_MS);
      const eased = 1 - (1 - k) * (1 - k);
      this.setValue(k >= 1 ? this._rest : from + (this._rest - from) * eased);
      this._spring = k >= 1 ? 0 : requestAnimationFrame(step);
    };
    this._spring = requestAnimationFrame(step);
  }

  render() {
    const n = this._v / this._max;                       // 0 bottom .. 1 top
    // The mark travels inside the slot; the ribs roll with it (looks like a wheel).
    this._mark.style.top = `calc((100% - 12px) * ${(1 - n).toFixed(4)} + 3px)`;   // 3 px inset, 6 px mark
    this._ribs.style.backgroundPositionY = `${(n * 36).toFixed(1)}px`;
    this._wheel.setAttribute("aria-valuenow", String(this._v));
  }
}
customElements.define("jt-wheel", JtWheel);
