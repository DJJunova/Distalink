// Translations: flat dictionaries, {name} interpolation, plural helper.
import fr from '../../i18n/fr.js';
import en from '../../i18n/en.js';
import { useEffect, useForceUpdate } from './preact.js';

const dicts = { fr, en };
let lang = 'fr';
const subs = new Set();
const pluralRules = {};

export const LANGS = ['fr', 'en'];
export const getLang = () => lang;

export function setLang(next) {
  const value = LANGS.includes(next) ? next : 'fr';
  if (value === lang) return;
  lang = value;
  document.documentElement.lang = lang;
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

export function has(key) {
  return key in dicts[lang] || key in dicts.fr;
}

export function t(key, vars) {
  const dict = dicts[lang];
  const str = dict[key] !== undefined ? dict[key] : dicts.fr[key] !== undefined ? dicts.fr[key] : key;
  return interpolate(str, vars);
}

/** Plural: looks up `key.one` / `key.other` and exposes {n}. */
export function tn(key, n, vars) {
  if (!pluralRules[lang]) pluralRules[lang] = new Intl.PluralRules(lang);
  const cat = pluralRules[lang].select(n) === 'one' ? 'one' : 'other';
  return t(`${key}.${cat}`, { n, ...vars });
}

const NBSP = ' ';

/** Light typographic polish for strings that come from the schema or the host. */
export function typo(str, forLang = lang) {
  if (typeof str !== 'string' || !str) return str || '';
  let out = str.replace(/(\p{L})'(?=\p{L})/gu, '$1’');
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
