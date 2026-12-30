// Settings, "Consoles et profils": every console known here, each with its page; and the stream
// profiles, which hold what a console is asked to send.
import { html, useEffect, useLatest, useRef, useState } from '../lib/preact.js';
import { useApp, useSession, setSession, useStreamerMode } from '../store.js';
import { t, tn } from '../lib/i18n.js';
import { fmtAgo, fmtWhen, fmtDuration, fmtMs } from '../lib/format.js';
import { consoleState, mask, isXbox, isCapture, isPlayStation, defaultProfile, hasOwnProfile, profileOf } from '../lib/domain.js';
import { href, navigate } from '../lib/router.js';
import { run, scanConsoles, updateConsole, removeConsole } from '../lib/actions.js';
import { confirmDialog } from '../lib/dialogs.js';
import { pushToast } from '../lib/toasts.js';
import { usePref } from '../lib/prefs.js';
import { isValidHost } from '../lib/hosts.js';
import { sectionsForScope, profileSummary, defaultOf } from '../lib/schema.js';
import { Button, ButtonLink, Badge, Notice, EmptyState } from '../components/ui.js';
import { FindTips } from '../components/find-tips.js';
import { Icon } from '../components/icon.js';
import { Sheet } from '../components/sheet.js';
import { SettingRow, SettingRows, ProfilePick, relevant } from '../components/row.js';
import { Switch, TextField } from '../components/form.js';
import { CardSettings } from '../components/cards.js';

const CONSOLES = () => href('settings', 'consoles');
const profileHref = (id, query) => href('settings', 'consoles', 'profile', id, query);

/** A line of a list that leads somewhere, or holds one control. */
function Line({ name, help, children, id, label = false }) {
  const Text = label ? 'label' : 'div';
  return html`<div class="r"><${Text} class="r-text" for=${label ? id : null}><span class="r-name">${name}</span>${help ? html`<span class="r-help">${help}</span>` : null}<//><div class="r-ctl">${children}</div></div>`;
}

// ------------------------------------------------------------------ the list
function ConsoleLink({ cons }) {
  return html`<a class="r r--way cons" href=${href('settings', 'consoles', cons.id)} data-off=${cons.status === 'offline' ? 'true' : null}>
    ${cons.scene && cons.scene.small ? html`<img class="cons-pic" src=${cons.scene.small} alt="" decoding="async" />` : html`<span class="cons-pic" />`}
    <span class="r-text"><span class="cons-name truncate">${cons.name}</span><span class="cons-sub"><i class="dot" data-s=${cons.status} />${consoleState(cons)} · ${cons.model || cons.kind}</span></span>
    ${cons.pinned ? html`<${Icon} name="pin" size=${18} />` : null}
    <${Icon} name="chevron-right" size=${19} strokeWidth=${2.4} />
  </a>`;
}

