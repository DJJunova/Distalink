// Commands sent to the host, with uniform error handling.
// Nothing here changes application state directly: the host answers with `state` events.
import { call } from '../bridge.js';
import { appStore, getState, sessionStore, setSession } from '../store.js';
import { pushToast, notifySoon } from './toasts.js';
import { t, has, typo } from './i18n.js';
import { getItem } from './schema.js';
import { getPref, setPref } from './prefs.js';
import { mainConsole, isXbox } from './domain.js';

/** Shows the right message for a rejected command. */
export function reportError(err) {
  const code = (err && err.code) || 'error';
  if (code === 'not_implemented') {
    notifySoon();
    return;
  }
  const key = `error.${code}`;
  if (has(key)) {
    pushToast({ level: 'error', message: t(key) });
    return;
  }
  pushToast({ level: 'error', message: t('error.generic'), detail: err && err.message ? typo(err.message) : undefined });
}

/**
 * Runs a command. Never throws: resolves with { ok, result, error }.
 * Errors are reported to the user unless `silent` is set.
 */
export async function run(cmd, args, { silent = false } = {}) {
  try {
    const result = await call(cmd, args);
    return { ok: true, result };
  } catch (err) {
    if (!silent) reportError(err);
    return { ok: false, error: err };
  }
}

const wait = (ms) => new Promise((resolve) => setTimeout(resolve, ms));

// ------------------------------------------------------------------ settings
export const setSetting = (key, value) => run('settings.set', { key, value });
export const resetSetting = (key) => run('settings.reset', key ? { key } : {});

/**
 * Shows or hides the HUD (the statistics over the picture). Shown again, it comes back at
 * the level it had: compact, detailed or with its chart.
 */
export function toggleHud() {
  const current = getState().settings['hud.mode'];
  if (current && current !== 'off') {
    setPref('hud.lastMode', current);
    return setSetting('hud.mode', 'off');
  }
  const item = getItem('hud.mode');
  const last = getPref('hud.lastMode', 'compact');
  const known = !!item && last !== 'off' && item.options.some((o) => o.value === last);
  return setSetting('hud.mode', known ? last : 'compact');
}

// ------------------------------------------------------------------ consoles
export async function scanConsoles() {
  if (sessionStore.get().scanning) return;
  setSession({ scanning: true });
  await Promise.all([run('consoles.scan'), wait(700)]);
  setSession({ scanning: false });
}

export const wakeConsole = (id) => run('consoles.wake', { id });
export const updateConsole = (id, patch) => run('consoles.update', { id, patch });
export const removeConsole = (id) => run('consoles.remove', { id });

// ------------------------------------------------------------------ stream
// What the user last asked of `stream.start`: a retry asks for the same thing. The host may
// have chosen the route or the profile by itself (through PSN when the console was not seen on
// the network): that choice must not stick to the next attempt.
let lastAsked = null;

/** wake: the console is woken first even when "session.wakeOnConnect" is off ("wake and play"). */
export function startStream(consoleId, { profileId, via, wake } = {}) {
  const args = { consoleId };
  if (profileId) args.profileId = profileId;
  if (via) args.via = via;
  if (wake) args.wake = true;
  lastAsked = args;
  setSession({ selectedConsoleId: consoleId }); // (the home is about this one afterwards)
  return run('stream.start', args);
}

/** The error screen's "Retry": what was asked for this console, else the host's own choices. */
export function retryStream(consoleId) {
  return startStream(consoleId, lastAsked && lastAsked.consoleId === consoleId ? lastAsked : {});
}

export const stopStream = (sleep = false) => run('stream.stop', { sleep });

function waitForPhase(test, timeoutMs) {
  return new Promise((resolve) => {
    const check = () => {
      const s = getState().stream;
      return s && test(s.phase);
    };
    if (check()) {
      resolve(true);
      return;
    }
    let timer = 0;
    const off = appStore.subscribe(() => {
      if (!check()) return;
      clearTimeout(timer);
      off();
      resolve(true);
    });
    timer = setTimeout(() => {
      off();
      resolve(false);
    }, timeoutMs);
  });
}

/**
 * A profile cannot change mid-stream: stop, wait for the session to end, start again.
 * `restarting` keeps the connection view on screen in between.
 */
export async function restartStream(profileId) {
  const stream = getState().stream;
  if (!stream || !stream.consoleId) return;
  const consoleId = stream.consoleId;
  const via = stream.via;
  // (the session keeps its route; a later retry still asks for the one first asked)
  const asked = lastAsked && lastAsked.consoleId === consoleId ? lastAsked : { consoleId };
  setSession({ restarting: { consoleId, profileId } });
  const stopped = await run('stream.stop', { sleep: false });
  if (!stopped.ok) {
    setSession({ restarting: null });
    return;
  }
  await waitForPhase((phase) => phase === 'idle', 15000);
  const started = await startStream(consoleId, { profileId, via });
  lastAsked = { ...asked, profileId };
  if (started.ok) {
    // Keep the "restarting" wording until the new attempt has an outcome.
    await waitForPhase((phase) => phase !== 'idle', 4000);
    await waitForPhase((phase) => phase === 'streaming' || phase === 'error' || phase === 'pin' || phase === 'idle', 120000);
  }
  setSession({ restarting: null });
}

// ------------------------------------------------------------------ misc
export const openPath = (kind) => run('app.openPath', { kind });
export const windowAction = (action) => run('app.window', { action });

export function runDiagnostic(asked = {}) {
  let target = asked || {};
  // The diagnostic measures the path to a PlayStation of the home network: an Xbox is reached
  // through Microsoft's servers, and the host has no address to test for it.
  const consoles = (getState().consoles || []).filter((c) => !isXbox(c));
  if (target.consoleId && !consoles.some((c) => c.id === target.consoleId)) target = {};
  if (!target.consoleId && !target.host) {
    // Asked without saying which console (home, command palette): the one measured last
    // time, else the main one.
    const last = getPref('lastDiag', null);
    const cons = (last && consoles.find((c) => c.id === last.consoleId)) || mainConsole(consoles, sessionStore.get().selectedConsoleId);
    if (!cons) {
      pushToast({ level: 'info', message: t('network.noConsole') });
      return Promise.resolve({ ok: false, error: { code: 'no_console' } });
    }
    target = { consoleId: cons.id };
  }
  setSession({ diag: { phase: 'running', progress: 0, step: '' }, diagTarget: target });
  return run('net.diagnose', target).then((res) => {
    if (!res.ok) setSession({ diag: null });
    return res;
  });
}

export async function copyText(text) {
  try {
    await navigator.clipboard.writeText(text);
  } catch {
    const area = document.createElement('textarea');
    area.value = text;
    area.setAttribute('readonly', '');
    area.style.cssText = 'position:fixed;left:-999px;top:0;opacity:0';
    document.body.appendChild(area);
    area.select();
    let ok = false;
    try { ok = document.execCommand('copy'); } catch { ok = false; }
    area.remove();
    if (!ok) {
      pushToast({ level: 'error', message: t('common.copyFailed') });
      return false;
    }
  }
  pushToast({ level: 'success', message: t('common.copied'), duration: 2500 });
  return true;
}
