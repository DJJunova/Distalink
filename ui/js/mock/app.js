// Mock commands: app.*, settings.*, ui.*, profiles.*, psn.*
import { resolveUpscaler, isAiUpscaler } from './core.js';
import { seedDlss5 } from './seed.js';

function validateSetting(core, key, value) {
  const item = core.itemsByKey[key];
  if (!item) core.fail('unknown_setting', `Unknown setting ${key}`);
  if (item.status === 'soon') core.fail('not_implemented', `${key} is not available yet`);
  switch (item.type) {
    case 'bool':
      if (typeof value !== 'boolean') core.fail('invalid_args', `${key} expects a boolean`);
      return value;
    case 'int':
    case 'float': {
      if (typeof value !== 'number' || !Number.isFinite(value)) core.fail('invalid_args', `${key} expects a number`);
      let v = Math.min(item.max, Math.max(item.min, value));
      if (item.minNonZero && v > 0 && v < item.minNonZero) v = item.minNonZero;
      if (item.type === 'int') v = Math.round(v);
      return v;
    }
    case 'enum': {
      const opt = item.options.find((o) => o.value === value);
      if (!opt) core.fail('invalid_args', `${key}: unknown option ${value}`);
      if (opt.status === 'soon') core.fail('not_implemented', `${key}: option ${value} is not available yet`);
      for (const path of opt.needs ? [].concat(opt.needs) : []) {
        let node = core.state.system;
        for (const part of path.split('.')) node = node ? node[part] : undefined;
        if (node !== true) core.fail('unsupported', `${key}: option ${value} needs ${path}`);
      }
      // An option another setting's value excludes (two combinations cannot be the same).
      for (const other of Object.keys(opt.requires || {})) {
        if (!opt.requires[other].includes(core.state.settings[other])) core.fail('unsupported', `${key}: option ${value} is excluded by ${other}`);
      }
      return value;
    }
    case 'device': {
      if (typeof value !== 'string') core.fail('invalid_args', `${key} expects a device id`);
      const list = (core.state.system.devices && core.state.system.devices[item.deviceKind]) || [];
      // "" always means "system default" and is not part of the list.
      if (value !== '' && !list.some((d) => d.id === value)) core.fail('invalid_args', `${key}: unknown device`);
      return value;
    }
    case 'keymap':
    case 'padmap': {
      // { name: text }: a key map is always complete, a button map only lists what changed.
      if (!value || typeof value !== 'object' || Array.isArray(value)) core.fail('invalid_args', `${key} expects an object`);
      const keymap = item.type === 'keymap';
      const out = {};
      for (const name of keymap ? Object.keys(item.default) : item.sources) {
        const text = value[name];
        if (text === undefined) {
          if (keymap) out[name] = item.default[name];
          continue;
        }
        if (typeof text !== 'string') core.fail('invalid_args', `${key}.${name} expects text`);
        const allowed = keymap ? text === '' || item.codes.includes(text) : item.targets.includes(text);
        if (!allowed) core.fail('invalid_args', `${key}.${name}: value not allowed`);
        if (keymap || text !== name) out[name] = text;
      }
      return out;
    }
    case 'profile': {
      // A setting that names a profile names one that exists; "" only where having none is a choice.
      if (typeof value !== 'string') core.fail('invalid_args', `${key} expects a profile id`);
      if ((value !== '' || item.required) && !core.state.profiles.some((p) => p.id === value)) core.fail('invalid_args', `${key}: unknown profile`);
      return value;
    }
    default:
      if (typeof value !== 'string') core.fail('invalid_args', `${key} expects a string`);
      return value;
  }
}

