// Appearance model: one flat object stored with `ui.set` under "appearance", applied
// through CSS custom properties and data attributes on <html> so changes are instant.
// Presets are plain token sets over the same model, not separate interfaces.
import { deriveTile, ensureContrast, contrast, normalizeHex, isHex, parseColor, toHex } from './color.js';
import { getPref, setPref } from './prefs.js';

export const APPEARANCE_KEY = 'appearance';
export const BG_IMAGE_KEY = 'backgroundImage';
export const LAYOUT_KEY = 'homeLayout';
export const CONSOLE_STYLES_KEY = 'consoleStyles';

export const ACCENT_SWATCHES = [
  '#4B3FE4', '#0F62FE', '#0B7A55', '#C2410C', '#B4236C', '#7A3FF2',
  '#6AA5FF', '#4ADE80', '#FF9F5A', '#D4F53C', '#FF6A3D', '#7DE3FF',
];

export const HERO_SWATCHES = ['#101418', '#1F2A44', '#0B3B2E', '#3B1D4A', '#4A1D1D', '#F3F5F8'];

const BRICOLAGE = '"Bricolage Grotesque", "Segoe UI Variable Display", "Segoe UI", system-ui, sans-serif';
const INTER = '"Inter", "Segoe UI Variable Text", "Segoe UI", system-ui, sans-serif';
const MONO = '"JetBrains Mono", "Cascadia Mono", Consolas, monospace';
const SYSTEM = '"Segoe UI Variable Text", "Segoe UI", system-ui, sans-serif';
const SYSTEM_DISPLAY = '"Segoe UI Variable Display", "Segoe UI", system-ui, sans-serif';

export const FONT_PAIRS = {
  'bricolage-inter': { display: BRICOLAGE, body: INTER, weight: 700, tracking: '-0.03em' },
  inter: { display: INTER, body: INTER, weight: 700, tracking: '-0.035em' },
  bricolage: { display: BRICOLAGE, body: BRICOLAGE, weight: 700, tracking: '-0.03em' },
  'mono-inter': { display: MONO, body: INTER, weight: 700, tracking: '-0.06em' },
  'bricolage-system': { display: BRICOLAGE, body: SYSTEM, weight: 700, tracking: '-0.03em' },
  system: { display: SYSTEM_DISPLAY, body: SYSTEM, weight: 600, tracking: '-0.02em' },
};

const ENUMS = {
  theme: ['light', 'dark', 'auto'],
  palette: ['bento', 'carbone', 'signal'],
  heroMode: ['ink', 'accent', 'surface', 'custom'],
  density: ['compact', 'comfortable', 'airy'],
  fonts: Object.keys(FONT_PAIRS),
  numerals: ['proportional', 'mono'],
  nav: ['top', 'side'],
  bgKind: ['plain', 'pattern', 'image'],
  bgPattern: ['dots', 'grid', 'lines'],
  motion: ['full', 'reduced', 'none'],
  hudStyle: ['pill', 'panel', 'text'],
  menuPosition: ['dock', 'right', 'center'],
  menuTile: ['s', 'm', 'l'],
};

const RANGES = {
  radius: [0, 32],
  scale: [90, 130],
  bgDim: [0, 90],
  hudOpacity: [40, 100],
  hudScale: [80, 150],
};

export const DEFAULT_APPEARANCE = Object.freeze({
  version: 1,
  theme: 'light',
  palette: 'bento',
  accent: '#4B3FE4',
  heroMode: 'ink',
  heroColor: '#101418',
  radius: 28,
  density: 'comfortable',
  scale: 100,
  fonts: 'bricolage-inter',
  numerals: 'proportional',
  nav: 'top',
  bgKind: 'plain',
  bgPattern: 'dots',
  bgDim: 40,
  motion: 'full',
  hudStyle: 'pill',
  hudOpacity: 100,
  hudScale: 100,
  menuPosition: 'dock',
  menuTile: 'm',
});

