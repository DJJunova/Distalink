// Access to data/settings.schema.json: the single description of every native option.
// Settings and profile screens are generated from it.
import { pick, t, getLang } from './i18n.js';
import { fmtNumber, fmtPct } from './format.js';

let schema = null;
let defaults = null;
const byKey = new Map();

export async function loadSchema() {
  if (schema) return schema;
  const res = await fetch('./data/settings.schema.json');
  if (!res.ok) throw new Error(`settings.schema.json: HTTP ${res.status}`);
  const data = await res.json();
  byKey.clear();
  for (const section of data.sections) {
    for (const group of section.groups) {
      for (const item of group.items) {
        byKey.set(item.key, { item, section, group });
      }
    }
  }
  schema = data;
  return schema;
}

export const getSchema = () => schema;
export const getSections = () => (schema ? schema.sections : []);
/** A section by its id, or by an id it used to have (`aliases`: sections merged since). */
export const findSection = (id) => getSections().find((s) => s.id === id || (Array.isArray(s.aliases) && s.aliases.includes(id))) || null;
export const getItem = (key) => (byKey.has(key) ? byKey.get(key).item : null);
export const getItemContext = (key) => byKey.get(key) || null;
/** The sections the settings screen lists: a section with a `page` lives on that screen. */
export const settingsSections = () => getSections().filter((s) => !s.page);
/** Where a setting is shown: { item, section, group, page } ("settings" or the screen of its section). */
export function homeOf(key) {
  const ctx = byKey.get(key);
  return ctx ? { ...ctx, page: ctx.section.page || 'settings' } : null;
}
export const defaultOf = (key) => (byKey.has(key) ? byKey.get(key).item.default : undefined);
export const isProfileItem = (item) => item.scope === 'profile';

/** The default of every setting, by key: the value of a key the host has not listed. */
export function settingDefaults() {
  if (!schema) return {};
  if (!defaults) {
    defaults = {};
    for (const [key, entry] of byKey) defaults[key] = entry.item.default;
    Object.freeze(defaults);
  }
  return defaults;
}

/** Sections reduced to the items of one scope ("profile" or "global"); empty groups dropped. */
export function sectionsForScope(scope) {
  const out = [];
  for (const section of getSections()) {
    const groups = [];
    for (const group of section.groups) {
      const items = group.items.filter((it) => (scope === 'profile' ? isProfileItem(it) : !isProfileItem(it)));
      if (items.length) groups.push({ ...group, items });
    }
    if (groups.length) out.push({ ...section, groups });
  }
  return out;
}

/** true when every item of the section lives in profiles. */
export function isProfileOnlySection(section) {
  return section.groups.every((g) => g.items.every(isProfileItem));
}

/** Reads a capability path such as "gpu.vsrDriver" in AppState.system. */
export function capability(system, path) {
  if (!path) return true;
  let node = system;
  for (const part of path.split('.')) {
    if (node == null) return false;
    node = node[part];
  }
  return node === true;
}

/** The first capability of `needs` (a path or a list of paths) the machine does not have, or null. */
export function missingCapability(system, needs) {
  if (!needs) return null;
  for (const path of Array.isArray(needs) ? needs : [needs]) if (!capability(system, path)) return path;
  return null;
}

/** The capabilities of NVIDIA's SDKs, and those of FSR and XeSS, arrive after the native probe completes. */
export function capabilityPending(system, path) {
  if (system?.gpu?.rtxPending === true && ['gpu.vsrSdk', 'gpu.dlss', 'gpu.rtxHdr'].includes(path)) return true;
  return system?.gpu?.upscalersPending === true && ['gpu.fsr', 'gpu.xess'].includes(path);
}

/** The entries of a `requires` (of an item or of an option) the current values do not meet. */
export function unmetRequires(requires, getValue) {
  const unmet = [];
  if (!requires || !getValue) return unmet;
  for (const key of Object.keys(requires)) {
    const allowed = requires[key];
    if (!allowed.includes(getValue(key))) unmet.push({ key, allowed });
  }
  return unmet;
}

/**
 * Why an option of an enum cannot be chosen (or null when it can): "soon", "needs" (the
 * machine lacks something) or "requires" (another setting's value excludes it).
 * `getValue(key)` is only needed for the last.
 */
export function optionBlock(option, system, getValue) {
  if (option.status === 'soon') return 'soon';
  if (missingCapability(system, option.needs)) return 'needs';
  if (unmetRequires(option.requires, getValue).length) return 'requires';
  return null;
}

/**
 * State of an item for the current machine and values.
 * `getValue(key)` returns the value of another setting (used by `requires`).
 */