function afterSettingChange(core, keys) {
  const s = core.state;
  const touched = new Set(['settings']);
  if (keys.includes('system.language')) {
    s.app = { ...s.app, language: s.settings['system.language'] === 'en' ? 'en' : 'fr' };
    core.buildProfiles();
    touched.add('app');
    touched.add('profiles');
  }
  if (keys.includes('session.defaultProfile')) {
    // The list of profiles says which one is the default.
    core.buildProfiles();
    touched.add('profiles');
  }
  // The quick menu and the swipe toggle cannot share a combination: the toggle gives way.
  if ((keys.includes('input.menuChord') || keys.includes('input.dpadTouchChord')) && keys.length === 1) {
    const menu = s.settings['input.menuChord'];
    if (menu !== 'off' && menu === s.settings['input.dpadTouchChord']) {
      s.settings = { ...s.settings, 'input.dpadTouchChord': core.defaults['input.dpadTouchChord'] };
      core.toast('info', core.tr('toast.chordTaken'));
    }
  }
  if (keys.includes('audio.volume')) {
    s.stream = { ...s.stream, audio: { ...s.stream.audio, volume: s.settings['audio.volume'] } };
    touched.add('stream');
  }
  if (keys.includes('image.upscaler') || keys.includes('system.language')) {
    const up = resolveUpscaler(s.settings, s.system.gpu, s.app.language, s.app.dlss5.state === 'ready');
    const active = s.stream.phase === 'streaming' && !(isAiUpscaler(up.id) && core.flags.vsrInactive);
    s.stream = { ...s.stream, upscaler: { ...s.stream.upscaler, id: up.id, label: up.label, active } };
    touched.add('stream');
  }
  core.emitState(...touched);
}