/** One-click looks. Each one only sets the keys that define the look. */
export const PRESETS = {
  'bento-light': {
    theme: 'light', palette: 'bento', accent: '#4B3FE4', heroMode: 'ink', radius: 28,
    density: 'comfortable', fonts: 'bricolage-inter', numerals: 'proportional', nav: 'top',
    hudStyle: 'pill', menuPosition: 'dock',
  },
  'bento-dark': {
    theme: 'dark', palette: 'bento', accent: '#6457F0', heroMode: 'ink', radius: 28,
    density: 'comfortable', fonts: 'bricolage-inter', numerals: 'proportional', nav: 'top',
    hudStyle: 'pill', menuPosition: 'dock',
  },
  carbone: {
    theme: 'dark', palette: 'carbone', accent: '#6AA5FF', heroMode: 'surface', radius: 10,
    density: 'compact', fonts: 'inter', numerals: 'mono', nav: 'side',
    hudStyle: 'panel', menuPosition: 'right',
  },
  signal: {
    theme: 'dark', palette: 'signal', accent: '#D4F53C', heroMode: 'surface', radius: 8,
    density: 'comfortable', fonts: 'bricolage-inter', numerals: 'mono', nav: 'top',
    hudStyle: 'panel', menuPosition: 'dock',
  },
};

export const PRESET_IDS = Object.keys(PRESETS);

/** Returns a complete, valid appearance whatever was stored or imported. */
export function sanitizeAppearance(raw) {
  const out = { ...DEFAULT_APPEARANCE };
  if (!raw || typeof raw !== 'object') return out;
  for (const key of Object.keys(ENUMS)) {
    if (ENUMS[key].includes(raw[key])) out[key] = raw[key];
  }
  for (const key of Object.keys(RANGES)) {
    const v = Number(raw[key]);
    if (Number.isFinite(v)) out[key] = Math.round(Math.min(RANGES[key][1], Math.max(RANGES[key][0], v)));
  }
  if (isHex(raw.accent)) out.accent = normalizeHex(raw.accent);
  if (isHex(raw.heroColor)) out.heroColor = normalizeHex(raw.heroColor);
  return out;
}

export const getAppearance = () => sanitizeAppearance(getPref(APPEARANCE_KEY));

/** Changes some keys of the appearance. `debounce` is for slider drags. */
export function patchAppearance(partial, options) {
  setPref(APPEARANCE_KEY, sanitizeAppearance({ ...getAppearance(), ...partial }), options);
}

export function applyPreset(id) {
  if (PRESETS[id]) patchAppearance(PRESETS[id]);
}

/** Id of the preset the current appearance matches exactly, or null ("custom"). */
export function activePreset(appearance) {
  for (const id of PRESET_IDS) {
    const preset = PRESETS[id];
    if (Object.keys(preset).every((k) => preset[k] === appearance[k])) return id;
  }
  return null;
}

const darkQuery = window.matchMedia('(prefers-color-scheme: dark)');

export function resolveTheme(appearance) {
  if (appearance.theme === 'auto') return darkQuery.matches ? 'dark' : 'light';
  return appearance.theme;
}

export function onSystemThemeChange(fn) {
  darkQuery.addEventListener('change', fn);
  return () => darkQuery.removeEventListener('change', fn);
}

// The palettes live in CSS (tokens.css). To compute contrasts we read the resolved
// colours back through probe elements placed inside #app.
let probes = null;

function probeColors() {
  if (!probes) {
    const host = document.getElementById('app');
    probes = {};
    for (const name of ['surface', 'ink', 'ground', 'surface-2']) {
      const el = document.createElement('span');
      el.hidden = true;
      el.setAttribute('aria-hidden', 'true');
      el.style.color = `var(--${name})`;
      host.appendChild(el);
      probes[name] = el;
    }
  }
  const read = (name) => toHex(parseColor(getComputedStyle(probes[name]).color));
  return { surface: read('surface'), ink: read('ink'), ground: read('ground'), surface2: read('surface-2') };
}

function setVars(style, vars) {
  for (const name of Object.keys(vars)) style.setProperty(name, vars[name]);
}

