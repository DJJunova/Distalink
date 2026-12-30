// Mock of the native host for browser previews. It speaks the exact protocol of
// contract.d.ts (requests with ids, `state` events replacing slices, translated toasts)
// with realistic delays, and keeps settings / ui / profiles / consoles in localStorage.
//
// URL flags for quick set-ups:  index.html?mock=firstrun,fast,amd,noconsole,nogames,soon
import { createCore, clearSaved, isAiUpscaler } from './mock/core.js';
import { registerAppCommands } from './mock/app.js';
import { registerConsoleCommands } from './mock/consoles.js';
import { registerStreamCommands } from './mock/stream.js';
import { registerMiscCommands } from './mock/misc.js';
import { GPU_PRESETS, seedSystem, EXTRA_CONTROLLER, seedControllers } from './mock/seed.js';
import { comboFromEvent, sameCombo } from './lib/hotkeys.js';

function readUrlFlags() {
  const flags = new Set();
  const value = new URLSearchParams(window.location.search).get('mock');
  if (value) for (const part of value.split(',')) if (part.trim()) flags.add(part.trim().toLowerCase());
  return flags;
}

/**
 * Keyboard rules of the contract, reproduced in the browser: while a stream is shown the
 * host owns the keyboard, so the page sees no key event at all (they are swallowed here)
 * and gets "hotkey" events instead. As soon as the page declares an interactive overlay
 * with ui.overlay({interactive:true}), keys go to the page and the host sees none.
 */
function emulateHotkeys(core) {
  const BROWSER_KEYS = new Set(['F5', 'F12']);
  const handler = (e) => {
    const stream = core.state.stream;
    const shown = stream.phase === 'streaming' || stream.phase === 'reconnecting';
    if (!shown || core.overlayInteractive) return;
    const key = (e.key || '').toLowerCase();
    if (e.ctrlKey && e.shiftKey && (key === 'd' || key === 'i')) return;      // dev panel, dev tools
    if (e.ctrlKey && !e.shiftKey && key === 'r') return;                      // reload
    e.stopImmediatePropagation();
    if (!BROWSER_KEYS.has(e.key)) e.preventDefault();
    if (e.type !== 'keydown' || e.repeat || stream.phase !== 'streaming') return;
    if (e.key === 'Escape') {
      core.emit('hotkey', { action: 'escape' });
      return;
    }
    const combo = comboFromEvent(e);
    if (!combo) return;
    const s = core.state.settings;
    const is = (name) => sameCombo(s[name], combo);
    const call = (cmd, args) => core.commands[cmd](args || {});
    try {
      if (is('hotkey.quickMenu')) core.emit('hotkey', { action: 'quickMenu' });
      else if (is('hotkey.hud')) core.emit('hotkey', { action: 'hud' });
      else if (is('hotkey.fullscreen')) core.streamDev.toggleFullscreen();
      else if (is('hotkey.screenshot')) call('stream.screenshot');
      else if (is('hotkey.mute')) core.streamDev.toggleMute();
      else if (is('hotkey.captureMouse')) call('stream.captureMouse', { enabled: !stream.mouseCaptured });
      else if (is('hotkey.compare')) call('stream.compare', { enabled: !(stream.compare && stream.compare.enabled) });
      else if (is('hotkey.watch')) call('stream.watch');
      else if (is('hotkey.disconnect')) call('stream.stop', { sleep: s['session.onDisconnect'] === 'sleep' });
      else if (is('hotkey.psButton')) call('stream.button', { button: 'ps' });
    } catch (err) {
      core.log('warning', 'input', `shortcut ignored: ${err.message}`);
    }
  };
  for (const type of ['keydown', 'keyup', 'keypress']) window.addEventListener(type, handler, true);
}

