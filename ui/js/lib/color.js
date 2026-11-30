// Small colour toolbox: parsing, WCAG contrast, mixing, readable foregrounds.

export function isHex(value) {
  return typeof value === 'string' && /^#(?:[0-9a-f]{3}|[0-9a-f]{6})$/i.test(value.trim());
}

export function normalizeHex(value, fallback = '#000000') {
  if (!isHex(value)) return fallback;
  let v = value.trim().toUpperCase();
  if (v.length === 4) v = `#${v[1]}${v[1]}${v[2]}${v[2]}${v[3]}${v[3]}`;
  return v;
}

/** Accepts "#RRGGBB", "#RGB" or "rgb(r, g, b)" / "rgb(r g b / a)" (computed styles). */
export function parseColor(value) {
  if (isHex(value)) {
    const v = normalizeHex(value);
    return [parseInt(v.slice(1, 3), 16), parseInt(v.slice(3, 5), 16), parseInt(v.slice(5, 7), 16)];
  }
  const m = /rgba?\(\s*([\d.]+)[\s,]+([\d.]+)[\s,]+([\d.]+)/i.exec(String(value));
  if (m) return [Number(m[1]), Number(m[2]), Number(m[3])];
  const c = /color\(srgb\s+([\d.]+)\s+([\d.]+)\s+([\d.]+)/i.exec(String(value));
  if (c) return [Number(c[1]) * 255, Number(c[2]) * 255, Number(c[3]) * 255];
  return [0, 0, 0];
}

export function toHex(rgb) {
  return `#${rgb.map((v) => Math.max(0, Math.min(255, Math.round(v))).toString(16).padStart(2, '0')).join('')}`.toUpperCase();
}

function channel(v) {
  const c = v / 255;
  return c <= 0.03928 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
}

export function luminance(color) {
  const [r, g, b] = Array.isArray(color) ? color : parseColor(color);
  return 0.2126 * channel(r) + 0.7152 * channel(g) + 0.0722 * channel(b);
}

export function contrast(a, b) {
  const la = luminance(a);
  const lb = luminance(b);
  return (Math.max(la, lb) + 0.05) / (Math.min(la, lb) + 0.05);
}

/** Mixes two colours: 0 -> a, 1 -> b. */
export function mix(a, b, amount) {
  const ca = Array.isArray(a) ? a : parseColor(a);
  const cb = Array.isArray(b) ? b : parseColor(b);
  return toHex(ca.map((v, i) => v + (cb[i] - v) * amount));
}

export const ON_LIGHT = '#101418';
export const ON_DARK = '#F3F5F8';

/** The readable foreground (near-white or near-black) for a background. */
export function readableOn(bg) {
  return contrast(ON_DARK, bg) >= contrast(ON_LIGHT, bg) ? ON_DARK : ON_LIGHT;
}

/**
 * Moves `fg` towards black or white (whichever helps) until it reaches `min` contrast
 * against `bg`. Returns the original colour when it is already readable.
 */
export function ensureContrast(fg, bg, min = 4.5) {
  const start = normalizeHex(Array.isArray(fg) ? toHex(fg) : fg);
  if (contrast(start, bg) >= min) return start;
  const target = luminance(bg) > 0.4 ? '#000000' : '#FFFFFF';
  for (let i = 1; i <= 20; i++) {
    const candidate = mix(start, target, i / 20);
    if (contrast(candidate, bg) >= min) return candidate;
  }
  return target;
}

/** Everything a tile filled with `bg` needs: foregrounds, inner control colour, rules. */
export function deriveTile(bg) {
  const base = normalizeHex(bg);
  const fg = readableOn(base);
  const dark = fg === ON_DARK;
  return {
    bg: base,
    fg,
    fg2: ensureContrast(mix(fg, base, 0.3), base, 4.6),
    ctl: mix(base, fg, dark ? 0.1 : 0.08),
    ctl2: mix(base, fg, dark ? 0.17 : 0.14),
    line: mix(base, fg, 0.28),
    lineStrong: ensureContrast(mix(base, fg, 0.45), base, 3),
    scheme: dark ? 'dark' : 'light',
  };
}