/** Writes the whole appearance to the document. Cheap enough to run on every change. */
export function applyAppearance(appearance, bgImage) {
  const root = document.documentElement;
  const a = appearance;
  const data = root.dataset;
  data.theme = resolveTheme(a);
  data.palette = a.palette;
  data.density = a.density;
  data.numerals = a.numerals;
  data.nav = a.nav;
  data.motion = a.motion;
  data.hero = a.heroMode;
  data.bg = a.bgKind === 'image' && !bgImage ? 'plain' : a.bgKind;
  data.pattern = a.bgPattern;
  data.hud = a.hudStyle;
  data.menu = a.menuPosition;
  data.menuTile = a.menuTile;

  const style = root.style;
  const fonts = FONT_PAIRS[a.fonts] || FONT_PAIRS['bricolage-inter'];
  setVars(style, {
    '--ui-scale': String(a.scale / 100),
    '--radius': `${a.radius / 10}rem`,
    '--font-display': fonts.display,
    '--font-body': fonts.body,
    '--display-weight': String(fonts.weight),
    '--display-tracking': fonts.tracking,
    '--bg-image': bgImage ? `url("${bgImage}")` : 'none',
    '--bg-dim': String(a.bgDim / 100),
    '--hud-opacity': String(a.hudOpacity / 100),
    '--hud-scale': String(a.hudScale / 100),
  });

  const base = probeColors();
  const accent = deriveTile(a.accent);
  setVars(style, {
    '--accent': accent.bg,
    '--on-accent': accent.fg,
    '--accent-fill': accent.bg,
    '--on-accent-fill': accent.fg,
    '--on-accent-2': accent.fg2,
    '--accent-ctl': accent.ctl,
    '--accent-ctl-2': accent.ctl2,
    '--accent-line': accent.lineStrong,
    '--accent-scheme': accent.scheme,
    '--accent-text': ensureContrast(a.accent, base.surface, 4.5),
    '--accent-text-2': ensureContrast(a.accent, base.surface2, 4.5),
  });

  let heroBg = base.ink;
  if (a.heroMode === 'accent') heroBg = a.accent;
  else if (a.heroMode === 'custom') heroBg = a.heroColor;
  else if (a.heroMode === 'surface') heroBg = base.surface;
  const hero = deriveTile(heroBg);
  const accentReadable = contrast(a.accent, hero.bg) >= 1.7;
  setVars(style, {
    '--hero-bg': hero.bg,
    '--hero-fg': hero.fg,
    '--hero-fg-2': hero.fg2,
    '--hero-ctl': hero.ctl,
    '--hero-ctl-2': hero.ctl2,
    '--hero-line': hero.line,
    '--hero-line-strong': hero.lineStrong,
    '--hero-scheme': hero.scheme,
    '--hero-primary-bg': accentReadable ? accent.bg : hero.fg,
    '--hero-primary-fg': accentReadable ? accent.fg : hero.bg,
    '--hero-accent-text': ensureContrast(a.accent, hero.bg, 4.5),
  });

  // What the native window frame needs to match the page (contract: ui.set "host.frame").
  return { background: base.ground, dark: data.theme === 'dark' };
}

// ------------------------------------------------------------------ background image
const MAX_IMAGE_FILE_BYTES = 12 * 1024 * 1024;
const MAX_DATA_URL_CHARS = 1_400_000;

function loadImage(file) {
  return new Promise((resolve, reject) => {
    const url = URL.createObjectURL(file);
    const img = new Image();
    img.onload = () => {
      URL.revokeObjectURL(url);
      resolve(img);
    };
    img.onerror = () => {
      URL.revokeObjectURL(url);
      reject(new Error('decode'));
    };
    img.src = url;
  });
}

/**
 * Turns a user file into a data URL small enough to be stored with the settings.
 * Rejects with an Error whose message is "type", "size", "decode" or "tooLarge".
 */
export async function imageFileToDataUrl(file) {
  if (!file || !/^image\/(png|jpeg|webp|avif|bmp|gif)$/i.test(file.type)) throw new Error('type');
  if (file.size > MAX_IMAGE_FILE_BYTES) throw new Error('size');
  const img = await loadImage(file);
  const attempts = [[2560, 0.84], [1920, 0.8], [1600, 0.72], [1280, 0.66]];
  for (const [maxSide, quality] of attempts) {
    const ratio = Math.min(1, maxSide / Math.max(img.naturalWidth, img.naturalHeight));
    const canvas = document.createElement('canvas');
    canvas.width = Math.max(1, Math.round(img.naturalWidth * ratio));
    canvas.height = Math.max(1, Math.round(img.naturalHeight * ratio));
    const ctx = canvas.getContext('2d');
    ctx.drawImage(img, 0, 0, canvas.width, canvas.height);
    const url = canvas.toDataURL('image/jpeg', quality);
    if (url.length <= MAX_DATA_URL_CHARS) return url;
  }
  throw new Error('tooLarge');
}

export function isStorableImage(value) {
  return typeof value === 'string' && /^data:image\/(png|jpeg|webp);base64,/i.test(value) && value.length <= MAX_DATA_URL_CHARS;
}

// ------------------------------------------------------------------ home layout
export const TILE_SIZES = ['s', 'm', 'l'];

