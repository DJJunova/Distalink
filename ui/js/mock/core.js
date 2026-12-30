// Core of the mock backend: state, persistence, command dispatch, shared helpers.
import { hostText } from './strings.js';
import { seedSystem, seedDlss5, seedConsoles, seedControllers, seedCaptures, seedGames, seedLogs, GPU_PRESETS } from './seed.js';

const STORAGE_KEY = 'distalink.mock.v1';
const LEVEL_RANK = { error: 0, warning: 1, info: 2, debug: 3 };
const LOG_LIMIT = { warning: 1, info: 2, verbose: 3 };

export class MockError extends Error {
  constructor(code, message) {
    super(message || code);
    this.code = code;
  }
}

const clone = (value) => (value === undefined ? undefined : JSON.parse(JSON.stringify(value)));

const SCENES = ['valley', 'city', 'dunes', 'sails'];
/** The games last played, as the host tells them: nothing when they are not wanted, or not to be seen. */
const gamesOf = (state, linked) => {
  const shown = state.settings['home.games'] !== false && state.settings['system.streamerMode'] !== true;
  const account = (on, first) => ({ linked: on, told: on, list: shown && on ? seedGames(first) : [] });
  return { shown, playstation: account(linked, 0), xbox: account(state.xbox.signedIn, 5) };
};

/** The last picture of each console, as the host tells it ("scene"). */
const withScenes = (consoles, settings) =>
  consoles.map((c, i) => ({ ...c, scene: { at: c.lastSession && settings['scene.keep'] !== false ? c.lastSession.startedAt : 0, small: `assets/scenes/${SCENES[i % SCENES.length]}-small.jpg` } }));

function loadSaved() {
  try {
    const raw = window.localStorage.getItem(STORAGE_KEY);
    if (!raw) return null;
    const data = JSON.parse(raw);
    return data && data.v === 1 ? data : null;
  } catch {
    return null;
  }
}

export function clearSaved(replacement) {
  try {
    if (replacement) window.localStorage.setItem(STORAGE_KEY, JSON.stringify({ v: 1, ...replacement }));
    else window.localStorage.removeItem(STORAGE_KEY);
  } catch {
    /* storage unavailable: nothing to clear */
  }
}

/**
 * Which method the host really uses. "auto" is video super resolution when the card
 * offers it, else Lanczos; a method this PC cannot run falls back the same way.
 * Ids the host reports: vsr_sdk, vsr_driver, dlss, dlss5, fsr, xess, sharp, lanczos, bicubic, bilinear, nearest.
 */
