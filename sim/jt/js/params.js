// From JT8000_Controller web/js/params.js (MIT, Kris, 19 Dec 2026), unchanged.
// =============================================================================
// params.js — parameter lookup, value laws and display formatting.
//
// The UI works in NORMALISED values (0..1) everywhere, exactly like the host
// and the APVTS do. Engineering units (Hz, ms, slope, index) are only used for
// display. The three curves match PluginProcessor.cpp jtRange() bit-for-bit:
//   lin  — straight min..max
//   log  — JUCE skew with the geometric mean at norm 0.5 (setSkewForCentre)
//   seg2 — two straight segments meeting at `mid` when norm == 0.5
// Select / Int / Toggle params snap to whole steps.
// =============================================================================
import { PARAMS, SECTIONS } from "./gen/params.gen.js";

export { SECTIONS };

/** key -> param descriptor. Built once at load. */
const BY_KEY = new Map(PARAMS.map((p) => [p.key, p]));

/** Look up a param by dotted key. Throws so a typo in markup fails loudly. */
export function param(key) {
  const p = BY_KEY.get(key);
  if (!p) throw new Error(`Unknown param key: ${key}`);
  return p;
}

/** True if the key is in this page's param table. */
export function hasParam(key) {
  return BY_KEY.has(key);
}

/** All params, in table order. */
export function allParams() {
  return PARAMS;
}

/** Number of discrete steps for stepped params; 0 for continuous. */
export function stepCount(p) {
  if (p.type === "select") return Math.max(1, p.options.length);
  if (p.type === "toggle") return 2;
  if (p.type === "int") return Math.round(p.max - p.min) + 1;
  return 0;
}

/** JUCE skew factor for a log param (geometric centre at 0.5). Cached per param. */
function skewOf(p) {
  if (p._skew === undefined) {
    const centre = Math.sqrt(p.min * p.max);
    p._skew = Math.log(0.5) / Math.log((centre - p.min) / (p.max - p.min));
  }
  return p._skew;
}

/** Normalised 0..1 -> engineering value. */
export function toEng(p, norm) {
  const t = Math.min(1, Math.max(0, norm));
  const steps = stepCount(p);
  if (steps) return p.min + Math.round(t * (steps - 1));     // index / int / 0-1
  switch (p.curve) {
    case "log":
      if (p.min > 0 && p.max > p.min)
        return p.min + (p.max - p.min) * Math.exp(Math.log(t) / skewOf(p));
      break;
    case "seg2":
      return t <= 0.5 ? p.min + (p.mid - p.min) * (t / 0.5)
                      : p.mid + (p.max - p.mid) * ((t - 0.5) / 0.5);
  }
  return p.min + (p.max - p.min) * t;
}

/** Engineering value -> normalised 0..1. */
export function toNorm(p, eng) {
  const steps = stepCount(p);
  if (steps) return steps > 1 ? (Math.round(eng - p.min)) / (steps - 1) : 0;
  const v = Math.min(p.max, Math.max(p.min, eng));
  switch (p.curve) {
    case "log":
      if (p.min > 0 && p.max > p.min)
        return Math.pow((v - p.min) / (p.max - p.min), skewOf(p));
      break;
    case "seg2":
      return v <= p.mid ? 0.5 * (v - p.min) / (p.mid - p.min)
                        : 0.5 + 0.5 * (v - p.mid) / (p.max - p.mid);
  }
  return (v - p.min) / (p.max - p.min);
}

/** Snap a normalised value to the param's step lattice (no-op if continuous). */
export function snapNorm(p, norm) {
  const steps = stepCount(p);
  if (!steps || steps < 2) return Math.min(1, Math.max(0, norm));
  return Math.round(Math.min(1, Math.max(0, norm)) * (steps - 1)) / (steps - 1);
}

/** Default as normalised value. */
export function defaultNorm(p) {
  return toNorm(p, p.def);
}

/** Human-readable value, e.g. "1.25 kHz", "113 ms", "SAW", "+0.20". */
export function format(p, norm) {
  const v = toEng(p, norm);
  if (p.type === "select") return p.options[Math.round(v - p.min)] ?? "?";
  if (p.type === "toggle") return v >= 0.5 ? "ON" : "OFF";
  if (p.type === "int") return (p.bipolar && v > 0 ? "+" : "") + Math.round(v);

  switch (p.unit) {
    case "Hz":
      return v >= 1000 ? `${(v / 1000).toFixed(v >= 10000 ? 1 : 2)} kHz` : `${v.toFixed(v >= 100 ? 0 : 1)} Hz`;
    case "ms":
      return v >= 1000 ? `${(v / 1000).toFixed(2)} s` : `${v.toFixed(v >= 100 ? 0 : 1)} ms`;
    case "norm":
      // Normalised params show as percent (unipolar) or signed (bipolar).
      return p.bipolar ? `${v > 0 ? "+" : ""}${(v * 100).toFixed(0)}` : `${(v * 100).toFixed(0)}%`;
    default:
      return `${v.toFixed(2)}${p.unit ? " " + p.unit : ""}`;
  }
}
