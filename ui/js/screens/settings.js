// Settings, generated from data/settings.schema.json: section navigation, groups, one
// control per item type, and a search box that filters across every section.
//
// Two views (lib/settings-view.js): the simple one by default, and the advanced one, which
// adds what the schema marks "advanced". A link that leads to an advanced setting shows that
// setting whatever the view, and the search looks through all of them.
//
// The items whose scope is "profile" (what the console sends) are shown with the others:
// their values are those of the default stream profile, and changing one saves that profile.
import { html, cx, useState, useMemo, useEffect } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t, tn, pick } from '../lib/i18n.js';
import { getSections, findSection, isProfileItem, missingCapability, searchText, fold, getItemContext } from '../lib/schema.js';
import { useAdvanced, setAdvanced, viewGroups } from '../lib/settings-view.js';
import { frameGenInfo } from '../lib/framegen.js';
import { setSetting, resetSetting, run } from '../lib/actions.js';
import { href } from '../lib/router.js';
import { confirmDialog } from '../lib/dialogs.js';
import { defaultProfile, hasOwnProfile, profileOf } from '../lib/domain.js';
import { PageHeader, Button, ButtonLink, EmptyState, Badge } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { SettingItem, SettingsGroup } from '../components/setting-item.js';
import { Switch } from '../components/form.js';

const SECTION_ICONS = {
  broadcast: 'broadcast', sparkles: 'sparkles', volume: 'volume', gamepad: 'gamepad', activity: 'activity',
  power: 'power', camera: 'camera', keyboard: 'keyboard', settings: 'settings',
};

const ESSENTIALS = [
  { title: 'settings.essentials.session', keys: ['session.defaultProfile', 'image.upscaler', 'display.startFullscreen'] },
  { title: 'settings.essentials.audio', keys: ['audio.device', 'audio.volume'] },
  { title: 'settings.essentials.app', keys: ['system.language'] },
];

/** Saves one value of a profile; the host keeps the others as they are. */
const saveProfileValue = (profile, key, value) => run('profiles.save', { profile: { id: profile.id, name: profile.name, values: { [key]: value } } });

/** Asks, then puts a built-in profile back to the values it came with. */
export async function resetProfile(profile) {
  const ok = await confirmDialog({
    title: t('profiles.reset.title', { name: profile.name }),
    text: t('profiles.reset.text'),
    confirmLabel: t('profiles.reset.confirm'),
  });
  if (!ok) return false;
  const res = await run('profiles.reset', { id: profile.id });
  return res.ok;
}

/** Under the choice of the default profile: what it asks for, and the consoles that do not follow it. */
function DefaultProfileInfo({ profile, profiles, consoles }) {
  const others = consoles.filter((c) => c.registered && hasOwnProfile(c, profiles) && c.defaultProfileId !== profile.id);
  return html`<div class="set-row set-profile-info">
    <div class="set-text">
      <span class="set-label">
        <span>${profile.summary}</span>
        ${profile.modified ? html`<${Badge} tone="accent">${t('profiles.modified')}<//>` : null}
        ${profile.experimental ? html`<${Badge} tone="warn">${t('common.experimental')}<//>` : null}
      </span>
      ${others.length
        ? html`<span class="set-help pretty">${t(others.length === 1 ? 'settings.stream.ownProfile.one' : 'settings.stream.ownProfile.other', {
            consoles: others.map((c) => `${c.name} (${profileOf(c, profiles).name})`).join(', '),
          })}</span>`
        : null}
    </div>
    <div class="set-ctl">
      ${profile.modified ? html`<${Button} icon="reset" onClick=${() => resetProfile(profile)}>${t('profiles.reset.action')}<//>` : null}
      <${ButtonLink} href=${href('profiles')} iconEnd="arrow-right">${t('settings.stream.allProfiles')}<//>
    </div>
  </div>`;
}

/** "12 réglages avancés masqués · Afficher": what the simple view leaves out of a page. */
export function HiddenSettings({ count }) {
  if (!count) return null;
  return html`<p class="set-more" role="note">
    <${Icon} name="settings" size=${16} />
    <span>${tn('settings.hidden', count)}</span>
    <button type="button" class="link link--inline" onClick=${() => setAdvanced(true)}>${t('settings.hidden.show')}</button>
  </p>`;
}

/** The switch between the two views, as a labelled control for a page header. */
export function AdvancedSwitch() {
  const advanced = useAdvanced();
  return html`<label class="set-advanced" title=${t('settings.advanced.help')}>
    <${Switch} checked=${advanced} onChange=${(on) => setAdvanced(on)} label=${t('settings.advanced')} />
    <span>${t('settings.advanced')}</span>
  </label>`;
}

function SectionNav({ sections, current, onSearchClear }) {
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
    <a class="navlink" href=${href('about')}><${Icon} name="info" size=${18} /><span>${t('nav.about')}</span></a>
  </nav>`;
}