function createDevApi(core) {
  const notify = () => {
    for (const fn of [...core.flagSubs]) fn();
  };
  return {
    subscribe(fn) {
      core.flagSubs.add(fn);
      return () => core.flagSubs.delete(fn);
    },
    snapshot() {
      return {
        ...core.flags,
        speed: core.speed,
        gpu: core.dev.gpu,
        overlayInteractive: core.overlayInteractive,
        controllers: core.state.controllers.length,
        displayHz: core.state.system.display.refreshHz,
        psn: core.state.psn.signedIn ? 'in' : core.state.psn.hasAccountId ? 'id' : 'out',
        phase: core.state.stream.phase,
      };
    },
    gpuPresets: Object.keys(GPU_PRESETS),
    setFlag: (name, value) => core.setFlag(name, value),
    setVsrInactive(value) {
      core.setFlag('vsrInactive', value);
      const stream = core.state.stream;
      if (stream.phase === 'streaming' && isAiUpscaler(stream.upscaler.id)) {
        core.state.stream = { ...stream, upscaler: { ...stream.upscaler, active: !value } };
        core.emitState('stream');
      }
    },
    setSpeed: (value) => core.setSpeed(value),
    streamFail: () => core.streamDev.fail(),
    streamDrop: () => core.streamDev.drop(),
    openKeyboard: () => core.streamDev.openKeyboard(),
    rumble: () => core.streamDev.rumble(),
    hotkey: (action) => core.emit('hotkey', { action }),
    rescan: () => core.discover({ announce: false }),
    toast(kind) {
      if (kind === 'action') {
        core.toast('error', core.tr('toast.sample.error'), { label: core.tr('toast.sample.action'), cmd: 'app.openPath', args: { kind: 'captures' } });
      } else {
        core.toast(kind, core.tr(`toast.sample.${kind}`));
      }
    },
    setGpu(name) {
      if (!GPU_PRESETS[name]) return;
      core.dev.gpu = name;
      core.state.system = { ...seedSystem(name), network: core.state.system.network };
      core.state.stream = { ...core.state.stream, ...{ upscaler: core.idleStream().upscaler } };
      core.emitState('system', 'stream');
      notify();
    },
    setDisplayHz(hz) {
      core.state.system = { ...core.state.system, display: { ...core.state.system.display, refreshHz: hz } };
      core.emitState('system');
      notify();
    },
    setNetwork(kind) {
      const all = seedSystem(core.dev.gpu).network;
      core.state.system = { ...core.state.system, network: kind === 'wifi' ? all.filter((a) => a.kind === 'wifi') : all };
      core.emitState('system');
      notify();
    },
    toggleSecondController() {
      const has = core.state.controllers.some((x) => x.id === EXTRA_CONTROLLER.id);
      core.state.controllers = has ? core.state.controllers.filter((x) => x.id !== EXTRA_CONTROLLER.id) : [...core.state.controllers, { ...EXTRA_CONTROLLER }];
      core.emitState('controllers');
      notify();
    },
    setControllers(count) {
      core.state.controllers = count === 0 ? [] : count === 1 ? seedControllers() : [...seedControllers(), { ...EXTRA_CONTROLLER }];
      core.emitState('controllers');
      notify();
    },
    setPsn(mode) {
      core.state.psn =
        mode === 'in'
          ? { signedIn: true, hasAccountId: true, tokenExpiresAt: Date.now() + 52 * 24 * 3600 * 1000 }
          : { signedIn: false, hasAccountId: mode === 'id', tokenExpiresAt: 0 };
      core.emitState('psn');
      notify();
    },
    firstRun() {
      clearSaved({ firstRun: true });
      window.location.hash = '';
      window.location.reload();
    },
    resetData() {
      clearSaved();
      window.location.hash = '';
      window.location.reload();
    },
  };
}

export async function createMockBackend(deliver) {
  const res = await fetch('./data/settings.schema.json');
  const schema = await res.json();
  const core = createCore({ schema, deliver, urlFlags: readUrlFlags() });
  registerAppCommands(core);
  registerConsoleCommands(core);
  registerStreamCommands(core);
  registerMiscCommands(core);
  emulateHotkeys(core);

  // The host starts looking for consoles on its own once the interface is ready.
  const ready = core.commands['app.ready'];
  let discovered = false;
  core.commands['app.ready'] = () => {
    const state = ready();
    if (!discovered && state.settings['net.discovery']) {
      discovered = true;
      setTimeout(() => core.discover({ announce: !state.app.firstRun }), 400);
    }
    return state;
  };

  return { send: (msg) => core.receive(msg), dev: createDevApi(core) };
}
