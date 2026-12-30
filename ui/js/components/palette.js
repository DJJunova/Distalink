// Command palette (Ctrl+K): actions, consoles, profiles and settings in one search box.
import { html, useState, useMemo, useRef, useEffect, useLatest, useUid } from '../lib/preact.js';
import { Modal } from './modal.js';
import { Icon } from './icon.js';
import { Kbd } from './ui.js';
import { t, pick } from '../lib/i18n.js';
import { getState, useApp, setSession } from '../store.js';
import { href, navigate } from '../lib/router.js';
import { getSections, missingCapability, fold } from '../lib/schema.js';
import { primaryAction } from '../lib/domain.js';
import { scanConsoles, startStream, openPath, runDiagnostic, run, wakeConsole } from '../lib/actions.js';
import { SECTIONS, OWN_PLACES, settingHref } from '../lib/settings-map.js';
import { psnLogin, xboxLogin } from './accounts.js';

function buildEntries(state) {
  const entries = [];
  const add = (group, entry) => entries.push({ group, ...entry, search: fold(`${entry.label} ${entry.sub || ''} ${entry.keywords || ''}`) });
  const go = (target) => () => navigate(target);

  // ---- places and actions
  add('actions', { id: 'nav-captures', icon: 'camera', label: t('nav.captures'), run: go(href('captures')) });
  for (const section of SECTIONS) {
    add('actions', { id: `nav-${section.id}`, icon: 'settings', label: t(`set.${section.id}`), sub: t('nav.settings'), run: go(href('settings', section.id)) });
    for (const page of section.pages) add('actions', { id: `nav-${section.id}-${page.id}`, icon: 'settings', label: t(`set.${section.id}.${page.id}`), sub: `${t('nav.settings')} › ${t(`set.${section.id}`)}`, run: go(href('settings', section.id, page.id)) });
  }
  add('actions', { id: 'scan', icon: 'refresh', label: t('consoles.scan'), run: scanConsoles });
  add('actions', { id: 'add', icon: 'plus', label: t('consoles.add'), run: go(href('add')) });
  add('actions', { id: 'diag', icon: 'activity', label: t('network.runDiag'), run: () => { navigate(href('settings', 'connection', 'network')); runDiagnostic({}); } });
  if (state.controllers.length) add('actions', { id: 'padtest', icon: 'gamepad', label: t('set.controls.test'), run: go(href('settings', 'controls', 'test')) });
  add('actions', { id: 'open-captures', icon: 'folder', label: t('about.openCaptures'), run: () => openPath('captures') });
  add('actions', { id: 'open-logs', icon: 'folder', label: t('about.openLogs'), run: () => openPath('logs') });
  add('actions', { id: 'open-data', icon: 'folder', label: t('about.openData'), run: () => openPath('data') });
  if (state.psn.signedIn) add('actions', { id: 'psn-out', icon: 'logout', label: t('psn.logout'), run: () => run('psn.logout') });
  else add('actions', { id: 'psn-in', icon: 'globe', label: t('psn.login'), run: psnLogin });
  if (!state.xbox.signedIn) add('actions', { id: 'xbox-in', icon: 'globe', label: t('xbox.login'), run: xboxLogin });
  add('actions', { id: 'quit', icon: 'power', label: t('palette.quit'), run: () => run('app.quit') });

  // ---- consoles
  for (const cons of state.consoles) {
    const action = primaryAction(cons);
    add('consoles', {
      id: `c-${cons.id}`,
      icon: action.icon,
      label: t(`palette.console.${action.kind}`, { name: cons.name }),
      sub: `${cons.model} · ${t(`status.${cons.status}`)}`,
      keywords: `${cons.host} ${cons.kind}`,
      run: () => {
        if (action.kind === 'pair') navigate(href('pair', cons.id));
        else if (action.kind === 'retry') scanConsoles();
        else startStream(cons.id, action.kind === 'wake' ? { wake: true } : undefined);
      },
    });
    if (cons.registered && cons.status === 'standby') {
      add('consoles', { id: `w-${cons.id}`, icon: 'power', label: t('palette.console.wakeOnly', { name: cons.name }), run: () => wakeConsole(cons.id) });
    }
  }

  // ---- profiles
  for (const profile of state.profiles) {
    add('profiles', { id: `p-${profile.id}`, icon: 'profiles', label: profile.name, sub: profile.summary, run: go(href('settings', 'consoles', 'profile', profile.id)) });
  }

  // ---- settings
  for (const section of getSections()) {
    for (const group of section.groups) {
      for (const item of group.items) {
        if (item.status === 'soon' || missingCapability(state.system, item.needs)) continue;
        add('settings', {
          id: `s-${item.key}`,
          icon: 'settings',
          label: pick(item.label),
          sub: placeOf(item.key),
          keywords: [item.key, item.label.fr, item.label.en, pick(section.label), pick(group.label), item.help && pick(item.help), ...(item.options || []).map((o) => pick(o.label))].filter(Boolean).join(' '),
          run: go(settingHref(item.key)),
        });
      }
    }
  }
  for (const { id, at, words = [], when } of OWN_PLACES) {
    if (when && !when(state.app)) continue;
    const target = href('settings', ...at, { focus: id });
    add('settings', { id: `o-${id}`, icon: 'settings', label: t(id), sub: placeAt(target), keywords: words.map((w) => t(w)).join(' '), run: go(target) });
  }
  return entries;
}