export function Settings({ route }) {
  const [settings, system, profiles, consoles] = useApp((s) => [s.settings, s.system, s.profiles, s.consoles]);
  const [query, setQuery] = useState('');
  const advanced = useAdvanced();
  const sections = getSections();
  const focusKey = route.query.focus || null;
  // The simple view only lists the sections where it shows something (and the one a link opened).
  const asked = findSection(route.parts[1]) || getItemContext(focusKey)?.section;
  const overview = !advanced && !asked;
  const listed = overview ? [] : sections.filter((s) => s === asked || viewGroups(s.groups, { advanced, system }).groups.length > 0);
  const section = asked || listed[0] || sections[0];
  const getValue = (key) => settings[key];
  const onChange = (key, value) => setSetting(key, value);
  const onReset = (key) => resetSetting(key);
  // The stream settings shown here are those of the default profile.
  const usual = defaultProfile(profiles);
  const profileValues = usual ? usual.values : {};
  const getProfileValue = (key) => (key in profileValues ? profileValues[key] : settings[key]);
  const onProfileChange = (key, value) => {
    if (usual) saveProfileValue(usual, key, value);
  };

  const tokens = fold(query).split(/\s+/).filter(Boolean);
  const searching = tokens.length > 0;
  const inspectGraphics = system.gpu.rtxPending && (searching || section.id === 'image' ||
    (overview && ['vsr_sdk', 'dlss'].includes(settings['image.upscaler'])));
  useEffect(() => {
    if (inspectGraphics) run('system.probeGraphics');
  }, [inspectGraphics]);
  const index = useMemo(() => {
    const list = [];
    if (!searching) return list;
    for (const s of sections) for (const g of s.groups) for (const item of g.items) {
      if (item.status !== 'soon' && !missingCapability(system, item.needs)) list.push({ section: s, item, text: fold(searchText(item, system)) });
    }
    return list;
  }, [sections, searching, system]);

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
  const extras = {
    'image.upscaler': inspectGraphics ? { text: t('settings.graphicsDetecting') } : null,
    'image.frameGen': frameGenInfo({
      value: settings['image.frameGen'],
      refreshHz: system.display ? system.display.refreshHz : 0,
      fps: Number(getProfileValue('video.fps')) || 60,
    }),
  };

  const renderItem = (entry) =>
    isProfileItem(entry.item)
      ? html`<${SettingItem}
          key=${entry.item.key}
          item=${entry.item}
          value=${profileValues[entry.item.key] !== undefined ? profileValues[entry.item.key] : entry.item.default}
          onChange=${(v) => onProfileChange(entry.item.key, v)}
          system=${system}
          getValue=${getProfileValue}
          showAdvanced=${advanced || searching}
        />`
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
        if (!entry) return null;
        const row = renderItem(entry);
        return key === 'session.defaultProfile' && usual
          ? [row, html`<${DefaultProfileInfo} key="profile-info" profile=${usual} profiles=${profiles} consoles=${consoles} />`]
          : row;
      })}</div>
    </section>`);
  } else {
    // A group holds either global settings or values of the default profile (one tile of
    // each when it mixes both).
    const split = [];
    for (const g of section.groups) {
      const global = g.items.filter((it) => !isProfileItem(it));
      const ofProfile = g.items.filter(isProfileItem);
      if (global.length) split.push({ ...g, items: global, ofProfile: false });
      if (ofProfile.length && usual) split.push({ ...g, id: `${g.id}-profile`, items: ofProfile, ofProfile: true });
    }
    // What this view shows of them (a setting a link points at is shown whatever the view).
    const groups = [];
    let hidden = 0;
    for (const g of split) {
      const view = viewGroups([g], { advanced, system, reveal: focusKey, getValue: g.ofProfile ? getProfileValue : getValue });
      hidden += view.hidden;
      if (view.groups.length) groups.push(view.groups[0]);
    }
    body = html`<div class="set-section-head">
        <h2 class="display set-section-title">${pick(section.label)}</h2>
        ${section.description ? html`<p class="muted pretty">${pick(section.description)}</p>` : null}
      </div>
      ${groups.map((g) =>
        g.ofProfile
          ? html`<${SettingsGroup}
              key=${g.id}
              group=${g}
              values=${profileValues}
              onChange=${onProfileChange}
              system=${system}
              getValue=${getProfileValue}
              focusKey=${focusKey}
              showAdvanced=${advanced}
            />`
          : html`<${SettingsGroup}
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
              footer=${usual && g.items.some((it) => it.key === 'session.defaultProfile')
                ? html`<${DefaultProfileInfo} profile=${usual} profiles=${profiles} consoles=${consoles} />`
                : null}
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
      ${!groups.length && hidden ? html`<${HiddenSettings} count=${hidden} />` : null}`;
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

/** Link to a setting inside its section, highlighted. */
export function settingHref(key) {
  const ctx = getItemContext(key);
  return ctx ? href('settings', ctx.section.id, { focus: key }) : href('settings');
}
