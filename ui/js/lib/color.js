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

export const ON_LIGHT = '#101418';
export const ON_DARK = '#F3F5F8';

/** The readable foreground (near-white or near-black) for a background. */
export function readableOn(bg) {
  return contrast(ON_DARK, bg) >= contrast(ON_LIGHT, bg) ? ON_DARK : ON_LIGHT;
}