export function itemState(item, system, getValue) {
  const soon = item.status === 'soon';
  const needsMissing = missingCapability(system, item.needs);
  const unmet = unmetRequires(item.requires, getValue);
  return {
    soon,
    experimental: item.experimental === true,
    needsMissing,
    unmet,
    editable: !soon && !needsMissing && unmet.length === 0,
  };
}

export function optionLabel(item, value) {
  if (!item || !item.options) return String(value);
  const opt = item.options.find((o) => o.value === value);
  return opt ? pick(opt.label) : String(value);
}

/** Sentence explaining an unmet `requires`: « Actif quand "Souris" est sur "Stick droit". » */
export function describeRequires(unmet) {
  return unmet
    .map(({ key, allowed }) => {
      const other = getItem(key);
      if (!other) return '';
      const values = allowed.map((v) => formatValue(other, v)).join(t('common.or'));
      return t('settings.requires', { setting: pick(other.label), values });
    })
    .filter(Boolean)
    .join(' ');
}

const NBSP = ' ';

function decimalsOf(step) {
  const s = String(step == null ? 1 : step);
  const i = s.indexOf('.');
  return i === -1 ? 0 : s.length - i - 1;
}

/** Human readable value of a setting, with its unit. */
export function formatValue(item, value) {
  if (!item) return String(value);
  switch (item.type) {
    case 'bool':
      return value ? t('common.on') : t('common.off');
    case 'enum':
      return optionLabel(item, value);
    case 'int':
    case 'float': {
      if (typeof value !== 'number' || !Number.isFinite(value)) return '–';
      if (value === 0 && item.zeroLabel) return pick(item.zeroLabel);
      if (item.format === 'percent') {
        const d = Math.max(0, decimalsOf(item.step) - 2);
        return fmtPct(value * 100, d);
      }
      if (item.unit === 'kb/s' && value >= 1000) {
        const mb = value / 1000;
        return `${fmtNumber(mb, mb % 1 === 0 ? 0 : 1)}${NBSP}${t('unit.mbps')}`;
      }
      const d = decimalsOf(item.step);
      const sign = item.min < 0 && value > 0 ? '+' : '';
      const num = `${sign}${fmtNumber(value, d)}`.replace('-', '−');
      if (!item.unit) return num;
      if (item.unit === '°') return `${num}°`;
      // (French puts a space before the sign, English none)
      if (item.unit === '%') return `${num}${getLang() === 'fr' ? NBSP : ''}%`;
      const unit = item.unit === 'kb/s' ? t('unit.kbps') : item.unit;
      return `${num}${NBSP}${unit}`;
    }
    case 'profile':
      return value ? String(value) : t('settings.profile.same');
    case 'keymap':
      return t('settings.keymapDefault');
    case 'padmap':
      return t('settings.padmapDefault');
    case 'device':
      return value ? String(value) : t('settings.deviceDefault');
    case 'path':
      return value ? String(value) : item.placeholder ? pick(item.placeholder) : '–';
    case 'hotkey':
      return value ? String(value) : t('settings.hotkeyNone');
    default:
      return String(value);
  }
}

/** Text used by the search box for one item. */
export function searchText(item, system) {
  const parts = [item.key, item.label && item.label.fr, item.label && item.label.en, item.help && item.help.fr, item.help && item.help.en];
  if (item.options) for (const o of item.options) {
    if (o.status !== 'soon' && !missingCapability(system, o.needs)) parts.push(o.label && o.label.fr, o.label && o.label.en);
  }
  return parts.filter(Boolean).join(' ');
}

/** Lower-case, accent-free form for matching. */
export function fold(str) {
  return String(str || '')
    .normalize('NFD')
    .replace(/[̀-ͯ]/g, '')
    .toLowerCase();
}

/** Summary line of profile values, mirrored on what the host generates. */
export function profileSummary(values) {
  const res = values['video.resolution'];
  const fps = values['video.fps'];
  const codecItem = getItem('video.codec');
  const codec = values['video.codec'];
  const codecLabel = codec === 'hevc' ? 'HEVC' : codec === 'hevc_hdr' ? 'HEVC HDR' : codec === 'h264' ? 'H.264' : optionLabel(codecItem, codec);
  const bitrate = values['video.bitrate'];
  const parts = [`${res}p`, `${fps}${NBSP}${t('unit.fps')}`, codecLabel];
  parts.push(bitrate ? `${fmtNumber(bitrate / 1000, bitrate % 1000 === 0 ? 0 : 1)}${NBSP}${t('unit.mbps')}` : t('profiles.bitrateAuto'));
  return parts.join(' · ');
}