function Sessions() {
  const consoles = useApp((s) => s.consoles);
  const log = usePref('sessionLog', null);
  let rows = Array.isArray(log) ? log : [];
  if (!rows.length) rows = consoles.filter((c) => c.lastSession).map((c) => ({ consoleId: c.id, consoleName: c.name, ...c.lastSession }));
  rows = rows.filter((r) => r && r.startedAt > 0).sort((a, b) => b.startedAt - a.startedAt).slice(0, 5);
  return rows.length
    ? html`<section class="g"><h2 class="g-head">${t('consoles.sessions')}</h2><div class="rows">${rows.map(
        (r) => html`<${Line} key=${`${r.consoleId}-${r.startedAt}`} name=${[r.consoleName, r.profileName].filter(Boolean).join(' · ')} help=${fmtWhen(r.startedAt)}><span class="r-value">${fmtDuration(r.durationSec)}</span><//>`,
      )}</div></section>`
    : null;
}

function Badges({ profile }) {
  return html`${profile.default ? html` <${Badge} tone="ok">${t('profiles.default')}<//>` : null}${profile.modified ? html` <${Badge}>${t('profiles.modified')}<//>` : null}${profile.experimental ? html` <${Badge} tone="warn">${t('common.experimental')}<//>` : null}`;
}

function List({ focus }) {
  const [consoles, hidden, profiles] = useApp((s) => [s.consoles, s.hiddenConsoles, s.profiles]);
  const scanning = useSession((s) => s.scanning);
  const own = profiles.filter((p) => !p.builtin);
  const others = consoles.filter((c) => c.registered && hasOwnProfile(c, profiles) && c.defaultProfileId !== (defaultProfile(profiles) || {}).id);
  const info = others.length
    ? { text: t(others.length === 1 ? 'settings.stream.ownProfile.one' : 'settings.stream.ownProfile.other', { consoles: others.map((c) => `${c.name} (${profileOf(c, profiles).name})`).join(', ') }) }
    : null;
  return html`<${Sheet} id="consoles" title=${t('set.consoles')}>
    <section class="g">
      <div class="g-head"><h2>${t('nav.consoles')}</h2><em><${Button} size="sm" icon="refresh" busy=${scanning} onClick=${scanConsoles}>${scanning ? t('conn.scanning') : t('consoles.scan')}<//><${ButtonLink} size="sm" icon="plus" href=${href('add')}>${t('consoles.add')}<//></em></div>
      ${consoles.length ? html`<div class="rows">${consoles.map((c) => html`<${ConsoleLink} key=${c.id} cons=${c} />`)}</div>` : html`<${Notice} icon="console" title=${t('consoles.empty.title')}>${t('consoles.empty.text')}<//>`}
      ${hidden.length ? html`<div class="rows">${hidden.map((c) => html`<${Line} key=${c.id} name=${c.name} help=${t('consoles.hidden.one', { model: c.model || c.kind })}><${Button} size="sm" icon="eye" onClick=${() => updateConsole(c.id, { hidden: false })}>${t('consoles.hidden.show')}<//><//>`)}</div>` : null}
    </section>
    <section class="g">
      <div class="g-head"><h2>${t('profiles.heading')}</h2><em><${ButtonLink} size="sm" icon="plus" href=${profileHref('new')}>${t('profiles.new')}<//></em></div>
      <p class="g-text">${t('profiles.subtitle')}</p>
      <${SettingRows} keys=${['session.defaultProfile']} focus=${focus} extras=${{ 'session.defaultProfile': info }} />
      <div class="rows">${[...own, ...profiles.filter((p) => p.builtin)].map(
        (p) => html`<a key=${p.id} class="r r--way" href=${profileHref(p.id)}><span class="r-text"><span class="r-name">${p.name}<${Badges} profile=${p} /></span><span class="r-help">${p.summary}</span></span><${Icon} name="chevron-right" size=${19} strokeWidth=${2.4} /></a>`,
      )}</div>
    </section>
    <${Sessions} />
  <//>`;
}

