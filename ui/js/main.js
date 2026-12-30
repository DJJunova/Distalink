// Entry point: connect to the host (or the mock), load the state, mount the interface.
import { html, render } from './lib/preact.js';
import { initBridge, call, on } from './bridge.js';
import { initState, applyStatePatch, appStore, getState, sessionStore, setSession } from './store.js';
import { loadSchema } from './lib/schema.js';
import { preloadLang, setLang, typo } from './lib/i18n.js';
import { pushToast } from './lib/toasts.js';
import { pushStats } from './lib/stats.js';
import { run } from './lib/actions.js';
import { getPref, setPref, onPrefsChange } from './lib/prefs.js';
import { applyLook, getLook, lookFromBefore, LOOK_KEY } from './lib/look.js';
import { startNav } from './lib/nav.js';
import './lib/stream-track.js';
import { App } from './app.js';

const root = document.getElementById('root');

const languageOf = (state) => (state.settings && state.settings['system.language']) || (state.app && state.app.language) || 'fr';

let lastFrame = '';
let lastLook; // (nothing yet: a look never chosen is null, and is applied like another)
/** Applies the look to the page, and tells the host how to paint the window around it ("host.frame"). */
function syncLook() {
  const raw = getPref(LOOK_KEY, null);
  if (raw === lastLook) return;
  lastLook = raw;
  const frame = applyLook(getLook());
  const kept = getPref('host.frame', null);
  const key = frame.background;
  if (key === lastFrame || (!lastFrame && kept && kept.background === key && kept.dark === true)) {
    lastFrame = key;
    return;
  }
  lastFrame = key;
  run('ui.set', { key: 'host.frame', value: frame }, { silent: true });
}

/** What earlier versions kept of the interface: what still means something moves to its new place. */
function moveFromBefore() {
  const before = getPref('appearance', null);
  if (getPref(LOOK_KEY, null) === null && before) {
    const look = lookFromBefore(before);
    if (look) setPref(LOOK_KEY, look);
  }
  const picture = getPref('backgroundImage', null);
  if (picture) {
    // (it was kept inside the settings, over a million letters of it: it becomes a file)
    run('scene.choose', { data: picture, use: !!before && before.bgKind === 'image' }, { silent: true }).then((res) => res.ok && setPref('backgroundImage', null));
  }
  for (const key of ['homeLayout', 'consoleStyles', 'appearance', 'settings.advanced']) if (getPref(key, null) !== null) setPref(key, null);
}

/**
 * The host only tells the last session of each console. The interface keeps its own short
 * history (a value of its own) for the page of a console.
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
  setPref('sessionLog', [...log, ...fresh].sort((a, b) => b.startedAt - a.startedAt).slice(0, 30));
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
  document.documentElement.dataset.view = 'boot';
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
}

async function start() {
  try {
    // The state is asked for at once: the rest comes while the host answers.
    wireEvents();
    const asked = initBridge().then(() => call('app.ready'));
    const [state] = await Promise.all([asked, loadSchema(), preloadLang()]);
    // The store completes the state first, so a host that is still being built (missing
    // slice) cannot stop the start-up.
    initState(state);
    await setLang(languageOf(getState()));
    moveFromBefore();
    syncLook();
    syncSessionLog(getState());
    startNav();

    let lastSettings = getState().settings;
    let lastApp = getState().app;
    let lastConsoles = getState().consoles;
    appStore.subscribe((next) => {
      if (next.settings !== lastSettings || next.app !== lastApp) {
        lastSettings = next.settings;
        lastApp = next.app;
        setLang(languageOf(next));
      }
      if (next.consoles !== lastConsoles) {
        lastConsoles = next.consoles;
        syncSessionLog(next);
      }
    });
    onPrefsChange(syncLook);

    document.title = getState().app.name || 'Distalink';
    render(html`<${App} />`, root);
    // (the first screen is there at once; what comes after it may move)
    setTimeout(() => delete document.documentElement.dataset.start, 700);
  } catch (err) {
    showFatal(err);
  }
}

start();
