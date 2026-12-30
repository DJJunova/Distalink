// The bar at the top: the three places of the application, how this PC and the controller are
// connected, the search, and the window's buttons. It is the title bar: it moves the window.
import { html, useState, useEffect } from '../lib/preact.js';
import { Icon } from './icon.js';
import { LogoGlyph } from './logo.js';
import { t } from '../lib/i18n.js';
import { fmtLink, fmtPct } from '../lib/format.js';
import { primaryAdapter, adapterLabel } from '../lib/domain.js';
import { href } from '../lib/router.js';
import { windowAction } from '../lib/actions.js';
import { setSession, useApp } from '../store.js';

export const TABS = [{ id: 'home', label: 'tab.play' }, { id: 'settings', label: 'nav.settings' }, { id: 'captures', label: 'nav.captures' }];
/** The place a route belongs to. */
export const tabOf = (route) => (TABS.some((tab) => tab.id === route.name) ? route.name : 'home');

function useMaximized() {
  // The host says so (app.maximized); the size comparison is for a plain browser.
  const fromHost = useApp((s) => (s.app ? s.app.maximized : undefined));
  const read = () => window.outerWidth >= window.screen.availWidth - 2 && window.outerHeight >= window.screen.availHeight - 2;
  const [max, setMax] = useState(read);
  useEffect(() => {
    const fn = () => setMax(read());
    window.addEventListener('resize', fn);
    return () => window.removeEventListener('resize', fn);
  }, []);
  return typeof fromHost === 'boolean' ? fromHost : max;
}

/**
 * Minimise, maximise or restore (which also leaves fullscreen), and the cross.
 * passive: they never take the keyboard (over the game, it belongs to the game).
 */
export function WindowButtons({ onClose, closeLabel, passive = false }) {
  const maximized = useMaximized();
  const fullscreen = useApp((s) => !!s.stream && s.stream.fullscreen === true);
  const restore = fullscreen || maximized;
  const middle = fullscreen ? t('stream.win.exitFullscreen') : maximized ? t('win.restore') : t('win.maximize');
  const close = closeLabel || t('win.close');
  // (the controller has better to do than reach these: it is never sent there)
  const tab = passive ? '-1' : null;
  return html`<div class="top-win" data-skip>
    <button type="button" class="top-btn" tabindex=${tab} aria-label=${t('win.minimize')} title=${t('win.minimize')} onClick=${() => windowAction('minimize')}><${Icon} name="win-min" size=${17} /></button>
    <button type="button" class="top-btn" tabindex=${tab} aria-label=${middle} title=${middle} onClick=${() => windowAction(restore ? 'restore' : 'maximize')}><${Icon} name=${restore ? 'win-restore' : 'win-max'} size=${17} /></button>
    <button type="button" class="top-btn top-btn--close" tabindex=${tab} aria-label=${close} title=${close} onClick=${onClose || (() => windowAction('close'))}><${Icon} name="win-close" size=${17} /></button>
  </div>`;
}

/** While the window's buttons lie over the game: the HUD makes room for them. */
export function useWinbar(shown) {
  useEffect(() => {
    if (!shown) return undefined;
    const { dataset } = document.documentElement;
    dataset.winbar = 'true';
    return () => {
      delete dataset.winbar;
    };
  }, [shown]);
}

/** What links this PC to the network, and the controller with its charge. */
function Info() {
  const [system, controllers] = useApp((s) => [s.system, s.controllers]);
  const adapter = primaryAdapter(system);
  const pad = controllers[0];
  const link = adapter ? `${adapterLabel(adapter)}${adapter.linkMbps > 0 ? ` ${fmtLink(adapter.linkMbps)}` : ''}` : t('network.noAdapter');
  const charge = pad && pad.batteryPct >= 0 ? ` ${fmtPct(pad.batteryPct)}` : '';
  return html`<div class="top-info" data-skip>
    <a href=${href('settings', 'connection')} title=${link}><${Icon} name=${adapter && adapter.kind === 'wifi' ? 'wifi' : 'ethernet'} size=${20} /><span>${link}</span></a>
    ${pad
      ? html`<a href=${href('settings', 'controls')} title=${`${pad.name}${charge}`}><${Icon} name=${pad.charging ? 'bolt' : 'gamepad'} size=${22} /><span>${pad.name}${charge}</span></a>`
      : null}
  </div>`;
}

/** bare: only what moves and closes the window (first steps). */
export function Top({ route, bare = false }) {
  const current = tabOf(route);
  const news = useApp((s) => !!s.app && !!s.app.update && ['available', 'ready'].includes(s.app.update.state));
  return html`<header class="top" data-region="top">
    <a class="top-logo" href=${href('home')} aria-label="Distalink" data-skip><${LogoGlyph} /></a>
    ${bare
      ? html`<span class="grow"></span>`
      : html`<nav class="tabs" aria-label=${t('nav.label')}>
          <span class="key" aria-hidden="true">L1</span>
          ${TABS.map((tab) => html`<a key=${tab.id} class="tab" href=${href(tab.id)} aria-current=${current === tab.id ? 'page' : null}>${t(tab.label)}${tab.id === 'settings' && news ? html`<i class="top-dot" title=${t('nav.updateReady')} /><span class="sr-only"> · ${t('nav.updateReady')}</span>` : null}</a>`)}
          <span class="key" aria-hidden="true">R1</span>
        </nav>
        <${Info} />
        <button type="button" class="top-btn" aria-label=${t('palette.open')} title=${`${t('palette.open')} (Ctrl + K)`} data-skip onClick=${() => setSession({ paletteOpen: true })}><${Icon} name="search" size=${21} /></button>`}
    <${WindowButtons} />
  </header>`;
}

/** What the controller's buttons do in a view: [icon, words] each. Shown while one is connected. */
export const Hints = ({ list }) => html`<footer class="hints" aria-hidden="true">
  ${list.filter(Boolean).map(([icon, words]) => html`<span key=${words}>${icon.startsWith('key:') ? icon.slice(4).split('+').map((k) => html`<b class="key" key=${k}>${k}</b>`) : html`<${Icon} name=${icon} size=${20} />`}${words}</span>`)}
</footer>`;