export function resolveUpscaler(settings, gpu, lang = 'fr', kitReady = false) {
  const labels = {
    vsr_sdk: { fr: 'RTX Video Super Resolution', en: 'RTX Video Super Resolution' },
    vsr_driver: { fr: 'Super résolution du pilote', en: 'Driver super resolution' },
    dlss: { fr: 'DLSS', en: 'DLSS' },
    dlss5: { fr: 'DLSS 5', en: 'DLSS 5' },
    fsr: { fr: 'FSR', en: 'FSR' },
    xess: { fr: 'XeSS', en: 'XeSS' },
    sharp: { fr: 'Lanczos + netteté adaptative', en: 'Lanczos + adaptive sharpening' },
    lanczos: { fr: 'Lanczos', en: 'Lanczos' },
    bicubic: { fr: 'Bicubique', en: 'Bicubic' },
    bilinear: { fr: 'Bilinéaire', en: 'Bilinear' },
    nearest: { fr: 'Pixels nets', en: 'Sharp pixels' },
  };
  const usable = (id) => !!labels[id] && (id !== 'vsr_sdk' || gpu.vsrSdk) && (id !== 'vsr_driver' || gpu.vsrDriver)
    && (id !== 'dlss' || gpu.dlss) && (id !== 'dlss5' || (gpu.dlss5 && kitReady)) && (id !== 'fsr' || gpu.fsr) && (id !== 'xess' || gpu.xess);
  let id = settings['image.upscaler'];
  // (as the host: "auto" is the Lanczos filter unless the smoothest motion was asked for)
  if (id === 'auto' && settings['display.smoothness'] !== 'smooth') id = 'lanczos';
  if (id === 'auto' || !usable(id)) id = gpu.vsrSdk ? 'vsr_sdk' : gpu.vsrDriver ? 'vsr_driver' : 'lanczos';
  // As the host: DLSS, FSR and XeSS follow what enlarged the picture, and say what they are.
  if (id === 'dlss' || id === 'fsr' || id === 'xess') {
    const before = settings['image.enlargeBefore'];
    const first = before === 'off' ? '' : before === 'auto' && gpu.vsrSdk ? 'RTX VSR + ' : 'Lanczos + ';
    const model = { m: 'M', l: 'L', k: 'K' }[settings['image.dlssPreset']] || 'M';
    const name = id === 'dlss' ? `${model === 'K' ? 'DLSS 4' : 'DLSS 4.5'} (${lang === 'en' ? 'model' : 'modèle'} ${model})`
      : id === 'fsr' ? (settings['image.fsrVersion'] === '3' ? 'FSR 3.1.6' : gpu.fsrName || 'FSR') : gpu.xessName || 'XeSS';
    return { id, label: first + name };
  }
  if (id === 'dlss5') return { id, label: `DLSS 5 + ${gpu.vsrSdk ? 'RTX VSR' : 'Lanczos'}` };
  return { id, label: labels[id][lang] || labels[id].fr };
}

/** active:false = an AI upscaler was requested but the driver is not applying it. */
export const isAiUpscaler = (id) => id === 'vsr_sdk' || id === 'vsr_driver' || id === 'dlss' || id === 'dlss5';

