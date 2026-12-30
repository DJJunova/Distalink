// What is behind the interface: the last picture of the console shown, drawn by the program
// under the page. The page says which console, and how dark each edge is where its texts stand
// (Backdrop.h: at the edge, at a first distance, that distance, the distance where it ends; the
// distances are shares of the window). A plain browser draws the same with an image and
// gradients (components/mock-scene.js).
import { call, on, isMock } from '../bridge.js';
import { getPref } from './prefs.js';
import { mainConsole } from './domain.js';
import { createStore } from './mini-store.js';
import { useEffect } from './preact.js';

const NONE = [0, 0, 0, 0];
export const LOOKS = {
  /** The home: the console at the left, the others along the bottom. */
  home: { left: [0.66, 0.44, 0.36, 0.6], bottom: [0.9, 0.62, 0.22, 0.46], top: [0.5, 0.26, 0.07, 0.17], right: NONE },
  /** The settings that are seen on the picture: only their list is on it. */
  picture: { left: [0.82, 0.6, 0.18, 0.36], bottom: NONE, top: [0.55, 0.28, 0.07, 0.17], right: NONE },
  /** The other settings, the captures: a page to read. */
  page: { left: [0.4, 0.2, 0.2, 0.5], bottom: NONE, top: [0.4, 0.2, 0.07, 0.17], right: NONE, veil: 0.34, blur: 1 },
  /** Pairing, first steps. */
  flow: { left: NONE, bottom: NONE, top: [0.5, 0.26, 0.07, 0.17], right: NONE, veil: 0.42, blur: 0.85 },
  /** On the way to the game: a few words at the bottom. */
  join: { left: [0.4, 0.25, 0.3, 0.6], bottom: [0.94, 0.74, 0.34, 0.72], top: [0.5, 0.26, 0.07, 0.17], right: NONE },
};

export const sceneStore = createStore({ console: null, look: LOOKS.home, split: null });
let veil = 0;
let fade = 220;
let last = '';
let wanted = null;

function send() {
  if (!wanted) return;
  const { console: id, name, home } = wanted;
  const base = LOOKS[name] || LOOKS.home;
  const look = { ...base, veil: Math.min(0.92, 1 - (1 - (base.veil || 0)) * (1 - veil)) };
  const key = JSON.stringify([id, look, home]);
  if (key === last) return;
  last = key;
  sceneStore.patch({ console: id, look });
  if (!isMock()) call('scene.show', { console: id || '', look, fade, home }).catch(() => {});
}

/** The console the interface shows: the one chosen, the one always first, or the last shown. */
export function shownConsole(consoles, selectedId) {
  const last = getPref('host.scene', null);
  return mainConsole(consoles, selectedId || (last && !consoles.some((c) => c.pinned) ? last.console : null));
}

/** @param name one of LOOKS. home: shown again at once at the next start. */
export function showScene(id, name, { home = false } = {}) {
  wanted = { console: id || '', name, home };
  send();
}

/** The user's own part: darker everywhere (0 to 0.9), and whether things move. */
export function tuneScene(userVeil, moves) {
  veil = Math.max(0, Math.min(0.9, userVeil));
  fade = moves ? 220 : 0;
  send();
}

// ------------------------------------------------------------------ the settings seen on the picture
/** What the last change of the picture's settings costs, as the host measured it (null: being
 *  measured; failed: it cannot be shown here). */
export const previewStore = createStore({ upscaler: '', ms: null });
on('preview', (data) => previewStore.set(data && !data.measuring ? { upscaler: data.upscaler, ms: data.upscaleMs } : { upscaler: '', ms: null }));

let splitSent = 0;
let splitTimer = 0;
/** Where the picture received ends and the picture shown begins: a share of the window's width. */
export function moveSplit(split) {
  sceneStore.patch({ split });
  const send = () => {
    splitSent = performance.now();
    call('preview.split', { split: sceneStore.get().split }).catch(() => {});
  };
  clearTimeout(splitTimer);
  // (the host draws at most once per refresh: no need to tell it more often)
  const wait = 8 - (performance.now() - splitSent);
  if (wait <= 0) send();
  else splitTimer = setTimeout(send, wait);
}

/** While mounted, the picture behind goes through what the stream's would, received at the left. */
export function usePreview(split) {
  useEffect(() => {
    sceneStore.patch({ split });
    call('preview.start', { split }).catch(() => previewStore.set({ upscaler: '', ms: null, failed: true }));
    return () => {
      clearTimeout(splitTimer);
      sceneStore.patch({ split: null });
      previewStore.set({ upscaler: '', ms: null });
      call('preview.stop').catch(() => {});
    };
  }, []);
}
