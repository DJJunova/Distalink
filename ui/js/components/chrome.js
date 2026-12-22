// Window chrome: the top bar is the title bar (drag region), with navigation either in
// the bar or in a side rail depending on the appearance.
import { html, cx, useState, useEffect, useLayoutEffect, useRef } from '../lib/preact.js';
import { Icon } from './icon.js';
import { LogoGlyph } from './logo.js';
import { IconButton } from './ui.js';
import { Menu } from './popover.js';
import { ConnectionChip, PsnChip } from './status.js';
import { XboxChip } from './xbox.js';
import { t } from '../lib/i18n.js';
import { href, navigate, useRoute } from '../lib/router.js';
import { windowAction } from '../lib/actions.js';
import { setSession, useApp } from '../store.js';
import { isMock } from '../bridge.js';

// Every screen has one way in: the picture is a section of the settings, and Appearance and
// About are reached from the settings' own list, the patch notes from About (NAV_SECONDARY also
// feeds the command palette).
export const NAV = [
  { id: 'home', icon: 'home' },
  { id: 'consoles', icon: 'console' },
  { id: 'profiles', icon: 'broadcast' },
  { id: 'controllers', icon: 'gamepad' },
  { id: 'network', icon: 'activity' },
  { id: 'captures', icon: 'camera' },
];

export const NAV_SECONDARY = [
  { id: 'settings', icon: 'settings' },
  { id: 'appearance', icon: 'palette' },
  { id: 'about', icon: 'info' },
  { id: 'notes', icon: 'notes' },
];

const SETTINGS_ROUTES = ['settings', 'appearance', 'about', 'notes'];

const isCurrent = (route, id) => route.name === id || (id === 'consoles' && route.name === 'pair') || (id === 'settings' && SETTINGS_ROUTES.includes(route.name));

