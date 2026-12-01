// Flux: what the console sends, held in stream profiles (built-in and custom), and the
// choice of the profile every console uses unless it has one of its own. It is the only
// place of these values. The editor is generated from the schema items whose scope is
// "profile"; changes are a draft until "Enregistrer" sends profiles.save. A built-in
// profile can be adjusted too: it keeps its name, and "profiles.reset" gives it back the
// values it came with.
import { html, cx, useState, useRef } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t, tn } from '../lib/i18n.js';
import { sectionsForScope, profileSummary, defaultOf } from '../lib/schema.js';
import { run } from '../lib/actions.js';
import { href, navigate } from '../lib/router.js';
import { confirmDialog } from '../lib/dialogs.js';
import { pushToast } from '../lib/toasts.js';
import { defaultProfile, hasOwnProfile, profileOf } from '../lib/domain.js';
import { PageHeader, Button, ButtonLink, Badge, Notice, EmptyState } from '../components/ui.js';
import { Menu } from '../components/popover.js';
import { Icon } from '../components/icon.js';
import { SettingsGroup, PageSettings, HiddenSettings, AdvancedSwitch } from '../components/setting-item.js';
import { useAdvanced, viewGroups } from '../lib/settings-view.js';

function profileDefaults() {
  const values = {};
  for (const section of sectionsForScope('profile')) for (const g of section.groups) for (const item of g.items) values[item.key] = defaultOf(item.key);
  return values;
}

async function duplicateProfile(id) {
  const res = await run('profiles.duplicate', { id });
  if (res.ok && res.result && res.result.id) navigate(href('profiles', res.result.id));
}

/** Asks, then puts a built-in profile back to the values it came with. */
async function resetProfile(profile) {
  const ok = await confirmDialog({
    title: t('profiles.reset.title', { name: profile.name }),
    text: t('profiles.reset.text'),
    confirmLabel: t('profiles.reset.confirm'),
  });
  if (!ok) return false;
  const res = await run('profiles.reset', { id: profile.id });
  return res.ok;
}

async function deleteProfile(profile, consoles) {
  const users = consoles.filter((c) => c.defaultProfileId === profile.id);
  const ok = await confirmDialog({
    title: t('profiles.delete.title', { name: profile.name }),
    text: users.length ? t('profiles.delete.textUsed', { consoles: users.map((c) => c.name).join(', ') }) : profile.default ? t('profiles.delete.textDefault') : t('profiles.delete.text'),
    confirmLabel: t('common.delete'),
    danger: true,
  });
  if (!ok) return false;
  const res = await run('profiles.delete', { id: profile.id });
  return res.ok;
}