export function createCore({ schema, deliver, urlFlags }) {
  const saved = loadSaved();
  const dev = { gpu: 'nvidia', speed: 1, ...((saved && saved.dev) || {}) };
  for (const name of Object.keys(GPU_PRESETS)) if (urlFlags.has(name)) dev.gpu = name;
  if (urlFlags.has('fast')) dev.speed = 6;

  const defaults = {};
  const itemsByKey = {};
  for (const section of schema.sections) {
    for (const group of section.groups) {
      for (const item of group.items) {
        defaults[item.key] = item.default;
        itemsByKey[item.key] = item;
      }
    }
  }

  const firstRun = urlFlags.has('firstrun') || (saved ? saved.firstRun === true : false);
  const settings = { ...defaults, ...((saved && !urlFlags.has('firstrun') && saved.settings) || {}) };
  const lang = settings['system.language'] === 'en' ? 'en' : 'fr';
  const system = seedSystem(dev.gpu);

  const core = {
    schema,
    defaults,
    itemsByKey,
    commands: {},
    dev,
    speed: dev.speed,
    flags: {
      failNextStart: false,
      pinNextStart: false,
      unstable: false,
      game30: false,                                       // the game runs at half the stream's rate
      vsrInactive: false,                                  // RTX VSR requested but not applied by the driver
      noConsole: urlFlags.has('noconsole'),
      reconnectFails: false,
      psnLoginFails: false,
      notImplemented: urlFlags.has('soon') ? '*' : null,   // null | '*' | command name
    },
    overlayInteractive: true,
    streamToken: 0,
    logs: [],
    gamesLinked: !firstRun && !urlFlags.has('nogames') && !(saved && saved.psn && !saved.psn.signedIn), // the list of games of the PlayStation account
    captures: seedCaptures(),
    customProfiles: (saved && !urlFlags.has('firstrun') && saved.profiles) || [],
    // What was changed in the built-in profiles: { id: { key: value } }.
    builtinOverrides: (saved && !urlFlags.has('firstrun') && saved.builtinProfiles) || {},
    flagSubs: new Set(),
    state: null,

    tr(key, vars) {
      return hostText(core.state.app.language, key, vars);
    },

    emit(event, data) {
      const sent = event === 'state' && data.consoles ? { ...data, consoles: withScenes(data.consoles, core.state.settings) } : data;
      deliver(clone(sent === undefined ? { event } : { event, data: sent }));
    },

    emitState(...keys) {
      const patch = {};
      core.state.games = gamesOf(core.state, core.gamesLinked);
      for (const key of [...keys, 'games']) patch[key] = core.state[key];
      core.emit('state', patch);
      core.persist();
    },

    toast(level, message, action) {
      core.emit('toast', action ? { level, message, action } : { level, message });
    },

    log(level, source, message) {
      const line = { time: Date.now(), level, source, message };
      core.logs.push(line);
      if (core.logs.length > 800) core.logs.splice(0, core.logs.length - 800);
      const limit = LOG_LIMIT[core.state ? core.state.settings['system.logLevel'] : 'info'] || 2;
      if (LEVEL_RANK[level] <= limit) core.emit('log', line);
    },

    sleep(ms) {
      return new Promise((resolve) => setTimeout(resolve, Math.max(0, ms / core.speed)));
    },

    setFlag(name, value) {
      core.flags[name] = value;
      for (const fn of [...core.flagSubs]) fn();
    },

    setSpeed(value) {
      core.speed = value;
      core.dev.speed = value;
      core.persist();
      for (const fn of [...core.flagSubs]) fn();
    },

    fail(code, message) {
      throw new MockError(code, message);
    },

    findConsole(id) {
      return core.state.consoles.find((c) => c.id === id) || null;
    },

    profileSummary(values) {
      const codec = values['video.codec'] === 'hevc_hdr' ? 'HEVC HDR' : values['video.codec'] === 'h264' ? 'H.264' : 'HEVC';
      const kb = values['video.bitrate'];
      const rate = kb ? `${String(kb / 1000).replace('.', core.state.app.language === 'fr' ? ',' : '.')} ${core.tr('unit.mbps')}` : core.tr('bitrate.auto');
      return `${values['video.resolution']}p · ${values['video.fps']} ${core.tr('unit.fps')} · ${codec} · ${rate}`;
    },

    /** The profile of every console that has none of its own ("session.defaultProfile"). */
    defaultProfileId() {
      const wanted = core.state.settings ? core.state.settings['session.defaultProfile'] : '';
      const known = schema.builtinProfiles.some((p) => p.id === wanted) || core.customProfiles.some((p) => p.id === wanted);
      return known ? wanted : defaults['session.defaultProfile'] || schema.builtinProfiles[0].id;
    },

    buildProfiles() {
      const language = core.state.app.language;
      const usual = core.defaultProfileId();
      const builtin = schema.builtinProfiles.map((p) => {
        const values = { ...p.values, ...(core.builtinOverrides[p.id] || {}) };
        return {
          id: p.id,
          name: p.name[language] || p.name.fr,
          builtin: true,
          summary: core.profileSummary(values),
          experimental: p.experimental === true,
          default: p.id === usual,
          modified: Object.keys(values).some((key) => values[key] !== p.values[key]),
          values,
        };
      });
      const custom = core.customProfiles.map((p) => ({
        id: p.id,
        name: p.name,
        builtin: false,
        summary: core.profileSummary(p.values),
        experimental: Number(p.values['video.resolution']) > 1080,
        default: p.id === usual,
        modified: false,
        values: { ...p.values },
      }));
      core.state.profiles = [...builtin, ...custom];
    },

    persist() {
      try {
        const overrides = {};
        for (const key of Object.keys(core.state.settings)) {
          if (core.state.settings[key] !== defaults[key]) overrides[key] = core.state.settings[key];
        }
        window.localStorage.setItem(
          STORAGE_KEY,
          JSON.stringify({
            v: 1,
            firstRun: false,
            settings: overrides,
            ui: core.state.ui,
            profiles: core.customProfiles,
            builtinProfiles: core.builtinOverrides,
            consoles: core.state.consoles.map((c) => ({ ...c, status: 'unknown', runningApp: null })),
            psn: core.state.psn,
            xbox: { signedIn: core.state.xbox.signedIn, gamertag: core.state.xbox.gamertag },
            dev: core.dev,
          }),
        );
      } catch {
        /* quota or private mode: the mock simply does not persist */
      }
    },

    idleStream() {
      const up = resolveUpscaler(core.state.settings, core.state.system.gpu, core.state.app.language, core.state.app.dlss5.state === 'ready');
      return {
        phase: 'idle',
        consoleId: null,
        profileId: null,
        startedAt: 0,
        error: null,
        pinIncorrect: false,
        reconnect: null,
        video: null,
        upscaler: { id: up.id, label: up.label, active: false, outWidth: core.state.system.display.width, outHeight: core.state.system.display.height },
        compare: { enabled: false, split: 0.5 },
        audio: { volume: core.state.settings['audio.volume'], muted: false },
        mic: { available: true, connected: false, muted: true },
        recording: { active: false, seconds: 0, file: null },
        keyboard: { open: false, text: '' },
        fullscreen: false,
        mouseCaptured: false,
        watch: { armed: false, since: 0, watching: { rumble: false, picture: false, sound: false }, fired: null },
        via: 'lan',
      };
    },

    async receive(raw) {
      const msg = clone(raw);
      if (!msg || typeof msg.id !== 'number' || typeof msg.cmd !== 'string') return;
      const { id, cmd } = msg;
      const args = msg.args || {};
      // Preference writes are handled in arrival order by the native UI thread.
      if (cmd !== 'ui.set') await core.sleep(cmd === 'app.ready' ? 140 : 25 + Math.random() * 45);
      const ni = core.flags.notImplemented;
      if (cmd !== 'app.ready' && (ni === '*' || ni === cmd)) {
        deliver({ id, ok: false, error: { code: 'not_implemented', message: `${cmd} is not implemented yet` } });
        return;
      }
      const handler = core.commands[cmd];
      if (!handler) {
        deliver({ id, ok: false, error: { code: 'unknown_command', message: `Unknown command ${cmd}` } });
        return;
      }
      try {
        let result = await handler(args);
        if (cmd === 'app.ready') result = { ...result, consoles: withScenes(result.consoles, core.state.settings) };
        deliver(clone(result === undefined ? { id, ok: true } : { id, ok: true, result }));
      } catch (err) {
        const code = err instanceof MockError ? err.code : 'internal';
        if (!(err instanceof MockError)) console.error('[mock]', cmd, err);
        deliver({ id, ok: false, error: { code, message: String((err && err.message) || err) } });
      }
    },
  };

  const useSaved = saved && !urlFlags.has('firstrun') && !firstRun;
  core.state = {
    app: { name: 'Distalink', version: '1.0.0', protocol: 'chiaki-ng 1.10.1', firstRun, mock: true, language: lang, scene: { native: false, ownAt: 0 },
      vfg: { state: 'absent', receivedBytes: 0, totalBytes: 187778681, diskBytes: 213739181, error: null },
      dlss5: seedDlss5(system.gpu.dlss5 === true && !urlFlags.has('dlss5')) },
    system,
    settings,
    ui: (saved && !urlFlags.has('firstrun') && saved.ui) || {},
    profiles: [],
    consoles: firstRun ? [] : useSaved && Array.isArray(saved.consoles) ? saved.consoles : seedConsoles(lang),
    psn: firstRun
      ? { signedIn: false, hasAccountId: false, tokenExpiresAt: 0 }
      : (useSaved && saved.psn) || { signedIn: true, hasAccountId: true, tokenExpiresAt: Date.now() + 52 * 24 * 3600 * 1000 },
    controllers: seedControllers(),
    xbox: { signedIn: false, gamertag: '', login: { phase: 'idle' }, error: '', ...((useSaved && saved.xbox) || {}) },
    stream: null,
  };
  core.state.games = gamesOf(core.state, core.gamesLinked);
  core.state.stream = core.idleStream();
  core.buildProfiles();
  core.logs = seedLogs(core.state.app.version, system.gpu.name);
  core.persist();
  return core;
}