function useMaximized() {
  // The host says so (app.maximized); the size comparison is the browser-preview fallback.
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

export function WindowButtons({ onClose }) {
  const maximized = useMaximized();
  // Fullscreen (F11, or kept from a stream): the middle button leaves it, as over a stream.
  const fullscreen = useApp((s) => !!s.stream && s.stream.fullscreen === true);
  const restore = fullscreen || maximized;
  return html`<div class="winbtns">
    <${IconButton} icon="win-min" size=${15} label=${t('win.minimize')} onClick=${() => windowAction('minimize')} />
    <${IconButton}
      icon=${restore ? 'win-restore' : 'win-max'}
      size=${15}
      label=${fullscreen ? t('stream.win.exitFullscreen') : maximized ? t('win.restore') : t('win.maximize')}
      onClick=${() => windowAction(restore ? 'restore' : 'maximize')}
    />
    <${IconButton} icon="win-close" size=${15} class="btn--close" label=${t('win.close')} onClick=${onClose || (() => windowAction('close'))} />
  </div>`;
}

export function Brand() {
  return html`<a class="brand" href=${href('home')} aria-label="Distalink">
    <span class="brand-mark"><${LogoGlyph} small /></span>
    <span class="brand-name">Distalink</span>
  </a>`;
}

function PreviewBadge() {
  if (!isMock()) return null;
  return html`<button type="button" class="badge badge--outline" style="border:0;min-height:2.4rem" title=${t('dev.badgeHint')} onClick=${() => setSession({ devOpen: true })}>
    ${t('dev.badge')}
  </button>`;
}

/** Top navigation that moves the links that do not fit into a "more" menu. */
function TopNav() {
  const route = useRoute();
  const navRef = useRef(null);
  const measureRef = useRef(null);
  const [visible, setVisible] = useState(NAV.length);

  useLayoutEffect(() => {
    const nav = navRef.current;
    const measure = measureRef.current;
    if (!nav || !measure) return undefined;
    const compute = () => {
      // Layout sizes (not client rects): they ignore transforms and are cheap to read.
      const widths = [...measure.children].map((el) => el.offsetWidth + 1);
      const moreW = widths.pop();
      const gap = parseFloat(getComputedStyle(measure).columnGap) || 0;
      const avail = nav.clientWidth - 6;
      const total = widths.reduce((a, b) => a + b, 0) + gap * (widths.length - 1);
      if (total <= avail) {
        setVisible(widths.length);
        return;
      }
      let used = moreW;
      let count = 0;
      for (const w of widths) {
        if (used + gap + w > avail) break;
        used += gap + w;
        count++;
      }
      setVisible(count);
    };
    compute();
    const ro = new ResizeObserver(compute);
    ro.observe(nav);
    ro.observe(measure);
    return () => ro.disconnect();
  }, []);

  const link = (item, measuring) =>
    html`<a
      key=${item.id}
      class="navlink"
      href=${measuring ? null : href(item.id)}
      aria-current=${!measuring && isCurrent(route, item.id) ? 'page' : null}
      tabindex=${measuring ? '-1' : null}
    >${t(`nav.${item.id}`)}</a>`;

  const hiddenItems = NAV.slice(visible);
  const moreActive = hiddenItems.some((item) => isCurrent(route, item.id));

  return html`<nav class="topnav" ref=${navRef} aria-label=${t('nav.label')}>
    ${NAV.slice(0, visible).map((item) => link(item, false))}
    ${hiddenItems.length
      ? html`<${Menu}
          label=${t('nav.more')}
          buttonClass=${cx('navlink', moreActive && 'navlink--active')}
          place="bottom-start"
          trigger=${html`${t('nav.more')}<${Icon} name="chevron-down" size=${14} />`}
          items=${hiddenItems.map((item) => ({
            label: t(`nav.${item.id}`),
            icon: item.icon,
            checked: isCurrent(route, item.id) ? true : undefined,
            onSelect: () => navigate(href(item.id)),
          }))}
        />`
      : null}
    <div class="topnav-measure" ref=${measureRef} aria-hidden="true">
      ${NAV.map((item) => link(item, true))}
      <span class="navlink">${t('nav.more')}<${Icon} name="chevron-down" size=${14} /></span>
    </div>
  </nav>`;
}

/** A new version was found (or is ready to install): a dot on the way to About. */
const useUpdateReady = () => useApp((s) => !!s.app && !!s.app.update && ['available', 'ready'].includes(s.app.update.state));

export function TopBar({ side }) {
  const route = useRoute();
  const updateReady = useUpdateReady();
  const openPalette = () => setSession({ paletteOpen: true });
  return html`<header class="topbar">
    <${Brand} />
    <${PreviewBadge} />
    ${side
      ? html`<button type="button" class="search-field" aria-label=${t('palette.placeholder')} title=${t('palette.placeholder')} onClick=${openPalette}>
          <${Icon} name="search" size=${17} />
          <span>${t('palette.placeholder')}</span>
          <kbd class="kbd">Ctrl K</kbd>
        </button>`
      : html`<${TopNav} />`}
    <div class="topbar-end">
      <div class="topbar-status">
        <${ConnectionChip} />
        <${PsnChip} />
        <${XboxChip} />
      </div>
      ${side
        ? null
        : html`<${IconButton} icon="search" class="topbar-search" label=${t('palette.open')} onClick=${openPalette} />
            <a
              class="btn btn--icon btn--ghost settings-link"
              href=${href('settings')}
              aria-label=${updateReady ? `${t('nav.settings')} · ${t('nav.updateReady')}` : t('nav.settings')}
              title=${updateReady ? `${t('nav.settings')} · ${t('nav.updateReady')}` : t('nav.settings')}
              aria-current=${isCurrent(route, 'settings') ? 'page' : null}
            ><${Icon} name="settings" size=${19} />${updateReady ? html`<span class="update-dot" aria-hidden="true" />` : null}</a>`}
      <${WindowButtons} />
    </div>
  </header>`;
}

export function Rail({ counts }) {
  const route = useRoute();
  const updateReady = useUpdateReady();
  const item = (entry) =>
    html`<a
      key=${entry.id}
      class="navlink"
      href=${href(entry.id)}
      aria-current=${isCurrent(route, entry.id) ? 'page' : null}
      title=${t(`nav.${entry.id}`)}
    >
      <${Icon} name=${entry.icon} size=${18} />
      <span>${t(`nav.${entry.id}`)}</span>
      ${counts && counts[entry.id] ? html`<span class="navlink-count">${counts[entry.id]}</span>` : null}
      ${entry.id === 'settings' && updateReady ? html`<span class="update-dot" title=${t('nav.updateReady')} />` : null}
    </a>`;
  return html`<nav class="rail" aria-label=${t('nav.label')}>
    ${NAV.map(item)}
    <div class="rail-sep" />
    ${item(NAV_SECONDARY[0])}
  </nav>`;
}

/** Minimal title bar for full-window views (connection, first run). */
export function TitleStrip({ children, onClose }) {
  return html`<header class="titlestrip">
    <${Brand} />
    <${PreviewBadge} />
    <div class="grow titlestrip-mid">${children}</div>
    <${WindowButtons} onClose=${onClose} />
  </header>`;
}
