// From JT8000_Controller web/js/components/jt-combo.js (MIT, Kris, 19 Dec 2026), unchanged.
// =============================================================================
// jt-combo.js — selector for long option lists (waveforms, filter types).
//
//   <jt-combo param="osc1.wave" width="96" noarrows></jt-combo>
//   noarrows hides the step arrows (narrow spaces; wheel / popup still work).
//
// A small recessed display window with step arrows either side. Click the
// window for a popup list; wheel / arrow keys step. The popup lives on
// document.body so a section's overflow can never clip it.
// =============================================================================
import { JtControl } from "./jt-control.js";

let openPopup = null;              // only one popup at a time, page-wide

function closePopup() {
  openPopup?.remove();
  openPopup = null;
}
document.addEventListener("pointerdown", (e) => {
  if (openPopup && !openPopup.contains(e.target)) closePopup();
});
document.addEventListener("keydown", (e) => {
  if (e.key === "Escape") closePopup();
});

/* Place the popup in the space the window actually has (the plugin window
 * cannot grow to fit it). Opens below the anchor when the whole list fits,
 * otherwise on whichever side has more room, with its height capped to that
 * room (the list scrolls). Kept inside the viewport horizontally too.
 * Page coordinates (absolute on <body>), so it stays put if the page scrolls. */
const POPUP_GAP = 4;           // px between the anchor and the list
const POPUP_EDGE = 6;          // px kept clear of the window edges
function placePopup(list, anchor) {
  const r = anchor.getBoundingClientRect();
  const vw = document.documentElement.clientWidth;
  const vh = window.innerHeight;

  // Natural height, limited only by the CSS max-height (260 px).
  const natural = list.offsetHeight;
  const below = vh - r.bottom - POPUP_GAP - POPUP_EDGE;
  const above = r.top - POPUP_GAP - POPUP_EDGE;
  const down = natural <= below || below >= above;
  const room = Math.max(40, Math.floor(down ? below : above));   // never collapse to nothing
  if (natural > room) list.style.maxHeight = `${room}px`;
  const h = Math.min(natural, room);

  const top = down ? r.bottom + POPUP_GAP : r.top - POPUP_GAP - h;
  const left = Math.min(Math.max(POPUP_EDGE, r.left), Math.max(POPUP_EDGE, vw - list.offsetWidth - POPUP_EDGE));
  list.style.top = `${top + scrollY}px`;
  list.style.left = `${left + scrollX}px`;
  list.classList.toggle("up", !down);
}

export class JtCombo extends JtControl {
  build() {
    this.classList.add("jt-ctl");
    const w = this.getAttribute("width");
    if (w) this.style.setProperty("--combo-w", `${w}px`);
    if (this.hasAttribute("noarrows")) this.classList.add("noarrows");
    this.innerHTML = `
      <div class="jt-legend">${this.legend}</div>
      <div class="combo">
        <button class="combo-step" data-dir="-1" aria-label="Previous">◂</button>
        <div class="combo-window" tabindex="0" role="listbox" aria-label="${this.p.name}">
          <span class="combo-text"></span>
        </div>
        <button class="combo-step" data-dir="1" aria-label="Next">▸</button>
      </div>`;
    this._text = this.querySelector(".combo-text");
    const win = this.querySelector(".combo-window");

    this.querySelectorAll(".combo-step").forEach((b) =>
      b.addEventListener("click", () => {
        if (this.disabled) return;
        this.commit(this._norm + Number(b.dataset.dir) * this.nudge);
      })
    );
    win.addEventListener("click", () => !this.disabled && this.showPopup(win));
    this.enableNudge(win);
  }

  showPopup(anchor) {
    closePopup();
    const n = this.steps;
    const cur = Math.round(this._norm * (n - 1));
    const list = document.createElement("ul");
    list.className = "combo-popup";
    this.p.options.forEach((name, i) => {
      const li = document.createElement("li");
      li.textContent = name;
      if (i === cur) li.className = "current";
      li.addEventListener("click", () => {
        this.commit(i / (n - 1));
        closePopup();
      });
      list.appendChild(li);
    });
    list.style.minWidth = `${anchor.getBoundingClientRect().width}px`;
    document.body.appendChild(list);              // in the DOM first, so it can be measured
    placePopup(list, anchor);
    list.querySelector(".current")?.scrollIntoView({ block: "nearest" });
    openPopup = list;
  }

  render(norm) {
    this._norm = norm;
    this._text.textContent = this.valueText(norm);
  }
}
customElements.define("jt-combo", JtCombo);
