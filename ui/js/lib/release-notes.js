// The patch notes: the text of the releases published on GitHub, fetched by the host.
import { call } from '../bridge.js';
import { createStore } from './mini-store.js';
import { parseMarkdown, splitAtRules, plainText } from './markdown.js';

export const RELEASES_URL = 'https://github.com/DJJunova/Distalink/releases';

/** status: idle | loading | ready | failed (GitHub did not answer: the copy kept, if any). */
export const notesStore = createStore({ status: 'idle', releases: [] });

/**
 * fetch: "no" (the copy kept by the host), "auto" (asks GitHub unless the user turned the
 * automatic checks off) or "yes". Resolves with the releases, newest first.
 */
export async function loadReleaseNotes(fetch) {
  if (fetch === 'yes') notesStore.set({ ...notesStore.get(), status: 'loading' });
  try {
    const result = await call('app.releaseNotes', { fetch });
    const releases = (result && Array.isArray(result.releases) ? result.releases : []).filter((r) => r && r.version);
    notesStore.set({ status: fetch === 'no' ? notesStore.get().status : result && result.failed ? 'failed' : 'ready', releases });
    return releases;
  } catch (err) {
    console.error('[distalink] patch notes', err);
    notesStore.set({ ...notesStore.get(), status: 'failed' });
    return notesStore.get().releases;
  }
}

/** "0.7.10" against "0.7.9": negative, zero or positive. */
export function compareVersions(a, b) {
  const parts = (v) => String(v).split('-')[0].split('.').map((n) => parseInt(n, 10) || 0);
  const x = parts(a);
  const y = parts(b);
  for (let i = 0; i < Math.max(x.length, y.length); i++) {
    const d = (x[i] || 0) - (y[i] || 0);
    if (d) return d;
  }
  return 0;
}

const WORDS = {
  fr: /(?<![\p{L}])(le|la|les|des|une|est|et|dans|pour|avec|que|sur|du|au)(?![\p{L}])/giu,
  en: /(?<![\p{L}])(the|and|is|of|to|with|for|in|that|from|it|on|by)(?![\p{L}])/giu,
};

function languageOf(blocks) {
  const text = plainText(blocks);
  const count = (lang) => (text.match(WORDS[lang]) || []).length;
  return count('fr') > count('en') ? 'fr' : 'en';
}

/**
 * A release says the same thing in both languages, one after the other, with a rule in
 * between: the part in this language, or the whole text when there is none.
 */
export function notesIn(notes, lang) {
  const blocks = parseMarkdown(notes);
  const parts = splitAtRules(blocks);
  const own = parts.filter((p) => languageOf(p) === lang);
  return own.length && own.length < parts.length ? own.flat() : blocks;
}

/**
 * What to show the first time a version runs: its notes and those of the versions skipped
 * since `seen` (none known: this version's only). Empty when this version is not published.
 */
export function newSince(releases, current, seen) {
  if (!releases.some((r) => r.version === current)) return [];
  if (!seen) return releases.filter((r) => r.version === current);
  return releases.filter((r) => compareVersions(r.version, seen) > 0 && compareVersions(r.version, current) <= 0);
}