function ProfileBadges({ profile, users }) {
  return html`${profile.builtin ? html`<${Badge}>${t('profiles.builtin')}<//>` : html`<${Badge} tone="accent">${t('profiles.custom')}<//>`}
    ${profile.default ? html`<${Badge} tone="ok">${t('profiles.default')}<//>` : null}
    ${profile.modified ? html`<${Badge} tone="accent">${t('profiles.modified')}<//>` : null}
    ${profile.experimental ? html`<${Badge} tone="warn">${t('common.experimental')}<//>` : null}
    ${users && users.length ? html`<${Badge} tone="outline" title=${users.map((c) => c.name).join(', ')}>${tn('profiles.usedBy', users.length)}<//>` : null}`;
}

/** Under the choice of the default profile: what it asks for, and the consoles that keep a profile of their own. */
function DefaultProfileInfo({ profile, profiles, consoles }) {
  const others = consoles.filter((c) => c.registered && hasOwnProfile(c, profiles) && c.defaultProfileId !== profile.id);
  return html`<div class="set-row set-profile-info">
    <div class="set-text">
      <span class="set-label"><span>${profile.summary}</span></span>
      ${others.length
        ? html`<span class="set-help pretty">${t(others.length === 1 ? 'settings.stream.ownProfile.one' : 'settings.stream.ownProfile.other', {
            consoles: others.map((c) => `${c.name} (${profileOf(c, profiles).name})`).join(', '),
          })}</span>`
        : null}
    </div>
  </div>`;
}

function ProfileCard({ profile, consoles }) {
  const users = consoles.filter((c) => c.defaultProfileId === profile.id);
  // (what the card's own buttons do is not repeated here)
  const menu = [
    profile.modified ? { label: t('profiles.reset.action'), icon: 'reset', onSelect: () => resetProfile(profile) } : null,
    profile.builtin ? null : { label: t('common.delete'), icon: 'trash', danger: true, onSelect: () => deleteProfile(profile, consoles) },
  ].filter(Boolean);
  return html`<article class="tile profile-card" aria-label=${profile.name}>
    <div class="row row--top">
      <div class="grow">
        <h3 class="profile-name display">${profile.name}</h3>
        <p class="profile-summary muted">${profile.summary}</p>
      </div>
      ${menu.length ? html`<${Menu} items=${menu} label=${t('common.moreActions')} trigger=${html`<${Icon} name="more" size=${20} />`} />` : null}
    </div>
    <div class="row row--wrap row--tight"><${ProfileBadges} profile=${profile} users=${users} /></div>
    <div class="tile-grow" />
    <div class="row row--wrap">
      <${ButtonLink} href=${href('profiles', profile.id)} icon="edit">${t('common.edit')}<//>
      <${Button} variant="ghost" icon="copy" onClick=${() => duplicateProfile(profile.id)}>${t('profiles.duplicate')}<//>
    </div>
  </article>`;
}

function ProfileList({ focusKey }) {
  const [profiles, consoles] = useApp((s) => [s.profiles, s.consoles]);
  const builtin = profiles.filter((p) => p.builtin);
  const custom = profiles.filter((p) => !p.builtin);
  const usual = defaultProfile(profiles);
  return html`<div class="page">
    <${PageHeader} title=${t('nav.profiles')} subtitle=${t('profiles.subtitle')}>
      <${ButtonLink} variant="primary" icon="plus" href=${href('profiles', 'new')}>${t('profiles.new')}<//>
    <//>
    <div class="page--narrow-block">
      <${PageSettings}
        sectionId="stream"
        groupIds=${['profile']}
        focusKey=${focusKey}
        footers=${usual ? { profile: html`<${DefaultProfileInfo} profile=${usual} profiles=${profiles} consoles=${consoles} />` } : null}
      />
    </div>
    <section class="stack" aria-label=${t('profiles.customTitle')}>
      <h2 class="label">${t('profiles.customTitle')}</h2>
      ${custom.length
        ? html`<div class="cards">${custom.map((p) => html`<${ProfileCard} key=${p.id} profile=${p} consoles=${consoles} />`)}</div>`
        : html`<div class="tile"><${EmptyState} icon="profiles" title=${t('profiles.empty.title')} text=${t('profiles.empty.text')} /></div>`}
    </section>
    <section class="stack" aria-label=${t('profiles.builtinTitle')}>
      <h2 class="label">${t('profiles.builtinTitle')}</h2>
      <div class="cards">${builtin.map((p) => html`<${ProfileCard} key=${p.id} profile=${p} consoles=${consoles} />`)}</div>
    </section>
  </div>`;
}

function ProfileEditor({ id, focusKey }) {
  const [profiles, system, settings, consoles] = useApp((s) => [s.profiles, s.system, s.settings, s.consoles]);
  const isNew = id === 'new';
  const profile = isNew ? null : profiles.find((p) => p.id === id);
  const [saving, setSaving] = useState(false);
  const advanced = useAdvanced();
  const fresh = useRef(null);
  if (isNew && !fresh.current) fresh.current = { name: t('profiles.newName'), values: profileDefaults() };

  // The host is the truth: a draft belongs to the stored profile it was started from. When
  // that one really changes (save, reset, language) or only arrives now, the draft starts
  // again from it, in the same render: no frame shows an editor without its profile.
  const signature = profile ? JSON.stringify([profile.name, profile.values]) : '';
  const [draft, setDraft] = useState(null);
  const base = isNew ? fresh.current : profile ? { name: profile.name, values: profile.values } : { name: '', values: {} };
  const current = (d) => (d && d.signature === signature ? d : { signature, name: base.name, values: { ...base.values } });
  const { name, values } = current(draft);
  const setName = (next) => setDraft((d) => ({ ...current(d), name: next }));

  if (!isNew && !profile) {
    return html`<div class="page page--form">
      <${PageHeader} title=${t('profiles.missing.title')} back=${href('profiles')} />
      <div class="tile"><${EmptyState} icon="profiles" title=${t('profiles.missing.title')} text=${t('profiles.missing.text')}>
        <${ButtonLink} variant="primary" href=${href('profiles')}>${t('nav.profiles')}<//>
      <//></div>
    </div>`;
  }

  // A built-in profile keeps its name (it follows the language of the application).
  const builtin = !isNew && profile.builtin;
  const trimmed = builtin ? profile.name : name.trim();
  const dirty = isNew || (!builtin && name !== profile.name) || JSON.stringify(values) !== JSON.stringify(profile.values);
  const getValue = (key) => (key in values ? values[key] : settings[key]);
  // The same two views as the settings: the simple one leaves the advanced items out
  // (except the one a link points at).
  const shown = [];
  let hidden = 0;
  for (const section of sectionsForScope('profile')) {
    const view = viewGroups(section.groups, { advanced, reveal: focusKey, getValue, system });
    hidden += view.hidden;
    for (const group of view.groups) shown.push({ id: `${section.id}-${group.id}`, group });
  }

  const save = async () => {
    if (!trimmed) return;
    setSaving(true);
    const res = await run('profiles.save', { profile: { id: isNew ? '' : profile.id, name: trimmed, values } });
    setSaving(false);
    if (!res.ok) return;
    pushToast({ level: 'success', message: t('profiles.saved', { name: trimmed }), duration: 3000 });
    if (isNew) navigate(href('profiles', res.result && res.result.id ? res.result.id : ''), { replace: true });
  };

  return html`<div class="page page--form">
    <${PageHeader}
      title=${isNew ? t('profiles.new') : t('profiles.editTitle', { name: profile.name })}
      subtitle=${profileSummary(values)}
      back=${href('profiles')}
    >
      <${AdvancedSwitch} />
    <//>

    ${isNew ? null : html`<div class="row row--wrap row--tight"><${ProfileBadges} profile=${profile} users=${consoles.filter((c) => c.defaultProfileId === profile.id)} /></div>`}

    ${builtin
      ? html`<${Notice} tone="accent" icon="profiles" title=${t('profiles.builtinNote.title')}>
          <p>${profile.modified ? t('profiles.builtinNote.modified') : t('profiles.builtinNote.text')}</p>
          <div class="row row--wrap" style="margin-top:1rem">
            ${profile.modified ? html`<${Button} variant="solid" icon="reset" onClick=${() => resetProfile(profile)}>${t('profiles.reset.action')}<//>` : null}
            <${Button} icon="copy" onClick=${() => duplicateProfile(profile.id)}>${t('profiles.duplicate')}<//>
          </div>
        <//>`
      : html`<section class="tile set-group">
          <h3 class="label set-group-title">${t('profiles.identity')}</h3>
          <div class="set-row set-row--stacked">
            <label class="set-text" for="profile-name"><span class="set-label">${t('profiles.name')}</span></label>
            <div class="set-ctl">
              <input
                id="profile-name"
                class="input"
                type="text"
                maxlength="60"
                value=${name}
                aria-invalid=${trimmed ? null : 'true'}
                onInput=${(e) => setName(e.target.value)}
              />
            </div>
          </div>
          ${trimmed ? null : html`<p class="field-error" role="alert">${t('profiles.nameRequired')}</p>`}
        </section>`}

    ${shown.map(
      ({ id: groupId, group }) => html`<${SettingsGroup}
        key=${groupId}
        group=${group}
        values=${values}
        onChange=${(key, v) => setDraft((d) => ({ ...current(d), values: { ...current(d).values, [key]: v } }))}
        system=${system}
        getValue=${getValue}
        focusKey=${focusKey}
        showAdvanced=${advanced}
      />`,
    )}
    <${HiddenSettings} count=${hidden} />

    <div class=${cx('form-bar', dirty && 'form-bar--sticky', 'row', 'row--wrap', 'row--between')} role="group" aria-label=${t('profiles.actions')}>
      <div class="row row--wrap">
        ${isNew || builtin
          ? null
          : html`<${Button}
              variant="danger-ghost"
              icon="trash"
              onClick=${async () => {
                if (await deleteProfile(profile, consoles)) navigate(href('profiles'));
              }}
            >${t('profiles.deleteThis')}<//>`}
      </div>
      <div class="row">
        ${dirty && !isNew ? html`<span class="muted small" role="status">${t('profiles.unsaved')}</span>` : null}
        ${isNew ? null : html`<${Button} disabled=${!dirty} onClick=${() => setDraft(null)}>${t('profiles.revert')}<//>`}
        <${Button} variant="primary" icon="check" busy=${saving} disabled=${!dirty || !trimmed} onClick=${save}>${t('common.save')}<//>
      </div>
    </div>
  </div>`;
}

export function Profiles({ route }) {
  const id = route.parts[1];
  const focusKey = route.query.focus || null;
  if (id) return html`<${ProfileEditor} key=${id} id=${id} focusKey=${focusKey} />`;
  return html`<${ProfileList} focusKey=${focusKey} />`;
}
