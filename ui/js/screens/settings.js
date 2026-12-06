// Settings, generated from data/settings.schema.json: section navigation, groups, one
// control per item type, and a search box that looks through every setting.
//
// Each setting has a single place in the interface. Most live here; a section the schema
// gives a `page` lives on that screen instead (the stream profiles, the captures, the HUD with
// the look of the stream, the updates in About): the search still finds those settings and
// leads to them.
//
// Two views (lib/settings-view.js): the simple one by default, and the advanced one, which
// adds what the schema marks "advanced". A link that leads to an advanced setting shows that
// setting whatever the view, and the search looks through all of them.
import { html, cx, useState, useMemo, useEffect } from '../lib/preact.js';
import { useApp, getState } from '../store.js';
import { t, pick } from '../lib/i18n.js';
import { getSections, settingsSections, findSection, isProfileItem, missingCapability, searchText, fold, getItemContext, homeOf } from '../lib/schema.js';
import { useAdvanced, viewGroups } from '../lib/settings-view.js';
import { frameGenInfo, cadenceInfo } from '../lib/framegen.js';
import { setSetting, resetSetting, run } from '../lib/actions.js';
import { href, navigate } from '../lib/router.js';
import { confirmDialog } from '../lib/dialogs.js';
import { defaultProfile } from '../lib/domain.js';
import { PageHeader, Button, ButtonLink, EmptyState } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { SettingItem, SettingsGroup, AdvancedSwitch, HiddenSettings } from '../components/setting-item.js';
import { ImageSettings } from './image.js';

const SECTION_ICONS = {
  broadcast: 'broadcast', sparkles: 'sparkles', volume: 'volume', gamepad: 'gamepad', activity: 'activity',
  power: 'power', camera: 'camera', keyboard: 'keyboard', settings: 'settings',
};

const ESSENTIALS = [
  { title: 'settings.essentials.picture', keys: ['image.upscaler', 'display.startFullscreen'] },
  { title: 'settings.essentials.audio', keys: ['audio.device', 'audio.volume'] },
  { title: 'settings.essentials.app', keys: ['system.language'] },
];

// The screens that hold settings of their own, by the `page` the schema gives their section.
const PAGE_NAMES = { profiles: 'nav.profiles', captures: 'nav.captures', appearance: 'nav.appearance', about: 'nav.about' };

/** Link to a setting where it lives, highlighted. */
export function settingHref(key) {
  const home = homeOf(key);
  if (!home) return href('settings');
  if (home.page === 'settings') return href('settings', home.section.id, { focus: key });
  // A value of the stream profiles: the one of the default profile.
  if (home.page === 'profiles' && isProfileItem(home.item)) {
    const usual = defaultProfile(getState().profiles);
    return usual ? href('profiles', usual.id, { focus: key }) : href('profiles');
  }
  return href(home.page, { focus: key });
}

/** A search result whose setting lives on another screen: its name and the way there. */
function ElsewhereRow({ item, section }) {
  return html`<div class="set-row">
    <div class="set-text">
      <span class="set-label">${pick(item.label)}</span>
      <span class="set-help pretty">${t('settings.search.elsewhere', { page: t(PAGE_NAMES[section.page] || 'nav.settings') })}</span>
    </div>
    <div class="set-ctl"><${ButtonLink} href=${settingHref(item.key)} iconEnd="arrow-right">${t('settings.search.open')}<//></div>
  </div>`;
}

function SectionNav({ sections, current, onSearchClear }) {
  const updateReady = useApp((s) => !!s.app && !!s.app.update && ['available', 'ready'].includes(s.app.update.state));
  return html`<nav class="set-nav" aria-label=${t('settings.sections')}>
    ${sections.map(
      (s) => html`<a
        key=${s.id}
        class="navlink"
        href=${href('settings', s.id)}
        aria-current=${current === s.id ? 'page' : null}
        onClick=${onSearchClear}
      >
        <${Icon} name=${SECTION_ICONS[s.icon] || 'settings'} size=${18} />
        <span>${pick(s.label)}</span>
      </a>`,
    )}
    <div class="set-nav-sep" role="presentation" />
    <a class="navlink" href=${href('appearance')}><${Icon} name="palette" size=${18} /><span>${t('nav.appearance')}</span></a>
    <a class="navlink" href=${href('about')}>
      <${Icon} name="info" size=${18} /><span>${t('nav.about')}</span>
      ${updateReady ? html`<span class="update-dot" title=${t('nav.updateReady')} />` : null}
    </a>
  </nav>`;
}

