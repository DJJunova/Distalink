// Root component: picks the full-window view from the stream phase and hosts what every view
// shares (short messages, dialogs, search).
import { html, useEffect, useEvent, useErrorBoundary } from './lib/preact.js';
import { useApp, useSession, setSession, sessionStore } from './store.js';
import { t, useLang } from './lib/i18n.js';
import { useTrack, viewFor } from './lib/stream-track.js';
import { syncOverlay } from './lib/overlay.js';
import { dialogStore } from './lib/dialogs.js';
import { useStoreValue } from './lib/mini-store.js';
import { lazy, whenIdle, style } from './lib/lazy.js';
import { isMock } from './bridge.js';
import { useRoute, navigate, href } from './lib/router.js';
import { usePref, getPref } from './lib/prefs.js';
import { usePad } from './lib/nav.js';
import { OLD_ROUTES } from './lib/settings-map.js';
import { Toaster } from './components/toaster.js';
import { DialogHost } from './components/modal.js';
import { Top, TABS, tabOf } from './components/top.js';
import { Play } from './screens/play.js';

const panels = ['panels'];
const Settings = lazy(() => import('./screens/settings.js'), 'Settings', panels);
const Captures = lazy(() => import('./screens/captures.js'), 'Captures', panels);
const Find = lazy(() => import('./screens/find.js'), 'Find', panels);
const Pairing = lazy(() => import('./screens/pairing.js'), 'Pairing', panels);
const FirstRun = lazy(() => import('./screens/find.js'), 'FirstRun', panels);
const Join = lazy(() => import('./screens/join.js'), 'Join', panels);
const Game = lazy(() => import('./screens/game.js'), 'Game', ['panels', 'game']);
const Search = lazy(() => import('./components/palette.js'), 'CommandPalette', panels);
const WhatsNew = lazy(() => import('./components/whats-new.js'), 'WhatsNew', panels);
const XboxLoginDialog = lazy(() => import('./components/xbox.js'), 'XboxLoginDialog', panels);
const MockScene = lazy(() => import('./components/mock-scene.js'), 'MockScene');
const DevPanel = lazy(() => import('./components/dev-panel.js'), 'DevPanel', ['panels', 'dev']);

const SCREENS = { home: Play, settings: Settings, captures: Captures, add: Find, pair: Pairing };

/** Keeps a failing screen from taking the whole window down. */
function ScreenBoundary({ children, routeKey }) {
  const [error, reset] = useErrorBoundary((err) => console.error('[distalink] screen failed', err));
  useEffect(() => {
    if (error) reset();
  }, [routeKey]);
  if (!error) return children;
  return html`<div class="boot"><div class="boot-box">
    <h1 class="display" style="font-size:2.6rem">${t('error.screenTitle')}</h1>
    <p class="muted">${t('error.screenText')}</p>
    <div class="row">
      <button type="button" class="btn btn--primary" onClick=${reset}>${t('common.retry')}</button>
      <button type="button" class="btn" onClick=${() => navigate(href('home'))}>${t('tab.play')}</button>
    </div>
  </div></div>`;
}

/** The application when nothing is played. */
function Shell() {
  const route = useRoute();
  const firstRun = useApp((s) => s.app && s.app.firstRun === true);
  const onboarded = usePref('onboarded', false) === true;
  const welcome = firstRun && !onboarded;
  const step = (delta) => () => {
    if (welcome) return false;
    const at = TABS.findIndex((tab) => tab.id === tabOf(route));
    navigate(href(TABS[(at + delta + TABS.length) % TABS.length].id));
    return undefined;
  };
  // (an address of an earlier version: a link of the patch notes, a window left open)
  const old = OLD_ROUTES[route.name];
  useEffect(() => {
    if (old) navigate(href(...old), { replace: true });
  }, [old]);
  usePad('previous', step(-1));
  usePad('next', step(1));
  const Screen = welcome ? FirstRun : SCREENS[route.name] || Play;
  return html`<${ScreenBoundary} routeKey=${route.path}><${Screen} route=${route} key=${welcome ? 'first' : route.name} /><//>
    <${Top} route=${route} bare=${welcome} />`;
}

export function App() {
  const lang = useLang();
  const phase = useApp((s) => (s.stream ? s.stream.phase : 'idle'));
  const fullscreen = useApp((s) => !!s.stream && s.stream.fullscreen === true);
  const pads = useApp((s) => s.controllers.length > 0);
  const xboxLogin = useApp((s) => !!s.xbox.login && !['idle', 'done'].includes(s.xbox.login.phase || 'idle'));
  const version = useApp((s) => s.app.version);
  const track = useTrack();
  const restarting = useSession((s) => s.restarting);
  const paletteOpen = useSession((s) => s.paletteOpen);
  const streamPanel = useSession((s) => s.streamPanel);
  const devOpen = useSession((s) => s.devOpen);
  const dialogs = useStoreValue(dialogStore);
  const view = viewFor(phase, track, restarting);
  const sessionActive = phase !== 'idle' || !!restarting;
  // Only the bare in-game layer hands the keyboard to the host; everything else needs it.
  const interactive = view !== 'stream' || streamPanel || dialogs.length > 0 || xboxLogin;

  useEffect(() => {
    document.documentElement.dataset.view = view;
    if (view !== 'shell') setSession({ paletteOpen: false });
    // (the game's own layer is ready before its picture is)
    if (view === 'connect') Game.preload();
  }, [view]);

  useEffect(() => {
    syncOverlay(interactive, sessionActive);
  }, [interactive, sessionActive]);

  useEffect(() => {
    const root = document.documentElement;
    if (pads) root.dataset.pads = 'true';
    else delete root.dataset.pads;
  }, [pads]);

  // A picture that fills the screen is not a window to drag by its title bar.
  useEffect(() => {
    if (fullscreen) document.documentElement.dataset.fullscreen = 'true';
    else delete document.documentElement.dataset.fullscreen;
  }, [fullscreen]);

  // Once the first screen is there and the page has nothing to do: what a click would wait for.
  useEffect(() => {
    whenIdle(() => {
      style('panels');
      Settings.preload();
    }, 900);
  }, []);

  useEvent('keydown', (e) => {
    const key = e.key.toLowerCase();
    if ((e.ctrlKey || e.metaKey) && !e.shiftKey && !e.altKey && key === 'k') {
      e.preventDefault();
      if (view === 'shell') setSession({ paletteOpen: !sessionStore.get().paletteOpen });
    } else if (e.ctrlKey && e.shiftKey && key === 'd' && isMock()) {
      e.preventDefault();
      setSession({ devOpen: !sessionStore.get().devOpen });
    }
  });

  const news = view === 'shell' && !!version && getPref('notes.seen', null) !== version;
  return html`<div class="app-root" key=${lang}>
    ${isMock() ? html`<${MockScene} playing=${view === 'stream'} />` : null}
    ${view === 'shell' ? html`<${Shell} />` : null}
    ${view === 'connect' ? html`<${Join} />` : null}
    ${view === 'stream' ? html`<${Game} />` : null}
    ${paletteOpen && view === 'shell' ? html`<${Search} />` : null}
    ${news ? html`<${WhatsNew} />` : null}
    ${xboxLogin ? html`<${XboxLoginDialog} />` : null}
    <${DialogHost} />
    <${Toaster} />
    ${devOpen ? html`<${DevPanel} />` : null}
  </div>`;
}