export const DEFAULT_LAYOUT = Object.freeze([
  { id: 'hero', size: 'l', hidden: false },
  { id: 'consoles', size: 's', hidden: false },
  { id: 'shortcuts', size: 'l', hidden: false },
  { id: 'network', size: 's', hidden: false },
  { id: 'image', size: 's', hidden: false },
  { id: 'controller', size: 's', hidden: false },
  { id: 'sessions', size: 'm', hidden: false },
  { id: 'hotkeys', size: 'm', hidden: false },
]);
export const HOME_TILES = DEFAULT_LAYOUT.map((tile) => tile.id);

export function sanitizeLayout(raw) {
  const out = [];
  const seen = new Set();
  if (Array.isArray(raw)) {
    for (const entry of raw) {
      if (!entry || !HOME_TILES.includes(entry.id) || seen.has(entry.id)) continue;
      seen.add(entry.id);
      out.push({ id: entry.id, size: TILE_SIZES.includes(entry.size) ? entry.size : 's', hidden: entry.hidden === true });
    }
  }
  // Keep the saved arrangement intact when upgrading from the original seven tiles.
  for (const def of DEFAULT_LAYOUT) {
    if (!seen.has(def.id)) out.push({ ...def, hidden: def.id === 'hotkeys' && seen.size > 0 });
  }
  return out;
}

export const getLayout = () => sanitizeLayout(getPref(LAYOUT_KEY));
export const saveLayout = (layout) => setPref(LAYOUT_KEY, sanitizeLayout(layout));

// ------------------------------------------------------------------ per-console style
export const CONSOLE_GLYPHS = ['letter', 'console', 'tv', 'sofa', 'bed', 'desk', 'gamepad', 'star', 'home', 'bolt'];
export const CONSOLE_COLORS = ['', '#4B3FE4', '#0F62FE', '#0B7A55', '#C2410C', '#B4236C', '#7A3FF2', '#0E7C86', '#8A6A00', '#101418'];

export function sanitizeConsoleStyles(raw) {
  const out = {};
  if (!raw || typeof raw !== 'object') return out;
  for (const id of Object.keys(raw)) {
    const s = raw[id];
    if (!s || typeof s !== 'object' || !/^[0-9A-Za-z:._-]{1,80}$/.test(id)) continue;
    out[id] = {
      color: isHex(s.color) ? normalizeHex(s.color) : '',
      glyph: CONSOLE_GLYPHS.includes(s.glyph) ? s.glyph : 'letter',
      letter: typeof s.letter === 'string' ? [...s.letter.trim()].slice(0, 2).join('') : '',
    };
  }
  return out;
}

export const getConsoleStyles = () => sanitizeConsoleStyles(getPref(CONSOLE_STYLES_KEY));

export function setConsoleStyle(id, style) {
  const all = getConsoleStyles();
  all[id] = { ...(all[id] || { color: '', glyph: 'letter', letter: '' }), ...style };
  setPref(CONSOLE_STYLES_KEY, sanitizeConsoleStyles(all));
}

// ------------------------------------------------------------------ export / import / reset
export function exportAppearance() {
  return {
    kind: 'distalink.appearance',
    version: 1,
    exportedAt: new Date().toISOString(),
    appearance: getAppearance(),
    homeLayout: getLayout(),
    consoleStyles: getConsoleStyles(),
    backgroundImage: getPref(BG_IMAGE_KEY, null) || null,
  };
}

/** Validates an exported file and applies it. Throws Error("format") when it is not one. */
export function importAppearance(data) {
  if (!data || typeof data !== 'object' || data.kind !== 'distalink.appearance' || typeof data.appearance !== 'object') {
    throw new Error('format');
  }
  setPref(APPEARANCE_KEY, sanitizeAppearance(data.appearance));
  if (data.homeLayout) setPref(LAYOUT_KEY, sanitizeLayout(data.homeLayout));
  if (data.consoleStyles) setPref(CONSOLE_STYLES_KEY, sanitizeConsoleStyles(data.consoleStyles));
  setPref(BG_IMAGE_KEY, isStorableImage(data.backgroundImage) ? data.backgroundImage : null);
}

export function resetAppearance() {
  setPref(APPEARANCE_KEY, { ...DEFAULT_APPEARANCE });
  setPref(LAYOUT_KEY, DEFAULT_LAYOUT.map((x) => ({ ...x })));
  setPref(CONSOLE_STYLES_KEY, {});
  setPref(BG_IMAGE_KEY, null);
}
