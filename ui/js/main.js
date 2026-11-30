// Entry point: connect to the host (or the mock), load the state, mount the interface.
import { html, render } from './lib/preact.js';
import { initBridge, call, on } from './bridge.js';
import { initState, applyStatePatch, appStore, getState, sessionStore, setSession } from './store.js';
import { loadSchema } from './lib/schema.js';
import { setLang, typo } from './lib/i18n.js';
import { pushToast } from './lib/toasts.js';
import { pushStats } from './lib/stats.js';
import { run } from './lib/actions.js';
import { getPref, setPref, onPrefsChange } from './lib/prefs.js';
import { applyAppearance, sanitizeAppearance, resolveTheme, onSystemThemeChange, APPEARANCE_KEY, BG_IMAGE_KEY } from './lib/appearance.js';
import './lib/stream-track.js';
import { App } from './app.js';

const root = document.getElementById('root');
const boot = document.getElementById('boot');

function syncLanguage(state) {
  const fromSettings = state.settings && state.settings['system.language'];
  setLang(fromSettings || (state.app && state.app.language) || 'fr');
}

let lastFrame = '';
let lastAppearance, lastBackground, lastTheme;

/**
 * Applies the appearance to the page and tells the host how to paint the native window
 * frame ("host.frame"): once at start-up, then whenever the ground colour or theme changes.
 */
function syncAppearance() {
  const raw = getPref(APPEARANCE_KEY, null);
  const background = getPref(BG_IMAGE_KEY, null);
  const appearance = sanitizeAppearance(raw);
  const theme = resolveTheme(appearance);
  if (raw === lastAppearance && background === lastBackground && theme === lastTheme) return;
  lastAppearance = raw;
  lastBackground = background;
  lastTheme = theme;
  const frame = applyAppearance(appearance, background);
  const key = `${frame.background}|${frame.dark}`;
  if (key === lastFrame) return;
  lastFrame = key;
  run('ui.set', { key: 'host.frame', value: frame }, { silent: true });
}

/**
 * The contract only exposes the last session of each console. The interface keeps its
 * own short history (a UI-owned value) so the home can list recent sessions.
 */
function syncSessionLog(state) {
  const log = Array.isArray(getPref('sessionLog')) ? getPref('sessionLog') : [];
  const known = new Set(log.map((e) => `${e.consoleId}|${e.startedAt}`));
  const fresh = [];
  for (const cons of state.consoles || []) {
    const s = cons.lastSession;
    if (!s || !s.startedAt || known.has(`${cons.id}|${s.startedAt}`)) continue;
    fresh.push({ consoleId: cons.id, consoleName: cons.name, ...s });
  }
  if (!fresh.length) return;
  const next = [...log, ...fresh].sort((a, b) => b.startedAt - a.startedAt).slice(0, 30);
  setPref('sessionLog', next);
}

function wireEvents() {
  on('state', applyStatePatch);
  on('stream.stats', pushStats);
  on('toast', (data) => {
    if (!data || !data.message) return;
    const action = data.action && data.action.cmd
      ? { label: typo(data.action.label), run: () => run(data.action.cmd, data.action.args) }
      : undefined;
    pushToast({ level: data.level || 'info', message: typo(data.message), action });
  });
  on('net.diag', (data) => {
    if (!data) return;
    setSession({ diag: data });
    // A console that did not answer is a result too ("failed"): the last one to remember.
    if ((data.phase === 'done' || data.phase === 'failed') && data.result) {
      const target = sessionStore.get().diagTarget || {};
      setPref('lastDiag', { ...data.result, at: Date.now(), consoleId: target.consoleId || null });
    }
  });
}

function showFatal(err) {
  console.error('[distalink] start-up failed', err);
  const fr = (document.documentElement.lang || 'fr') !== 'en';
  render(
    html`<div class="boot">
      <div class="boot-box">
        <h1 class="display" style="font-size:2.8rem">${fr ? 'Distalink ne peut pas démarrer' : 'Distalink cannot start'}</h1>
        <p class="muted">
          ${fr
            ? 'L’interface n’a pas réussi à joindre le moteur de l’application. Relance Distalink ; si le problème persiste, réinstalle l’application.'
            : 'The interface could not reach the application engine. Restart Distalink; if the problem persists, reinstall the application.'}
        </p>
        <p class="mono subtle selectable">${String((err && err.message) || err)}</p>
        <button type="button" class="btn btn--primary" onClick=${() => window.location.reload()}>${fr ? 'Réessayer' : 'Try again'}</button>
      </div>
    </div>`,
    root,
  );
  if (boot) boot.remove();
}

async function start() {
  try {
    await Promise.all([initBridge(), loadSchema()]);
    wireEvents();
    // The store completes the state first, so a host that is still being built (missing
    // slice) cannot stop the start-up.
    initState(await call('app.ready'));
    syncLanguage(getState());
    syncAppearance();
    syncSessionLog(getState());

    let lastSettings = getState().settings;
    let lastApp = getState().app;
    let lastConsoles = getState().consoles;
    appStore.subscribe((next) => {
      if (next.settings !== lastSettings || next.app !== lastApp) {
        lastSettings = next.settings;
        lastApp = next.app;
        syncLanguage(next);
      }
      if (next.consoles !== lastConsoles) {
        lastConsoles = next.consoles;
        syncSessionLog(next);
      }
    });
    onPrefsChange(syncAppearance);
    onSystemThemeChange(syncAppearance);

    document.title = getState().app.name || 'Distalink';
    render(html`<${App} />`, root);
    if (boot) boot.remove();
  } catch (err) {
    showFatal(err);
  }
}

start();