// ------------------------------------------------------------------ one console
function ConsolePage({ cons }) {
  const profiles = useApp((s) => s.profiles);
  const hide = useStreamerMode();
  const xbox = isXbox(cons);
  const card = isCapture(cons);
  const usual = defaultProfile(profiles);
  const own = hasOwnProfile(cons, profiles);
  const removal = card ? 'cards.remove.text' : cons.registered ? 'consoles.remove.textPaired' : 'consoles.remove.text';
  const remove = async () => {
    const ok = await confirmDialog({
      title: t('consoles.remove.title', { name: cons.name }),
      text: t(removal),
      confirmLabel: t('consoles.remove.confirm'),
      danger: true,
    });
    if (ok && (await removeConsole(cons.id)).ok) navigate(CONSOLES(), { replace: true });
  };
  // A console that is not yours keeps answering on the network: removed, it would be back a
  // second later; set aside, it is remembered.
  const setAside = async () => {
    const res = await updateConsole(cons.id, { hidden: true });
    if (!res.ok) return;
    pushToast({ level: 'info', message: t('consoles.hide.done', { name: cons.name }) });
    navigate(CONSOLES(), { replace: true });
  };
  const facts = [card && cons.model === cons.name ? t('cards.kind') : cons.model || cons.kind, cons.firmware ? t('consoles.firmware', { v: cons.firmware }) : null, cons.manual ? t('consoles.manual') : null, xbox ? t('consoles.viaXbox') : null, cons.registered && cons.internetPlay ? t('consoles.internetPlay') : null].filter(Boolean);
  return html`<${Sheet} id=${`c/${cons.id}`} title=${cons.name} back=${CONSOLES()} end=${html`<${Button} variant="primary" icon="play" onClick=${() => { setSession({ selectedConsoleId: cons.id }); navigate(href('home')); }}>${t('consoles.show')}<//>`}>
    <p class="sheet-note"><span class="cons-sub"><i class="dot" data-s=${cons.status} />${consoleState(cons)} · ${facts.join(' · ')}</span>
      ${cons.lastSession
        ? t('consoles.lastSession', {
            when: fmtWhen(cons.lastSession.startedAt), duration: fmtDuration(cons.lastSession.durationSec), profile: cons.lastSession.profileName,
            latency: cons.lastSession.avgLatencyMs > 0 ? t('consoles.lastSession.latency', { latency: fmtMs(cons.lastSession.avgLatencyMs) }) : '',
          })
        : card ? '' : cons.lastSeen ? t('consoles.lastSeen', { when: fmtAgo(cons.lastSeen) }) : t('consoles.neverSeen')}</p>
    ${xbox && cons.streamingOff ? html`<${Notice} tone="warn">${t('consoles.xbox.off')}<//>` : null}
    ${isPlayStation(cons) && cons.status === 'offline' ? html`<${Notice} title=${t('consoles.lost.title')}><${FindTips} /><//>` : null}
    ${card ? html`<p class="sheet-note">${t('cards.black')}</p>` : null}
    <div class="rows">
      <div class="r r--under"><div class="r-text"><span class="r-name" id="c-name">${t('consoles.rename.label')}</span></div><div class="r-ctl"><${TextField} value=${cons.name} maxLength=${40} labelledBy="c-name" validate=${(v) => (v.trim() ? '' : t('consoles.rename.empty'))} onCommit=${(name) => updateConsole(cons.id, { name: name.trim() })} /></div></div>
      ${card ? html`<${CardSettings} cons=${cons} />` : null}
      ${cons.registered && !card
        ? html`<div class="r r--under"><div class="r-text"><span class="r-name" id="c-profile">${t('consoles.profile')}</span><span class="r-help">${own ? profileOf(cons, profiles).summary : t('consoles.profile.usual', { name: usual ? usual.name : '' })}</span></div><div class="r-ctl"><${ProfilePick} value=${own ? cons.defaultProfileId : ''} none=${t('home.hero.profileDefault')} labelledBy="c-profile" onChange=${(id) => updateConsole(cons.id, { defaultProfileId: id || null })} /></div></div>`
        : null}
      ${cons.registered
        ? html`<${Line} name=${t('consoles.pinned')} help=${t('consoles.pinned.help')} label id="c-pin"><${Switch} id="c-pin" checked=${cons.pinned} label=${t('consoles.pinned')} onChange=${(on) => updateConsole(cons.id, { pinned: on })} /><//>`
        : null}
      ${!isPlayStation(cons) ? null : html`<div class="r r--under"><div class="r-text"><span class="r-name" id="c-host">${t('consoles.addDialog.label')}</span><span class="r-help">${t('consoles.address.help')}</span></div><div class="r-ctl">${hide ? html`<span class="mono">${mask(cons.host, true)}</span>` : html`<${TextField} value=${cons.host} mono placeholder="192.168.1.20" labelledBy="c-host" validate=${(v) => (isValidHost(v.trim()) ? '' : t('consoles.addDialog.invalid'))} onCommit=${(host) => updateConsole(cons.id, { host: host.trim() })} />`}</div></div>`}
      ${!isPlayStation(cons) ? null : html`<${Line} name=${cons.registered ? t('consoles.pairAgain') : t('action.pair')} help=${t(cons.registered ? 'consoles.pairAgain.help' : 'play.pairOnce')}><${ButtonLink} size="sm" icon="link" variant=${cons.registered ? 'soft' : 'solid'} href=${href('pair', cons.id)}>${cons.registered ? t('consoles.pairAgain') : t('action.pair')}<//><//>`}
      ${card ? null : html`<${Line} name=${t('consoles.hide.action')} help=${t('consoles.hide.help')}><${Button} size="sm" icon="eye-off" onClick=${setAside}>${t('consoles.hide.action')}<//><//>`}
      ${(cons.registered || cons.manual) && !xbox ? html`<${Line} name=${t(card ? 'cards.remove' : 'consoles.remove.action')} help=${t(removal)}><${Button} size="sm" variant="danger" icon="trash" onClick=${remove}>${t(card ? 'cards.remove' : 'consoles.remove.action')}<//><//>` : null}
    </div>
  <//>`;
}