export function registerAppCommands(core) {
  const c = core.commands;

  c['app.ready'] = () => {
    core.log('info', 'ui', 'interface ready');
    return core.state;
  };

  c['system.probeGraphics'] = () => {}; // Demo GPU capabilities are already known.
  c['app.window'] = ({ action }) => {
    if (!['minimize', 'maximize', 'restore', 'close', 'toggleFullscreen'].includes(action)) core.fail('invalid_args', 'Unknown window action');
    // "restore" first leaves fullscreen, as the host does.
    if (action === 'toggleFullscreen' || (action === 'restore' && core.state.stream.fullscreen)) {
      core.state.stream = { ...core.state.stream, fullscreen: !core.state.stream.fullscreen };
      core.emitState('stream');
      return;
    }
    core.toast('info', core.tr('toast.preview.window'));
  };

  c['app.openPath'] = ({ kind }) => {
    if (!['logs', 'captures', 'data'].includes(kind)) core.fail('invalid_args', 'Unknown folder');
    core.log('info', 'shell', `open folder: ${kind}`);
    core.toast('info', core.tr('toast.preview.folder'));
  };

  c['app.openExternal'] = ({ url }) => {
    if (typeof url !== 'string' || !/^https:\/\//i.test(url)) core.fail('invalid_args', 'Only https links can be opened');
    core.log('info', 'shell', `open external link: ${url}`);
    core.toast('info', core.tr('toast.preview.external'));
  };

  c['app.quit'] = () => {
    core.toast('info', core.tr('toast.preview.quit'));
  };

  // Xbox: the preview shows a code, "signs in" a few seconds later and lists one console.
  const XBOX_CONSOLE = {
    id: 'xbox-F4000PREVIEW',
    name: 'Xbox du salon',
    platform: 'xbox',
    kind: 'Xbox',
    model: 'Xbox Series X',
    registered: true,
    status: 'standby',
    host: '',
    manual: false,
    firmware: '',
    lastSeen: Date.now(),
    pinned: false,
    hidden: false,
    internetPlay: false,
    runningApp: null,
    defaultProfileId: null,
    lastSession: null,
    streamingOff: false,
  };
  const setXbox = (patch) => {
    core.state.xbox = { ...core.state.xbox, ...patch };
    core.emitState('xbox');
  };
  const listXbox = (on) => {
    const others = core.state.consoles.filter((x) => x.platform !== 'xbox');
    core.state.consoles = on ? [...others, { ...XBOX_CONSOLE }] : others;
    core.emitState('consoles');
  };
  let xboxTimers = [];
  c['xbox.login'] = () => {
    xboxTimers.forEach(clearTimeout);
    setXbox({ login: { phase: 'starting' } });
    xboxTimers = [
      setTimeout(() => setXbox({ login: { phase: 'code', userCode: 'DLNK4K24', verificationUri: 'https://www.microsoft.com/link', expiresAt: Date.now() + 900000 } }), 700),
      setTimeout(() => setXbox({ login: { phase: 'signingIn' } }), 7000),
      setTimeout(() => {
        setXbox({ signedIn: true, gamertag: 'Joueur Distalink', login: { phase: 'done' } });
        listXbox(true);
        core.persist();
        core.toast('success', core.tr('toast.preview.xbox'));
      }, 8200),
    ];
  };
  c['xbox.loginCancel'] = () => {
    xboxTimers.forEach(clearTimeout);
    setXbox({ login: { phase: 'idle' } });
  };
  c['xbox.logout'] = () => {
    setXbox({ signedIn: false, gamertag: '', login: { phase: 'idle' } });
    listXbox(false);
    core.persist();
  };
  c['xbox.refresh'] = () => {
    if (core.state.xbox.signedIn) listXbox(true);
  };

  // Updates: the preview pretends that a newer version is published.
  const setUpdate = (update) => {
    core.state.app = { ...core.state.app, update: { current: core.state.app.version, ...update } };
    core.emitState('app');
  };
  const PREVIEW_UPDATE = { latest: '1.1.0', sizeBytes: 104_000_000, url: 'https://github.com/DJJunova/Distalink/releases/latest' };
  c['app.update.check'] = () => {
    const update = core.state.app.update || {};
    if (['checking', 'downloading', 'installing'].includes(update.state)) return;
    setUpdate({ state: 'checking' });
    setTimeout(() => setUpdate({ state: 'available', checkedAt: Date.now(), ...PREVIEW_UPDATE }), 900);
  };
  // NVIDIA Video Frame Generation: its files, "downloaded" in a few seconds.
  let vfgTimer = 0;
  const setVfg = (vfg) => {
    core.state.app = { ...core.state.app, vfg: { ...core.state.app.vfg, ...vfg } };
    core.emitState('app');
  };
  c['vfg.install'] = ({ licenceAccepted } = {}) => {
    if (core.state.system.gpu.vfg !== true) core.fail('card', 'No card for it');
    if (licenceAccepted !== true) core.fail('invalid_args', 'licenceAccepted');
    clearInterval(vfgTimer);
    setVfg({ state: 'downloading', receivedBytes: 0, error: null });
    vfgTimer = setInterval(() => {
      const { receivedBytes, totalBytes } = core.state.app.vfg;
      const next = Math.min(totalBytes, receivedBytes + totalBytes / 12);
      if (next < totalBytes) setVfg({ receivedBytes: next });
      else {
        clearInterval(vfgTimer);
        setVfg({ state: 'ready', receivedBytes: totalBytes });
      }
    }, 250);
  };
  c['vfg.cancel'] = () => {
    clearInterval(vfgTimer);
    setVfg({ state: 'absent', receivedBytes: 0 });
  };
  c['vfg.remove'] = () => {
    clearInterval(vfgTimer);
    core.state.settings = { ...core.state.settings, 'image.frameGenEngine': 'distalink' };
    core.emitState('settings');
    setVfg({ state: 'absent', receivedBytes: 0 });
  };
  // DLSS 5: its library, "downloaded" in a few seconds once it is chosen. (?dlss5: not there at
  // first; ?dlss5=network, =other...: that is how it fails, the first time)
  let dlss5Timer = 0, dlss5Fails = new URLSearchParams(window.location.search).get('dlss5');
  const setDlss5 = (kit) => {
    core.state.app = { ...core.state.app, dlss5: { ...core.state.app.dlss5, ...kit } };
    core.emitState('app');
  };
  const endDlss5 = () => {
    clearInterval(dlss5Timer);
    setDlss5(dlss5Fails ? { state: 'error', error: dlss5Fails } : seedDlss5(true));
    dlss5Fails = null;
  };
  c['dlss5.fetch'] = () => {
    if (core.state.system.gpu.dlss5 !== true) core.fail('card', 'No card for it');
    if (core.state.app.dlss5.version) return;
    clearInterval(dlss5Timer);
    setDlss5({ state: 'downloading', receivedBytes: 0, error: null });
    dlss5Timer = setInterval(() => {
      const { receivedBytes, totalBytes } = core.state.app.dlss5;
      const next = receivedBytes + totalBytes / 12;
      if (next < totalBytes * (dlss5Fails ? 0.4 : 1)) setDlss5({ receivedBytes: next });
      else endDlss5();
    }, 250);
  };
  c['dlss5.add'] = ({ path } = {}) => {
    if (core.state.system.gpu.dlss5 !== true) core.fail('card', 'No card for it');
    if (!path) core.fail('invalid_args', 'path');
    setDlss5({ state: 'adding', error: null });
    setTimeout(endDlss5, 900);
  };
  c['dlss5.remove'] = () => {
    clearInterval(dlss5Timer);
    if (core.state.settings['image.upscaler'] === 'dlss5') core.state.settings = { ...core.state.settings, 'image.upscaler': 'auto' };
    core.state.app = { ...core.state.app, dlss5: seedDlss5(false) };
    core.emitState('settings', 'app');
  };
  // Patch notes: made-up ones, written the way the releases are (English, a rule, French).
  const release = (version, day, en, fr) => ({
    version, name: `Distalink ${version}`, publishedAt: `${day}T12:00:00Z`,
    url: `https://github.com/DJJunova/Distalink/releases/tag/v${version}`, notes: `${en}\r\n\r\n---\r\n\r\n${fr}\r\n`,
  });
  c['app.releaseNotes'] = () => ({
    fetchedAt: Date.now(),
    failed: false,
    releases: [
      release('1.1.0', '2027-01-10', '## A coming version\r\n\r\nThis is what the **next** version would bring.', '## Une version à venir\r\n\r\nVoici ce que la **prochaine** version apporterait.'),
      release(core.state.app.version, '2026-12-22', '## Patch notes\r\n\r\n- The first item of the list, with `code`\r\n- The second, with a [link](https://github.com/DJJunova/Distalink)\r\n\r\n| Method | Delay |\r\n| --- | --- |\r\n| Lanczos | 4.1 ms |', '## Patch notes\r\n\r\n- Le premier point de la liste, avec du `code`\r\n- Le second, avec un [lien](https://github.com/DJJunova/Distalink)\r\n\r\n| Méthode | Délai |\r\n| --- | --- |\r\n| Lanczos | 4,1 ms |'),
      release('0.7.0', '2026-12-06', '## An older version\r\n\r\nThe text of an older version.', '## Une version plus ancienne\r\n\r\nLe texte d’une version plus ancienne.'),
    ],
  });
  c['app.update.install'] = () => {
    const update = core.state.app.update || {};
    if (!['available', 'ready'].includes(update.state)) core.fail('invalid_state', 'No update to install');
    let progress = 0;
    const step = () => {
      progress = Math.min(1, progress + 0.2);
      if (progress < 1) {
        setUpdate({ ...update, state: 'downloading', progress });
        setTimeout(step, 350);
      } else {
        setUpdate({ ...update, state: 'installing' });
        setTimeout(() => {
          setUpdate({ ...update, state: 'ready', installAtExit: false });
          core.toast('info', core.tr('toast.preview.update'));
        }, 900);
      }
    };
    step();
  };

  c['settings.set'] = ({ key, value }) => {
    const clean = validateSetting(core, key, value);
    core.state.settings = { ...core.state.settings, [key]: clean };
    core.log('debug', 'settings', `${key} = ${JSON.stringify(clean)}`);
    afterSettingChange(core, [key]);
    if (key === 'image.upscaler' && clean === 'dlss5' && core.state.app.dlss5.state === 'absent') c['dlss5.fetch']();
  };

  c['settings.reset'] = ({ key }) => {
    if (key) {
      if (!(key in core.defaults)) core.fail('unknown_setting', `Unknown setting ${key}`);
      core.state.settings = { ...core.state.settings, [key]: core.defaults[key] };
      afterSettingChange(core, [key]);
      return;
    }
    core.state.settings = { ...core.defaults };
    // The stream settings are those of the built-in profiles: they go back to their own values too.
    core.builtinOverrides = {};
    core.log('info', 'settings', 'all settings reset to defaults');
    afterSettingChange(core, Object.keys(core.defaults));
  };

  c['ui.set'] = ({ key, value }) => {
    if (typeof key !== 'string' || !key) core.fail('invalid_args', 'ui.set needs a key');
    const next = { ...core.state.ui };
    if (value === null || value === undefined) delete next[key];
    else next[key] = value;
    core.state.ui = next;
    core.persist();
    // (no `state` event: the host stores these values and sends nothing back)
  };

  // ---------------------------------------------------------------- what is behind the interface
  c['scene.show'] = () => {};
  c['scene.choose'] = ({ remove, data } = {}) => {
    core.state.app = { ...core.state.app, scene: { native: false, ownAt: remove ? 0 : Date.now() } };
    if (!remove && !data) core.state.settings = { ...core.state.settings, 'scene.background': 'own' };
    core.emitState('app', 'settings');
    return { chosen: !remove };
  };
  let measured = '';
  let previewing = 0;
  const measure = () => {
    const up = resolveUpscaler(core.state.settings, core.state.system.gpu, core.state.app.language, core.state.app.dlss5.state === 'ready');
    const cost = { lanczos: 0.1, bilinear: 0.1, bicubic: 0.1, nearest: 0.1, sharp: 0.2, vsr_sdk: 3.7, vsr_driver: 3.4, dlss: 8.9, dlss5: 6.4, fsr: 5.7, xess: 5.9 }[up.id];
    if (up.id === measured) return;
    measured = up.id;
    core.emit('preview', { measuring: true });
    const token = ++previewing;
    setTimeout(() => {
      if (token === previewing) core.emit('preview', { measuring: false, upscaler: up.id, upscaleMs: cost, sourceWidth: 1920, sourceHeight: 1080, outWidth: 3840, outHeight: 2160 });
    }, 900);
  };
  c['preview.start'] = () => {
    measured = '';
    measure();
  };
  c['preview.split'] = () => {};
  c['preview.stop'] = () => {
    previewing++;
    measured = 'off';
  };
  const setSetting = c['settings.set'];
  c['settings.set'] = async (args) => {
    const result = await setSetting(args);
    if (measured && measured !== 'off' && String(args.key).startsWith('image.')) measure();
    return result;
  };

  c['ui.overlay'] = ({ interactive }) => {
    core.overlayInteractive = interactive === true;
    for (const fn of [...core.flagSubs]) fn();
  };

  // ---------------------------------------------------------------- profiles
  const cleanValues = (values) => {
    const out = {};
    for (const key of Object.keys(core.itemsByKey)) {
      const item = core.itemsByKey[key];
      if (item.scope !== 'profile') continue;
      out[key] = values && values[key] !== undefined ? validateSetting(core, key, values[key]) : item.default;
    }
    return out;
  };

  /** Only the values given, checked: an existing profile keeps the others as they are. */
  const givenValues = (values) => {
    const out = {};
    for (const key of Object.keys(values || {})) {
      const item = core.itemsByKey[key];
      if (item && item.scope === 'profile') out[key] = validateSetting(core, key, values[key]);
    }
    return out;
  };

  c['profiles.save'] = ({ profile }) => {
    if (!profile) core.fail('invalid_args', 'profiles.save needs a profile');
    // A built-in profile keeps its name: only its values change.
    const builtin = core.schema.builtinProfiles.find((p) => p.id === profile.id);
    if (builtin) {
      const merged = { ...builtin.values, ...(core.builtinOverrides[builtin.id] || {}), ...givenValues(profile.values) };
      const changed = {};
      for (const key of Object.keys(merged)) if (merged[key] !== builtin.values[key]) changed[key] = merged[key];
      core.builtinOverrides = { ...core.builtinOverrides, [builtin.id]: changed };
      core.buildProfiles();
      core.emitState('profiles');
      core.log('info', 'settings', `built-in profile adjusted: ${builtin.id}`);
      return { id: builtin.id };
    }
    if (typeof profile.name !== 'string' || !profile.name.trim()) core.fail('invalid_args', 'A profile needs a name');
    const name = profile.name.trim().slice(0, 60);
    const existing = core.customProfiles.find((p) => p.id === profile.id);
    let id = profile.id;
    if (existing) {
      existing.name = name;
      existing.values = { ...existing.values, ...givenValues(profile.values) };
    } else {
      id = `custom-${Date.now().toString(36)}`;
      core.customProfiles.push({ id, name, values: cleanValues(profile.values) });
    }
    core.buildProfiles();
    core.emitState('profiles');
    core.log('info', 'settings', `profile saved: ${name}`);
    return { id };
  };

  c['profiles.reset'] = ({ id }) => {
    if (!core.schema.builtinProfiles.some((p) => p.id === id)) core.fail('invalid', 'Only a built-in profile can be put back to its original values');
    const next = { ...core.builtinOverrides };
    delete next[id];
    core.builtinOverrides = next;
    core.buildProfiles();
    core.emitState('profiles');
  };

  c['profiles.duplicate'] = ({ id }) => {
    const source = core.state.profiles.find((p) => p.id === id);
    if (!source) core.fail('not_found', 'Unknown profile');
    const newId = `custom-${Date.now().toString(36)}`;
    core.customProfiles.push({ id: newId, name: core.tr('profile.copyOf', { name: source.name }), values: { ...source.values } });
    core.buildProfiles();
    core.emitState('profiles');
    return { id: newId };
  };

  c['profiles.delete'] = ({ id }) => {
    if (core.schema.builtinProfiles.some((p) => p.id === id)) core.fail('builtin_readonly', 'Built-in profiles cannot be deleted');
    const index = core.customProfiles.findIndex((p) => p.id === id);
    if (index === -1) core.fail('not_found', 'Unknown profile');
    core.customProfiles.splice(index, 1);
    core.state.consoles = core.state.consoles.map((cons) => (cons.defaultProfileId === id ? { ...cons, defaultProfileId: null } : cons));
    // The default profile cannot be one that no longer exists.
    if (core.state.settings['session.defaultProfile'] === id) {
      core.state.settings = { ...core.state.settings, 'session.defaultProfile': core.defaults['session.defaultProfile'] };
    }
    core.buildProfiles();
    core.emitState('profiles', 'consoles', 'settings');
  };

  // ---------------------------------------------------------------- PlayStation Network
  c['psn.login'] = async () => {
    core.log('info', 'psn', 'sign-in window opened');
    await core.sleep(2600);
    if (core.flags.psnLoginFails) {
      core.log('warning', 'psn', 'sign-in window closed without signing in');
      return { signedIn: false };
    }
    core.state.psn = { signedIn: true, hasAccountId: true, tokenExpiresAt: Date.now() + 60 * 24 * 3600 * 1000 };
    core.state.consoles = core.state.consoles.map((cons) => (cons.registered && cons.kind === 'PS5' && cons.pinned ? { ...cons, internetPlay: true } : cons));
    core.gamesLinked = true;
    core.emitState('psn', 'consoles');
    core.log('info', 'psn', 'signed in, account id stored');
    return { signedIn: true };
  };

  c['psn.logout'] = () => {
    core.state.psn = { signedIn: false, hasAccountId: core.state.psn.hasAccountId, tokenExpiresAt: 0 };
    core.gamesLinked = false;
    core.emitState('psn');
    core.log('info', 'psn', 'signed out');
  };

  c['games.link'] = async () => {
    await core.sleep(1800);
    core.gamesLinked = !core.flags.psnLoginFails;
    core.emitState('psn');
    return { linked: core.gamesLinked, cancelled: core.flags.psnLoginFails };
  };

  c['psn.setAccountId'] = ({ accountId }) => {
    const value = typeof accountId === 'string' ? accountId.trim() : '';
    // 8 bytes in base64: 11 significant characters and one "=".
    if (!/^[A-Za-z0-9+/]{11}=$/.test(value)) core.fail('invalid_account_id', 'The account id must be 8 bytes encoded in base64');
    core.state.psn = { ...core.state.psn, hasAccountId: true };
    core.emitState('psn');
    core.log('info', 'psn', 'account id stored (manual entry)');
  };
}