export function Settings({ route }) {
  const [settings, system, profiles] = useApp((s) => [s.settings, s.system, s.profiles]);
  const [query, setQuery] = useState('');
  const advanced = useAdvanced();
  const sections = settingsSections();
  const focusKey = route.query.focus || null;
  // A section that lives on another screen (an old link): that screen.
  const named = findSection(route.parts[1]);
  const moved = named && named.page ? named : null;
  useEffect(() => {
    if (moved) navigate(focusKey && homeOf(focusKey) ? settingHref(focusKey) : href(moved.page), { replace: true });
  }, [moved, focusKey]);
  // The simple view only lists the sections where it shows something (and the one a link opened).
  const focusHome = focusKey ? homeOf(focusKey) : null;
  const asked = (named && !named.page ? named : null) || (focusHome && focusHome.page === 'settings' ? focusHome.section : null);
  const overview = !advanced && !asked;
  const listed = overview ? [] : sections.filter((s) => s === asked || viewGroups(s.groups, { advanced, system }).groups.length > 0);
  const section = asked || listed[0] || sections[0];
  const getValue = (key) => settings[key];
  const onChange = (key, value) => setSetting(key, value);
  const onReset = (key) => resetSetting(key);
  const usual = defaultProfile(profiles);

  const tokens = fold(query).split(/\s+/).filter(Boolean);
  const searching = tokens.length > 0;
  const inspectGraphics = (system.gpu.rtxPending || system.gpu.upscalersPending) && (searching || section.id === 'image' ||
    (overview && ['vsr_sdk', 'dlss'].includes(settings['image.upscaler'])));
  useEffect(() => {
    if (inspectGraphics) run('system.probeGraphics');
  }, [inspectGraphics]);
  // The search looks through every setting, wherever it lives.
  const index = useMemo(() => {
    const list = [];
    if (!searching) return list;
    for (const s of getSections()) for (const g of s.groups) for (const item of g.items) {
      if (item.status !== 'soon' && !missingCapability(system, item.needs)) list.push({ section: s, item, text: fold(searchText(item, system)) });
    }
    return list;
  }, [searching, system]);

  const matches = searching ? index.filter((e) => tokens.every((tok) => e.text.includes(tok))) : [];

  const resetAll = async () => {
    const ok = await confirmDialog({
      title: t('settings.resetAll.title'),
      text: t('settings.resetAll.text'),
      confirmLabel: t('settings.resetAll.confirm'),
      danger: true,
    });
    if (ok) resetSetting();
  };

  // Lines computed for some settings, under their help.
  const genFor = {
    value: settings['image.frameGen'],
    refreshHz: system.display ? system.display.refreshHz : 0,
    fps: Number(usual && usual.values['video.fps']) || 60,
  };
  const extras = {
    'image.upscaler': inspectGraphics ? { text: t('settings.graphicsDetecting') } : null,
    'image.frameGen': frameGenInfo(genFor),
    'image.frameGenCadence': cadenceInfo(genFor),
  };

  const renderItem = (entry) =>
    entry.section.page
      ? html`<${ElsewhereRow} key=${entry.item.key} item=${entry.item} section=${entry.section} />`
      : html`<${SettingItem}
          key=${entry.item.key}
          item=${entry.item}
          value=${settings[entry.item.key] !== undefined ? settings[entry.item.key] : entry.item.default}
          onChange=${(v) => onChange(entry.item.key, v)}
          onReset=${() => onReset(entry.item.key)}
          system=${system}
          getValue=${getValue}
          showAdvanced=${advanced || searching}
          info=${extras[entry.item.key] || null}
        />`;

  let body;
  if (searching) {
    if (!matches.length) {
      body = html`<div class="tile"><${EmptyState} icon="search" title=${t('settings.search.emptyTitle')} text=${t('settings.search.emptyText', { query })}>
        <${Button} onClick=${() => setQuery('')}>${t('settings.search.clear')}<//>
      <//></div>`;
    } else {
      const bySection = [];
      for (const entry of matches) {
        let bucket = bySection.find((b) => b.section === entry.section);
        if (!bucket) bySection.push((bucket = { section: entry.section, entries: [] }));
        bucket.entries.push(entry);
      }
      body = html`<p class="muted" role="status">${t(matches.length === 1 ? 'settings.search.count.one' : 'settings.search.count.other', { n: matches.length })}</p>
        ${bySection.map(
          (b) => html`<section class="tile set-group" key=${b.section.id} aria-label=${pick(b.section.label)}>
            <h3 class="label set-group-title">${pick(b.section.label)}</h3>
            <div class="set-list">${b.entries.map(renderItem)}</div>
          </section>`,
        )}`;
    }
  } else if (overview) {
    body = ESSENTIALS.map(({ title, keys }) => html`<section class="tile set-group" key=${title} aria-label=${t(title)}>
      <h2 class="label set-group-title">${t(title)}</h2>
      <div class="set-list">${keys.map((key) => {
        const entry = getItemContext(key);
        return entry ? renderItem(entry) : null;
      })}</div>
    </section>`);
  } else if (section.id === 'image') {
    // The picture has a richer view: what the PC does with it, and the methods as cards.
    body = html`<${ImageSettings} focusKey=${focusKey} />`;
  } else {
    // What this view shows of the section (a setting a link points at is shown whatever the view).
    const view = viewGroups(section.groups, { advanced, system, reveal: focusKey, getValue });
    body = html`<div class="set-section-head">
        <h2 class="display set-section-title">${pick(section.label)}</h2>
        ${section.description ? html`<p class="muted pretty">${pick(section.description)}</p>` : null}
      </div>
      ${view.groups.map(
        (g) => html`<${SettingsGroup}
          key=${g.id}
          group=${g}
          values=${settings}
          onChange=${onChange}
          onReset=${onReset}
          system=${system}
          getValue=${getValue}
          focusKey=${focusKey}
          showAdvanced=${advanced}
          extras=${extras}
        />`,
      )}
      ${section.id === 'system' && advanced
        ? html`<section class="tile set-group">
            <h3 class="label set-group-title">${t('settings.resetAll.heading')}</h3>
            <div class="set-row">
              <div class="set-text"><span class="set-label">${t('settings.resetAll.title')}</span><span class="set-help pretty">${t('settings.resetAll.help')}</span></div>
              <div class="set-ctl"><${Button} variant="danger" icon="reset" onClick=${resetAll}>${t('settings.resetAll.button')}<//></div>
            </div>
          </section>`
        : null}
      ${!view.groups.length && view.hidden ? html`<${HiddenSettings} count=${view.hidden} />` : null}`;
  }

  return html`<div class="page page--narrow">
    <${PageHeader} title=${t('nav.settings')} subtitle=${overview ? t('settings.subtitle.simple') : null} back=${!advanced && asked ? href('settings') : null}>
      <${AdvancedSwitch} />
      <div class="input-wrap set-search">
        <${Icon} name="search" size=${18} />
        <input
          type="search"
          class="input"
          placeholder=${t('settings.search.placeholder')}
          aria-label=${t('settings.search.placeholder')}
          value=${query}
          spellcheck=${false}
          autocomplete="off"
          onInput=${(e) => setQuery(e.target.value)}
          onKeyDown=${(e) => {
            if (e.key === 'Escape' && query) {
              e.preventDefault();
              setQuery('');
            }
          }}
        />
      </div>
    <//>
    <div class=${cx('set-layout', overview && 'set-layout--overview')}>
      ${overview ? null : html`<${SectionNav} sections=${listed} current=${searching ? null : section.id} onSearchClear=${() => setQuery('')} />`}
      <div class=${cx('set-content', overview && !searching && 'set-essentials')} key=${searching ? 'search' : overview ? 'overview' : section.id}>${body}</div>
    </div>
  </div>`;
}
