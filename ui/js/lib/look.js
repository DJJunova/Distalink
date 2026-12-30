// What the user chose of the interface's look ("look", kept by the host with ui.set), applied
// through custom properties and data attributes on <html>: every change shows at once.
import { readableOn, normalizeHex, isHex, toHex } from './color.js';
import { getPref, setPref } from './prefs.js';
import { tuneScene } from './scene.js';

export const LOOK_KEY = 'look';

export const ACCENTS = ['#FFFFFF', '#7DF0B4', '#8EC5FF', '#FFC46B', '#FF9F7A', '#F5A3D7', '#C9B6FF', '#D4F53C'];

/** The styles of the picture ("image.look") as a page can show them on a small picture; the video engine has its own. */
export const LOOK_FILTERS = {
  vivid: 'saturate(1.5) contrast(1.08)', cinema: 'contrast(1.14) saturate(0.82) sepia(0.18)', soft: 'contrast(0.86) brightness(1.08) saturate(0.92)',
  visibility: 'brightness(1.34) contrast(0.92)', night: 'brightness(0.7) saturate(0.85)', mono: 'grayscale(1) contrast(1.06)',
};

/** The ground: what darkens the picture and what the panels are made of. */
export const TONES = {
  ink: { ground: [11, 22, 34], panel: [8, 18, 30] },
  black: { ground: [0, 0, 0], panel: [5, 5, 7] },
  graphite: { ground: [20, 20, 23], panel: [17, 17, 20] },
  forest: { ground: [8, 26, 22], panel: [6, 21, 18] },
  plum: { ground: [28, 14, 34], panel: [23, 11, 28] },
};

const SYSTEM = '"Segoe UI Variable Text", "Segoe UI", system-ui, sans-serif';
export const FONTS = { mona: `"Mona Sans", ${SYSTEM}`, system: SYSTEM };

const CHOICES = {
  tone: Object.keys(TONES),
  font: Object.keys(FONTS),
  motion: ['full', 'reduced', 'none'],
  hudStyle: ['pill', 'panel', 'text'],
};
const RANGES = { scale: [85, 130], round: [0, 100], veil: [0, 80], hudOpacity: [40, 100], hudScale: [80, 150] };

export const DEFAULT_LOOK = Object.freeze({
  version: 1, accent: '#FFFFFF', tone: 'ink', font: 'mona', scale: 100, round: 100, veil: 0, motion: 'full', hudStyle: 'pill', hudOpacity: 85, hudScale: 100,
});

/** A complete, valid look whatever was stored or imported. */
export function sanitizeLook(raw) {
  const out = { ...DEFAULT_LOOK };
  if (!raw || typeof raw !== 'object') return out;
  for (const key of Object.keys(CHOICES)) if (CHOICES[key].includes(raw[key])) out[key] = raw[key];
  for (const key of Object.keys(RANGES)) {
    const v = Number(raw[key]);
    if (raw[key] !== null && raw[key] !== '' && Number.isFinite(v)) out[key] = Math.round(Math.min(RANGES[key][1], Math.max(RANGES[key][0], v)));
  }
  if (isHex(raw.accent)) out.accent = normalizeHex(raw.accent);
  return out;
}

export const getLook = () => sanitizeLook(getPref(LOOK_KEY, null));
export const patchLook = (partial, options) => setPref(LOOK_KEY, sanitizeLook({ ...getLook(), ...partial }), options);

/** Puts a look on the page. Returns what the window's own frame needs to match ("host.frame"). */
export function applyLook(look) {
  const root = document.documentElement;
  const tone = TONES[look.tone];
  const vars = {
    '--ink-rgb': tone.ground.join(' '),
    '--panel-rgb': tone.panel.join(' '),
    '--accent': look.accent,
    '--on-accent': readableOn(look.accent) === '#F3F5F8' ? '#FFFFFF' : toHex(tone.ground),
    '--scale': String(look.scale / 100),
    '--round': String(look.round / 100),
    '--font': FONTS[look.font],
    '--hud-alpha': String(look.hudOpacity / 100),
    '--hud-scale': String(look.hudScale / 100),
  };
  for (const name of Object.keys(vars)) root.style.setProperty(name, vars[name]);
  root.dataset.motion = look.motion;
  root.dataset.hud = look.hudStyle;
  tuneScene(look.veil / 100, look.motion === 'full' && !window.matchMedia('(prefers-reduced-motion: reduce)').matches);
  return { background: toHex(tone.ground), dark: true };
}

/** The look of an earlier version of the interface: what still means something is kept. */
export function lookFromBefore(old) {
  if (!old || typeof old !== 'object') return null;
  const { motion, hudStyle, hudScale, hudOpacity, scale } = old;
  // (100 was where the opacity stood by itself: nobody chose it)
  return sanitizeLook({ ...DEFAULT_LOOK, motion, hudStyle, hudScale, scale, ...(hudOpacity !== 100 && { hudOpacity }) });
}

export const exportLook = () => ({ kind: 'distalink.look', version: 1, look: getLook() });

/** Throws Error("format") when it is not a look that was exported. */
export function importLook(data) {
  if (!data || typeof data !== 'object' || data.kind !== 'distalink.look' || typeof data.look !== 'object') throw new Error('format');
  setPref(LOOK_KEY, sanitizeLook(data.look));
}