// ------------------------------------------------------------------ a profile
function profileDefaults() {
  const values = {};
  for (const section of sectionsForScope('profile')) for (const g of section.groups) for (const item of g.items) values[item.key] = defaultOf(item.key);
  return values;
}

// What was changed in a profile and not saved, by its id: there again when it is opened again.
const drafts = new Map();

async function saveProfile(id, name, values) {
  const res = await run('profiles.save', { profile: { id: id === 'new' ? '' : id, name, values } });
  if (!res.ok) return null;
  drafts.delete(id);
  pushToast({ level: 'success', message: t('profiles.saved', { name }), duration: 3000 });
  return res.result || {};
}

async function duplicate(id) {
  const res = await run('profiles.duplicate', { id });
  if (res.ok && res.result && res.result.id) navigate(profileHref(res.result.id));
}

function ProfilePage({ id, focus }) {
  const [profiles, system, settings, consoles] = useApp((s) => [s.profiles, s.system, s.settings, s.consoles]);
  const isNew = id === 'new';
  const profile = isNew ? null : profiles.find((p) => p.id === id);
  const [saving, setSaving] = useState(false);
  const fresh = useRef(null);
  if (isNew && !fresh.current) fresh.current = { name: t('profiles.newName'), values: profileDefaults() };

  // The host is the truth: a draft belongs to the stored profile it was started from. When
  // that one really changes (save, reset, language) or only arrives now, the draft starts
  // again from it, in the same render: no frame shows an editor without its profile.
  const signature = profile ? JSON.stringify([profile.name, profile.values]) : '';
  const [draft, setDraft] = useState(() => drafts.get(id) || null);
  const base = isNew ? fresh.current : profile ? { name: profile.name, values: profile.values } : { name: '', values: {} };
  const current = (d) => (d && d.signature === signature ? d : { signature, name: base.name, values: { ...base.values } });
  const { name, values } = current(draft);

  // A built-in profile keeps its name (it follows the language of the application).
  const builtin = !isNew && !!profile && profile.builtin;
  const trimmed = builtin ? profile.name : name.trim();
  const changed = isNew ? !!draft : !!profile && ((!builtin && name !== profile.name) || JSON.stringify(values) !== JSON.stringify(profile.values));
  const dirty = isNew || changed;
  // Left without being saved: the changes wait, and that is said.
  const leaving = useLatest(changed ? { name: trimmed || base.name, values } : null);
  const settled = useRef(false);
  useEffect(() => {
    if (changed) drafts.set(id, current(draft));
    else drafts.delete(id);
  }, [draft, changed]);
  useEffect(() => () => {
    const left = settled.current ? null : leaving.current;
    if (left) pushToast({ level: 'warning', key: `draft-${id}`, message: t('profiles.left', { name: left.name }), action: { label: t('common.save'), run: () => saveProfile(id, left.name, left.values) } });
  }, []);

  if (!isNew && !profile) return html`<${Sheet} id="p/none" title=${t('profiles.missing.title')} back=${CONSOLES()}><${EmptyState} icon="profiles" title=${t('profiles.missing.title')} text=${t('profiles.missing.text')} /><//>`;

  const getValue = (key) => (key in values ? values[key] : settings[key]);
  const users = isNew ? [] : consoles.filter((c) => c.defaultProfileId === profile.id);
  const groups = sectionsForScope('profile').flatMap((section) => section.groups);

  const save = async () => {
    if (!trimmed) return;
    setSaving(true);
    const saved = await saveProfile(id, trimmed, values);
    setSaving(false);
    if (!saved || !isNew) return;
    settled.current = true;
    navigate(saved.id ? profileHref(saved.id) : CONSOLES(), { replace: true });
  };
  const reset = async () => {
    if (await confirmDialog({ title: t('profiles.reset.title', { name: profile.name }), text: t('profiles.reset.text'), confirmLabel: t('profiles.reset.confirm') })) run('profiles.reset', { id: profile.id });
  };
  const remove = async () => {
    const ok = await confirmDialog({
      title: t('profiles.delete.title', { name: profile.name }),
      text: users.length ? t('profiles.delete.textUsed', { consoles: users.map((c) => c.name).join(', ') }) : profile.default ? t('profiles.delete.textDefault') : t('profiles.delete.text'),
      confirmLabel: t('common.delete'),
      danger: true,
    });
    if (!ok || !(await run('profiles.delete', { id: profile.id })).ok) return;
    settled.current = true;
    drafts.delete(id);
    navigate(CONSOLES(), { replace: true });
  };

  const foot = dirty
    ? html`${isNew ? null : html`<span class="muted small grow" role="status">${t('profiles.unsaved')}</span><${Button} onClick=${() => setDraft(null)}>${t('profiles.revert')}<//>`}<${Button} variant="primary" icon="check" busy=${saving} disabled=${!trimmed} onClick=${save}>${t('common.save')}<//>`
    : null;
  return html`<${Sheet} id=${`p/${id}`} title=${isNew ? t('profiles.new') : profile.name} back=${CONSOLES()} foot=${foot} end=${isNew ? null : html`<${Button} size="sm" icon="copy" onClick=${() => duplicate(profile.id)}>${t('profiles.duplicate')}<//>${builtin ? (profile.modified ? html`<${Button} size="sm" icon="reset" onClick=${reset}>${t('profiles.reset.action')}<//>` : null) : html`<${Button} size="sm" variant="danger" icon="trash" onClick=${remove}>${t('common.delete')}<//>`}`}>
    <p class="sheet-note">${profileSummary(values)}${isNew ? null : html`<${Badges} profile=${profile} />`}${users.length ? ` ${tn('profiles.usedBy', users.length)}` : ''}</p>
    ${builtin
      ? null
      : html`<div class="rows"><div class="r r--under"><div class="r-text"><label class="r-name" for="profile-name">${t('profiles.name')}</label></div><div class="r-ctl"><div class="field"><input id="profile-name" class="input" type="text" maxlength="60" value=${name} aria-invalid=${trimmed ? null : 'true'} onInput=${(e) => setDraft((d) => ({ ...current(d), name: e.target.value }))} />${trimmed ? null : html`<p class="field-error" role="alert">${t('profiles.nameRequired')}</p>`}</div></div></div></div>`}
    ${groups.map((group) => {
      const items = group.items.filter((item) => item.key === focus || relevant(item, system, getValue));
      return items.length
        ? html`<div class="rows" key=${group.id}>${items.map((item) => html`<${SettingRow} key=${item.key} item=${item} value=${values[item.key] === undefined ? item.default : values[item.key]} onChange=${(v) => setDraft((d) => ({ ...current(d), values: { ...current(d).values, [item.key]: v } }))} system=${system} getValue=${getValue} found=${focus === item.key} />`)}</div>`
        : null;
    })}
  <//>`;
}

export function Consoles({ deep, focus }) {
  const [consoles, profiles] = useApp((s) => [s.consoles, s.profiles]);
  const editing = deep[0] === 'profile' && deep[1];
  const cons = !editing && deep[0] ? consoles.find((c) => c.id === deep[0]) : null;
  const usual = defaultProfile(profiles);
  // (a console that went away while its page was open; "default" stands for the usual profile)
  useEffect(() => {
    if (deep.length && !editing && !cons) navigate(CONSOLES(), { replace: true });
    else if (editing === 'default' && usual) navigate(profileHref(usual.id, focus ? { focus } : undefined), { replace: true });
  }, [deep.join('/'), !!cons, usual && usual.id]);
  if (editing && editing !== 'default') return html`<${ProfilePage} key=${editing} id=${editing} focus=${focus} />`;
  if (cons) return html`<${ConsolePage} key=${cons.id} cons=${cons} />`;
  return html`<${List} focus=${focus} />`;
}
