// Values owned by the interface (appearance, layout...). The host persists them through
// `ui.set` and hands them back in AppState.ui without interpreting them.
//
// Writes are optimistic so sliders and pickers feel instant: the new value lives in a
// local overlay until the host has stored it. The host sends nothing back for these values
// (they can be large): once it has answered, the value joins the copy of AppState.ui held
// here, which is the only truth again.
// If the host does not implement `ui.set` yet, the value is kept for this session only.
import { call } from '../bridge.js';
import { appStore, getState, useApp, applyStatePatch } from '../store.js';
import { createStore, useStoreValue } from './mini-store.js';
import { pushToast } from './toasts.js';
import { t } from './i18n.js';

const overlay = new Map();          // key -> { value, token, settled, local }
const timers = new Map();           // key -> debounce timer
const versionStore = createStore(0);
let tokenSeq = 1;
let soonNoticeShown = false;
let lastUi = null;

const bump = () => versionStore.set(versionStore.get() + 1);
const same = (a, b) => JSON.stringify(a) === JSON.stringify(b);

appStore.subscribe((state) => {
  if (state.ui === lastUi) return;
  lastUi = state.ui;
  let changed = false;
  for (const [key, entry] of overlay) {
    if (entry.settled && !entry.local) {
      overlay.delete(key);
      changed = true;
    }
  }
  if (changed) bump();
});

export function getPref(key, fallback) {
  if (overlay.has(key)) return overlay.get(key).value;
  const ui = getState().ui;
  const value = ui ? ui[key] : undefined;
  return value === undefined ? fallback : value;
}

function send(key, token) {
  const entry = overlay.get(key);
  if (!entry || entry.token !== token) return;
  call('ui.set', { key, value: entry.value }).then(
    () => {
      const cur = overlay.get(key);
      if (!cur || cur.token !== token) return;
      // Stored: the value becomes part of the state held here (null erases, as in the host).
      const ui = getState().ui || {};
      if (!same(ui[key], cur.value)) {
        const next = { ...ui };
        if (cur.value === null || cur.value === undefined) delete next[key];
        else next[key] = cur.value;
        applyStatePatch({ ui: next });
      }
      overlay.delete(key);
      bump();
    },
    (err) => {
      const cur = overlay.get(key);
      if (!cur || cur.token !== token) return;
      if (err && err.code === 'not_implemented') {
        cur.local = true;
        if (!soonNoticeShown) {
          soonNoticeShown = true;
          pushToast({ level: 'info', key: 'prefs-soon', message: t('prefs.notPersisted') });
        }
        return;
      }
      overlay.delete(key);
      bump();
      pushToast({ level: 'error', key: 'prefs-error', message: t('prefs.saveFailed') });
    },
  );
}

/**
 * Stores a UI value. `debounce` (ms) groups rapid changes (slider drag) into one write;
 * the value is visible to the interface immediately either way.
 */
export function setPref(key, value, { debounce = 0 } = {}) {
  const token = tokenSeq++;
  overlay.set(key, { value, token, settled: false, local: false });
  bump();
  clearTimeout(timers.get(key));
  if (debounce > 0) timers.set(key, setTimeout(() => send(key, token), debounce));
  else send(key, token);
}

/** Hook: current value of a UI preference (re-renders on change). */
export function usePref(key, fallback) {
  useApp((s) => s.ui);
  useStoreValue(versionStore);
  return getPref(key, fallback);
}

/** Subscribes to any preference change (overlay or host). Returns an unsubscribe function. */
export function onPrefsChange(fn) {
  const offA = versionStore.subscribe(fn);
  let ui = getState().ui;
  const offB = appStore.subscribe((state) => {
    if (state.ui !== ui) {
      ui = state.ui;
      fn();
    }
  });
  return () => {
    offA();
    offB();
  };
}