/** "Image › Retouches": where a setting is. */
const placeOf = (key) => placeAt(settingHref(key));
function placeAt(target) {
  const [, section, page] = target.split('?')[0].slice(1).split('/').filter(Boolean);
  if (!section) return t('nav.captures');
  if (page === 'profile') return t('profiles.heading');
  return page ? `${t(`set.${section}`)} › ${t(`set.${section}.${page}`)}` : t(`set.${section}`);
}

const GROUP_ORDER = ['actions', 'consoles', 'profiles', 'settings'];

function filterEntries(entries, query) {
  const tokens = fold(query).split(/\s+/).filter(Boolean);
  if (!tokens.length) return entries.filter((e) => e.group === 'consoles' || (e.group === 'actions' && !/^(open|nav)-/.test(e.id)));
  const scored = [];
  for (const entry of entries) {
    if (!tokens.every((tok) => entry.search.includes(tok))) continue;
    const label = fold(entry.label);
    const score = label.startsWith(tokens[0]) ? 0 : label.includes(tokens[0]) ? 1 : 2;
    scored.push({ entry, score });
  }
  scored.sort((a, b) => a.score - b.score || GROUP_ORDER.indexOf(a.entry.group) - GROUP_ORDER.indexOf(b.entry.group));
  return scored.slice(0, 40).map((s) => s.entry);
}

export function CommandPalette() {
  const [consoles, profiles, psn, system] = useApp((s) => [s.consoles, s.profiles, s.psn, s.system]);
  const [query, setQuery] = useState('');
  const [index, setIndex] = useState(0);
  const listRef = useRef(null);
  const inputRef = useRef(null);
  const baseId = useUid('cmd');
  const entries = useMemo(() => buildEntries(getState()), [consoles, profiles, psn, system]);
  const results = useMemo(() => {
    const flat = filterEntries(entries, query);
    return GROUP_ORDER.flatMap((g) => flat.filter((e) => e.group === g));
  }, [entries, query]);
  const active = Math.min(index, Math.max(0, results.length - 1));

  useEffect(() => {
    if (system.gpu.rtxPending || system.gpu.upscalersPending) run('system.probeGraphics');
  }, [system.gpu.rtxPending, system.gpu.upscalersPending]);

  useEffect(() => {
    const el = listRef.current && listRef.current.querySelector('[aria-selected="true"]');
    if (el) el.scrollIntoView({ block: 'nearest' });
  }, [active, results]);

  const close = () => setSession({ paletteOpen: false });
  const runEntry = (entry) => {
    close();
    if (entry) entry.run();
  };

  const step = (dir) => setIndex(results.length ? (active + dir + results.length) % results.length : 0);
  // (Home and End are left to the text being typed: they move the caret)
  const onKeyDown = (e) => {
    if (e.key === 'ArrowDown' || e.key === 'ArrowUp') {
      e.preventDefault();
      step(e.key === 'ArrowDown' ? 1 : -1);
    } else if (e.key === 'Enter') {
      e.preventDefault();
      runEntry(results[active]);
    }
  };
  // The same with a controller (see lib/nav.js).
  const latest = useLatest((e) => {
    const { action } = e.detail;
    if (action !== 'up' && action !== 'down' && action !== 'accept') return;
    e.preventDefault();
    if (action === 'accept') runEntry(results[active]);
    else step(action === 'down' ? 1 : -1);
  });
  useEffect(() => {
    const el = inputRef.current;
    const onNav = (e) => latest.current(e);
    el.addEventListener('nav', onNav);
    return () => el.removeEventListener('nav', onNav);
  }, []);

  let lastGroup = null;
  const rows = [];
  results.forEach((entry, i) => {
    if (entry.group !== lastGroup) {
      lastGroup = entry.group;
      rows.push(html`<div class="palette-group" key=${`g-${entry.group}`} role="presentation">${t(`palette.group.${entry.group}`)}</div>`);
    }
    rows.push(html`<button
      key=${entry.id}
      id=${`${baseId}-${i}`}
      type="button"
      role="option"
      class="palette-item"
      aria-selected=${i === active ? 'true' : 'false'}
      tabindex="-1"
      onPointerMove=${() => { if (i !== active) setIndex(i); }}
      onClick=${() => runEntry(entry)}
    >
      <${Icon} name=${entry.icon} size=${18} />
      <span class="grow truncate">${entry.label}</span>
      ${entry.sub ? html`<span class="palette-item-sub truncate">${entry.sub}</span>` : null}
    </button>`);
  });

  return html`<${Modal} title=${t('palette.title')} onClose=${close} class="palette" bare>
    <div class="palette-input">
      <${Icon} name="search" size=${20} />
      <input
        ref=${inputRef}
        type="text"
        role="combobox"
        aria-expanded="true"
        aria-controls=${`${baseId}-list`}
        aria-activedescendant=${results.length ? `${baseId}-${active}` : null}
        aria-label=${t('palette.placeholder')}
        placeholder=${t('palette.placeholder')}
        autocomplete="off"
        spellcheck=${false}
        autofocus
        value=${query}
        onInput=${(e) => {
          setQuery(e.target.value);
          setIndex(0);
        }}
        onKeyDown=${onKeyDown}
      />
      <${Kbd} combo="Esc" />
    </div>
    <div class="palette-list" id=${`${baseId}-list`} role="listbox" aria-label=${t('palette.results')} ref=${listRef}>
      ${rows.length ? rows : html`<p class="palette-empty">${t('palette.empty', { query })}</p>`}
    </div>
  <//>`;
}
