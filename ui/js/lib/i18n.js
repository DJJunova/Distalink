// Translations: flat dictionaries, {name} interpolation, plural helper. Only the dictionary of
// the language in use is loaded (both hold the same keys: tools/check_ui.py says so).
import { useEffect, useForceUpdate } from './preact.js';

const LOADERS = { fr: () => import('../../i18n/fr.js'), en: () => import('../../i18n/en.js') };
const LAST = 'distalink.lang'; // (the language of the last run: its dictionary is on its way before the host answers)
let dict = {};
let lang = '';
let wanted = '';
const subs = new Set();
const pluralRules = {};

export const LANGS = ['fr', 'en'];
export const getLang = () => lang || 'fr';

const known = (value) => (LANGS.includes(value) ? value : 'fr');

/** Starts loading the dictionary most likely needed. */
export function preloadLang() {
  let last = 'fr';
  try { last = localStorage.getItem(LAST) || 'fr'; } catch { /* (no storage: French) */ }
  return LOADERS[known(last)]();
}

/** Resolves once this language is the one in use. */
export async function setLang(next) {
  const value = known(next);
  if (value === wanted) return;
  wanted = value;
  const loaded = (await LOADERS[value]()).default;
  if (wanted !== value) return; // (another one was asked for meanwhile)
  dict = loaded;
  lang = value;
  document.documentElement.lang = lang;
  try { localStorage.setItem(LAST, lang); } catch { /* (it is only a hint) */ }
  for (const fn of [...subs]) fn(lang);
}

export function onLangChange(fn) {
  subs.add(fn);
  return () => subs.delete(fn);
}

/** Re-renders the calling component when the language changes. */
export function useLang() {
  const force = useForceUpdate();
  useEffect(() => onLangChange(force), []);
  return lang;
}

function interpolate(str, vars) {
  if (!vars) return str;
  return str.replace(/\{(\w+)\}/g, (m, k) => (vars[k] === undefined || vars[k] === null ? m : String(vars[k])));
}

export const has = (key) => key in dict;

export function t(key, vars) {
  const str = dict[key];
  return str === undefined ? key : interpolate(str, vars);
}

/** Plural: looks up `key.one` / `key.other` and exposes {n}. */
export function tn(key, n, vars) {
  if (!pluralRules[lang]) pluralRules[lang] = new Intl.PluralRules(getLang());
  const cat = pluralRules[lang].select(n) === 'one' ? 'one' : 'other';
  return t(`${key}.${cat}`, { n, ...vars });
}

const NBSP = '\u00a0';

/** Light typographic polish for strings that come from the schema or the host. */
export function typo(str, forLang = lang) {
  if (typeof str !== 'string' || !str) return str || '';
  let out = str.replace(/(\p{L})'(?=\p{L})/gu, '$1\u2019');
  out = out.replace(/(\d) (ms|s|kb\/s|Mb\/s|Gb\/s|i\/s|fps|Hz|GHz|bits|%)(?![\p{L}\d])/gu, `$1${NBSP}$2`);
  if (forLang === 'fr') {
    out = out.replace(/ ([:;!?»])/g, `${NBSP}$1`).replace(/« /g, `«${NBSP}`);
  }
  return out;
}

/** Picks the current language out of a {fr, en} label. */
export function pick(label) {
  if (label == null) return '';
  if (typeof label === 'string') return typo(label);
  const value = label[lang] !== undefined ? label[lang] : label.fr !== undefined ? label.fr : label.en;
  return typo(value || '');
}
