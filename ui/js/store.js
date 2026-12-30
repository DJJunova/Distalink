// Application state. The native host owns the truth: this store is only written from
// the result of `app.ready` and from `state` events (see main.js).
//
// Slices are completed with neutral defaults when they arrive, so a host that is still
// being built (missing field, null list, setting not listed) cannot break a screen.
// Nothing is invented: the defaults are the "nothing there" value of each field, and for
// settings the default written in the schema.
import { createStore, useStoreValue } from './lib/mini-store.js';
import { settingDefaults } from './lib/schema.js';

const DEFAULTS = {
  app: { name: 'Distalink', version: '', protocol: '', firstRun: false, mock: false, language: 'fr' },
  system: {
    gpu: { name: '', vendor: 'other', vsrDriver: false, vsrSdk: false, rtxHdr: false, dlss: false, reflex: false, hevc: false, hevc10: false },
    display: { width: 0, height: 0, refreshHz: 0, hdr: false, bits: 8, peakNits: 0, scale: 1 },
    network: [],
    devices: { audioOutput: [], audioInput: [], gpu: [] },
  },
  psn: { signedIn: false, hasAccountId: false, tokenExpiresAt: 0 },
  xbox: { signedIn: false, gamertag: '', login: { phase: 'idle' }, error: '' },
  games: { shown: false, playstation: { linked: false, told: false, list: [] }, xbox: { linked: false, told: false, list: [] } },
  stream: {
    phase: 'idle',
    consoleId: null,
    profileId: null,
    startedAt: 0,
    error: null,
    pinIncorrect: false,
    reconnect: null,
    video: null,
    upscaler: { id: '', label: '', active: false, outWidth: 0, outHeight: 0 },
    output: { hdr: false, bits: 8, rtxHdr: false, reflex: false },
    compare: { enabled: false, split: 0.5 },
    audio: { volume: 100, muted: false },
    mic: { available: false, connected: false, muted: true },
    recording: { active: false, seconds: 0, file: null },
    keyboard: { open: false, text: '' },
    fullscreen: false,
    mouseCaptured: false,
    watch: { armed: false, since: 0, watching: { rumble: false, picture: false, sound: false }, fired: null },
    via: 'lan',
    media: { audio: true, video: true },
    requested: { bitrateKbps: 0 },
  },
};

const isObject = (v) => v !== null && typeof v === 'object' && !Array.isArray(v);
const list = (v) => (Array.isArray(v) ? v : []);

/** One level of defaults, plus the nested objects that screens read directly. */
function complete(defaults, value) {
  if (!isObject(value)) return defaults;
  const out = { ...defaults, ...value };
  for (const key of Object.keys(defaults)) {
    const d = defaults[key];
    if (Array.isArray(d)) out[key] = list(value[key]);
    else if (isObject(d)) out[key] = isObject(value[key]) ? { ...d, ...value[key] } : d;
  }
  return out;
}

/**
 * A setting the host did not list reads as its default in the schema, which is the value
 * the host itself uses for it. One exception, the language: when it is not listed,
 * `app.language` says what is really in use (see syncLanguage in main.js).
 */
function completeSettings(value) {
  const given = isObject(value) ? value : {};
  const out = { ...settingDefaults(), ...given };
  if (given['system.language'] === undefined) delete out['system.language'];
  return out;
}

function normalize(patch) {
  const out = {};
  for (const key of Object.keys(patch)) {
    const value = patch[key];
    if (key === 'consoles') {
      // Consoles the user set aside leave every list at once: screens only ever see
      // `consoles`; `hiddenConsoles` is there for the one place that brings them back.
      const all = list(value);
      out.consoles = all.filter((c) => !c || c.hidden !== true);
      out.hiddenConsoles = all.filter((c) => c && c.hidden === true);
    } else if (key === 'profiles' || key === 'controllers') out[key] = list(value);
    else if (key === 'ui') out[key] = isObject(value) ? value : {};
    else if (key === 'settings') out[key] = completeSettings(value);
    else if (key === 'system') {
      const system = complete(DEFAULTS.system, value);
      system.devices = {
        audioOutput: list(system.devices.audioOutput),
        audioInput: list(system.devices.audioInput),
        gpu: list(system.devices.gpu),
      };
      out[key] = system;
    } else if (key in DEFAULTS) out[key] = complete(DEFAULTS[key], value);
    else out[key] = value;
  }
  return out;
}

const EMPTY = Object.freeze({
  ready: false,
  app: DEFAULTS.app,
  system: DEFAULTS.system,
  settings: {},
  ui: {},
  profiles: [],
  consoles: [],
  hiddenConsoles: [],
  psn: DEFAULTS.psn,
  xbox: DEFAULTS.xbox,
  games: DEFAULTS.games,
  controllers: [],
  stream: DEFAULTS.stream,
});

export const appStore = createStore(EMPTY);

/** Replaces the whole state (result of `app.ready`). */
export function initState(full) {
  const given = isObject(full) ? full : {};
  // `settings` is always completed, even when the host sent none.
  appStore.set({ ...EMPTY, ...normalize({ ...given, settings: given.settings }), ready: true });
}

/** Applies a `state` event: every top-level key present replaces that slice. */
export function applyStatePatch(patch) {
  if (!isObject(patch)) return;
  appStore.set({ ...appStore.get(), ...normalize(patch) });
}

export const getState = () => appStore.get();

/** Hook: `useApp(s => s.consoles)` or `useApp(s => [s.stream, s.settings])`. */
export const useApp = (selector) => useStoreValue(appStore, selector);

/** Hook: true in streamer mode ("system.streamerMode"), where addresses and identifiers are not shown. */
export const useStreamerMode = () => useStoreValue(appStore, (s) => s.settings['system.streamerMode'] === true);

// ---------------------------------------------------------------- session-local UI state
// Things that belong to this window only and are never persisted: which console the
// home hero shows, whether a scan is running, open overlays...
export const sessionStore = createStore({
  selectedConsoleId: null,
  scanning: false,
  paletteOpen: false,
  devOpen: false,
  restarting: null,          // { consoleId, profileId } while a profile switch restarts the session
  streamPanel: false,        // a panel that needs clicks or typing is open over the stream
  mockBright: false,         // preview only: bright sample picture behind the overlay
  diag: null,                // last "net.diag" event of the running diagnostic
  diagTarget: null,
});

export const useSession = (selector) => useStoreValue(sessionStore, selector);
export const setSession = (partial) => sessionStore.patch(partial);
