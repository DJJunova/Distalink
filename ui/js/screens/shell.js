// The normal application view: ground, title bar, navigation and the routed screen.
import { html, useEffect, useRef, useErrorBoundary } from '../lib/preact.js';
import { useApp } from '../store.js';
import { useRoute, href, navigate } from '../lib/router.js';
import { usePref } from '../lib/prefs.js';
import { APPEARANCE_KEY, sanitizeAppearance } from '../lib/appearance.js';
import { t } from '../lib/i18n.js';
import { TopBar, Rail } from '../components/chrome.js';
import { EmptyState, Button } from '../components/ui.js';
import { Home } from './home.js';
import { Consoles } from './consoles.js';
import { Pairing } from './pairing.js';
import { Profiles } from './profiles.js';
import { Settings } from './settings.js';
import { Controllers } from './controllers.js';
import { Network } from './network.js';
import { ImageScreen } from './image.js';
import { Captures } from './captures.js';
import { Appearance } from './appearance.js';
import { About } from './about.js';
import { Notes } from './notes.js';
import { FirstRun } from './firstrun.js';

const ROUTES = {
  home: Home,
  consoles: Consoles,
  pair: Pairing,
  profiles: Profiles,
  settings: Settings,
  controllers: Controllers,
  network: Network,
  image: ImageScreen,
  captures: Captures,
  appearance: Appearance,
  about: About,
  notes: Notes,
};

/** Keeps a failing screen from taking the whole window down. */
function ScreenBoundary({ children, routeKey }) {
  const [error, reset] = useErrorBoundary((err) => console.error('[distalink] screen failed', err));
  useEffect(() => {
    if (error) reset();
  }, [routeKey]);
  if (error) {
    return html`<div class="page page--narrow">
      <div class="tile">
        <${EmptyState} icon="alert" title=${t('error.screenTitle')} text=${t('error.screenText')}>
          <${Button} variant="primary" onClick=${reset}>${t('common.retry')}<//>
          <${Button} onClick=${() => navigate(href('home'))}>${t('nav.home')}<//>
        <//>
      </div>
    </div>`;
  }
  return children;
}

export function Shell() {
  const route = useRoute();
  const appearance = sanitizeAppearance(usePref(APPEARANCE_KEY, null));
  const firstRun = useApp((s) => s.app && s.app.firstRun === true);
  const onboarded = usePref('onboarded', false) === true;
  const consoles = useApp((s) => s.consoles);
  const mainRef = useRef(null);
  const side = appearance.nav === 'side';

  useEffect(() => {
    const main = mainRef.current;
    if (!main) return;
    main.scrollTop = 0;
    const active = document.activeElement;
    if (active && active.closest && active.closest('.topbar, .rail')) main.focus({ preventScroll: true });
  }, [route.name, route.parts[1]]);

  if (firstRun && !onboarded) return html`<${FirstRun} />`;

  const Screen = ROUTES[route.name] || Home;
  return html`<div class="shell">
    <div class="ground" />
    <button type="button" class="btn btn--solid skip-link" onClick=${() => mainRef.current && mainRef.current.focus()}>${t('common.skipToContent')}</button>
    <${TopBar} side=${side} />
    <div class="shell-body">
      ${side ? html`<${Rail} counts=${{ consoles: consoles.length }} />` : null}
      <main class="main" id="main" tabindex="-1" ref=${mainRef}>
        <${ScreenBoundary} routeKey=${route.path}>
          <${Screen} route=${route} key=${route.name} />
        <//>
      </main>
    </div>
  </div>`;
}
