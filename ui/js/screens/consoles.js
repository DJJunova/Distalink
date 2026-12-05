// Consoles: every console known to the host, with pairing, wake, rename, pin, default
// profile, look (colour and icon) and removal.
import { html, cx, useState } from '../lib/preact.js';
import { useApp, useSession, useStreamerMode } from '../store.js';
import { t, tn, typo } from '../lib/i18n.js';
import { fmtAgo, fmtDateTime, fmtDuration } from '../lib/format.js';
import { STATUS_TONE, statusLabel, primaryAction, mask, isXbox } from '../lib/domain.js';
import { xboxLogin } from '../components/xbox.js';
import { href, navigate } from '../lib/router.js';
import { run, scanConsoles, startStream, wakeConsole, updateConsole, removeConsole } from '../lib/actions.js';
import { confirmDialog } from '../lib/dialogs.js';
import { pushToast } from '../lib/toasts.js';
import { CONSOLE_COLORS, CONSOLE_GLYPHS, setConsoleStyle } from '../lib/appearance.js';
import { PageHeader, Button, Chip, IconButton, EmptyState, Notice } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Menu } from '../components/popover.js';
import { Modal } from '../components/modal.js';
import { Swatches, ColorField } from '../components/form.js';
import { ConsoleAvatar, useConsoleStyle } from '../components/console-avatar.js';
import { ProfilePicker } from './home-tiles.js';

const IPV4 = /^(25[0-5]|2[0-4]\d|1?\d?\d)(\.(25[0-5]|2[0-4]\d|1?\d?\d)){3}$/;
const HOSTNAME = /^(?=.{1,253}$)[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?(\.[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?)*$/i;
export const isValidHost = (value) => IPV4.test(value) || HOSTNAME.test(value);

// ------------------------------------------------------------------ dialogs
export function AddConsoleDialog({ onClose, onAdded }) {
  const xbox = useApp((s) => s.xbox);
  const [host, setHost] = useState('');
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const submit = async (e) => {
    e.preventDefault();
    const value = host.trim();
    if (!isValidHost(value)) {
      setError(t('consoles.addDialog.invalid'));
      return;
    }
    setBusy(true);
    setError('');
    const res = await run('consoles.addManual', { host: value }, { silent: true });
    setBusy(false);
    if (res.ok) {
      pushToast({ level: 'success', message: t('consoles.addDialog.added', { host: value }) });
      if (onAdded) onAdded(value);
      onClose();
      return;
    }
    const code = res.error.code;
    if (code === 'not_implemented') setError(t('common.soonNotice'));
    else if (code === 'unreachable') setError(t('consoles.addDialog.unreachable', { host: value }));
    else if (code === 'already_exists') setError(t('consoles.addDialog.exists'));
    else if (code === 'invalid_host' || code === 'invalid') setError(t('consoles.addDialog.invalid'));
    else setError(res.error.message ? typo(res.error.message) : t('error.generic'));
  };
  return html`<${Modal} title=${t('consoles.addDialog.title')} icon="plus" onClose=${onClose} dismissible=${!busy}>
    <form class="stack stack--loose" onSubmit=${submit} novalidate>
      <p class="muted pretty">${t('consoles.addDialog.text')}</p>
      <div class="row row--wrap row--tight">
        <span class="muted small pretty grow">${t('consoles.addDialog.xbox')}</span>
        ${xbox.signedIn
          ? null
          : html`<${Button} icon="globe" disabled=${busy} onClick=${() => { onClose(); xboxLogin(); }}>${t('xbox.login')}<//>`}
      </div>
      <div class="field">
        <label for="add-host">${t('consoles.addDialog.label')}</label>
        <input
          id="add-host"
          class="input mono"
          type="text"
          inputmode="url"
          placeholder="192.168.1.20"
          autocomplete="off"
          spellcheck=${false}
          autofocus
          value=${host}
          aria-invalid=${error ? 'true' : null}
          aria-describedby="add-host-help"
          onInput=${(e) => {
            setHost(e.target.value);
            if (error) setError('');
          }}
        />
        ${error ? html`<p class="field-error" role="alert">${error}</p>` : null}
        <p class="field-help" id="add-host-help">${t('consoles.addDialog.help')}</p>
      </div>
      <div class="modal-foot" style="padding:0">
        <${Button} onClick=${onClose} disabled=${busy}>${t('common.cancel')}<//>
        <${Button} variant="primary" type="submit" busy=${busy}>${busy ? t('consoles.addDialog.searching') : t('common.add')}<//>
      </div>
    </form>
  <//>`;
}

function TextDialog({ title, label, initial, placeholder, maxLength, mono, validate, onSubmit, onClose, confirmLabel }) {
  const [value, setValue] = useState(initial || '');
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const submit = async (e) => {
    e.preventDefault();
    const text = value.trim();
    const problem = validate ? validate(text) : '';
    if (problem) {
      setError(problem);
      return;
    }
    setBusy(true);
    const ok = await onSubmit(text);
    setBusy(false);
    if (ok) onClose();
  };
  return html`<${Modal} title=${title} size="sm" onClose=${onClose} dismissible=${!busy}>
    <form class="stack stack--loose" onSubmit=${submit} novalidate>
      <div class="field">
        <label for="text-dialog-input">${label}</label>
        <input
          id="text-dialog-input"
          class=${cx('input', mono && 'mono')}
          type="text"
          maxlength=${maxLength || null}
          placeholder=${placeholder || null}
          autocomplete="off"
          spellcheck=${false}
          autofocus
          value=${value}
          aria-invalid=${error ? 'true' : null}
          onInput=${(e) => {
            setValue(e.target.value);
            if (error) setError('');
          }}
          onFocus=${(e) => e.target.select()}
        />
        ${error ? html`<p class="field-error" role="alert">${error}</p>` : null}
      </div>
      <div class="modal-foot" style="padding:0">
        <${Button} onClick=${onClose} disabled=${busy}>${t('common.cancel')}<//>
        <${Button} variant="primary" type="submit" busy=${busy}>${confirmLabel || t('common.save')}<//>
      </div>
    </form>
  <//>`;
}

export function CustomizeDialog({ console: cons, onClose }) {
  const style = useConsoleStyle(cons.id);
  const set = (patch) => setConsoleStyle(cons.id, patch);
  return html`<${Modal} title=${t('consoles.customize.title', { name: cons.name })} onClose=${onClose}
    footer=${html`<${Button} variant="primary" onClick=${onClose}>${t('common.done')}<//>`}>
    <div class="row">
      <${ConsoleAvatar} console=${cons} large />
      <p class="muted pretty">${t('consoles.customize.text')}</p>
    </div>
    <div class="field">
      <span class="field-label" id="cz-color">${t('consoles.customize.color')}</span>
      <${Swatches}
        label=${t('consoles.customize.color')}
        colors=${CONSOLE_COLORS}
        value=${style.color}
        onChange=${(c) => set({ color: c })}
        labelFor=${(c) => c || t('consoles.customize.noColor')}
      />
      <${ColorField}
        label=${t('consoles.customize.customColor')}
        value=${style.color || '#4B3FE4'}
        onInput=${(c) => set({ color: c })}
        onCommit=${(c) => set({ color: c })}
      />
    </div>
    <div class="field">
      <span class="field-label">${t('consoles.customize.glyph')}</span>
      <div class="swatches" role="radiogroup" aria-label=${t('consoles.customize.glyph')}>
        ${CONSOLE_GLYPHS.map(
          (g) => html`<button
            key=${g}
            type="button"
            class="btn btn--icon"
            role="radio"
            aria-checked=${style.glyph === g ? 'true' : 'false'}
            aria-pressed=${style.glyph === g ? 'true' : 'false'}
            aria-label=${t(`consoles.glyph.${g}`)}
            title=${t(`consoles.glyph.${g}`)}
            onClick=${() => set({ glyph: g })}
          >${g === 'letter' ? html`<span class="strong">Aa</span>` : html`<${Icon} name=${g} size=${18} />`}</button>`,
        )}
      </div>
    </div>
    ${style.glyph === 'letter'
      ? html`<div class="field">
          <label for="cz-letter">${t('consoles.customize.letter')}</label>
          <input
            id="cz-letter"
            class="input"
            style="width:9rem"
            type="text"
            maxlength="2"
            value=${style.letter}
            placeholder=${t('consoles.customize.letterAuto')}
            onInput=${(e) => set({ letter: e.target.value })}
          />
          <p class="field-help">${t('consoles.customize.letterHelp')}</p>
        </div>`
      : null}
  <//>`;
}

// ------------------------------------------------------------------ one console
function ConsoleRow({ cons, onDialog }) {
  const scanning = useSession((s) => s.scanning);
  const hide = useStreamerMode();
  const [busy, setBusy] = useState(false);
  const action = primaryAction(cons);

  const onPrimary = async () => {
    if (action.kind === 'pair') navigate(href('pair', cons.id));
    else if (action.kind === 'retry') scanConsoles();
    else {
      setBusy(true);
      // ("wake and play" wakes the console even when automatic waking is off)
      await startStream(cons.id, action.kind === 'wake' ? { wake: true } : undefined);
      setBusy(false);
    }
  };

  const remove = async () => {
    const ok = await confirmDialog({
      title: t('consoles.remove.title', { name: cons.name }),
      text: cons.registered ? t('consoles.remove.textPaired') : t('consoles.remove.text'),
      confirmLabel: t('consoles.remove.confirm'),
      danger: true,
    });
    if (ok) removeConsole(cons.id);
  };

  const xbox = isXbox(cons);
  const menu = [
    { label: t('common.rename'), icon: 'edit', onSelect: () => onDialog({ kind: 'rename', cons }) },
    { label: t('consoles.customize.action'), icon: 'palette', onSelect: () => onDialog({ kind: 'customize', cons }) },
    xbox ? null : { label: t('consoles.changeAddress'), icon: 'link', onSelect: () => onDialog({ kind: 'address', cons }) },
    cons.registered && !xbox ? { separator: true } : null,
    cons.registered && !xbox ? { label: t('consoles.pairAgain'), icon: 'refresh', onSelect: () => navigate(href('pair', cons.id)) } : null,
    { separator: true },
    // A console that is not yours keeps answering on the network: removing it would
    // only last a second, hiding it is remembered.
    {
      label: t('consoles.hide.action'),
      icon: 'eye-off',
      onSelect: async () => {
        const res = await updateConsole(cons.id, { hidden: true });
        if (res.ok) pushToast({ level: 'info', message: t('consoles.hide.done', { name: cons.name }) });
      },
    },
    (cons.registered || cons.manual) && !xbox ? { label: t('consoles.remove.action'), icon: 'trash', danger: true, onSelect: remove } : null,
  ];

  const facts = [];
  if (xbox) facts.push(html`<span key="x">${t('consoles.viaXbox')}</span>`);
  else facts.push(cons.host ? html`<span class=${cx('mono', !hide && 'selectable')} key="h">${mask(cons.host, hide)}</span>` : html`<span key="h">${t('consoles.noAddress')}</span>`);
  if (xbox && cons.streamingOff) facts.push(html`<span key="o">${t('consoles.xboxStreamingOff')}</span>`);
  if (cons.manual) facts.push(html`<span key="m">${t('consoles.manual')}</span>`);
  if (cons.firmware) facts.push(html`<span key="f">${t('consoles.firmware', { v: cons.firmware })}</span>`);
  if (cons.internetPlay) facts.push(html`<span key="i">${t('consoles.internetPlay')}</span>`);

  return html`<article class="tile console-row" aria-label=${cons.name}>
    <div class="console-main">
      <${ConsoleAvatar} console=${cons} large />
      <div class="grow">
        <div class="row row--wrap row--tight">
          <h2 class="console-name display">${cons.name}</h2>
          <${Chip} small tone=${STATUS_TONE[cons.status]} hollow=${cons.status === 'offline' || cons.status === 'unknown'}>${statusLabel(cons.status)}<//>
          ${cons.registered ? null : html`<${Chip} small dot=${false}>${t('consoles.notPaired')}<//>`}
        </div>
        <p class="muted console-facts">${cons.model}${facts.map((f) => html` · ${f}`)}</p>
        <p class="muted small">
          ${cons.runningApp && cons.runningApp.name ? `${t('home.hero.running', { name: cons.runningApp.name })} · ` : ''}
          ${cons.lastSession
            ? t('consoles.lastSession', { when: fmtDateTime(cons.lastSession.startedAt), duration: fmtDuration(cons.lastSession.durationSec), profile: cons.lastSession.profileName })
            : cons.lastSeen
              ? t('consoles.lastSeen', { when: fmtAgo(cons.lastSeen) })
              : t('consoles.neverSeen')}
        </p>
      </div>
    </div>
    <div class="console-actions">
      ${cons.registered ? html`<${ProfilePicker} console=${cons} small place="bottom-end" />` : null}
      ${action.kind === 'wake' ? html`<${Button} variant="outline" onClick=${() => wakeConsole(cons.id)}>${t('action.wakeOnly')}<//>` : null}
      <${Button} variant=${action.kind === 'retry' ? 'soft' : 'primary'} icon=${action.icon} busy=${busy || (action.kind === 'retry' && scanning)} onClick=${onPrimary}>${action.label}<//>
      ${cons.registered
        ? html`<${IconButton}
            icon="pin"
            variant=${cons.pinned ? 'solid' : 'ghost'}
            aria-pressed=${cons.pinned ? 'true' : 'false'}
            label=${cons.pinned ? t('consoles.unpin') : t('consoles.pin')}
            onClick=${() => updateConsole(cons.id, { pinned: !cons.pinned })}
          />`
        : null}
      <${Menu} items=${menu} label=${t('common.moreActions')} trigger=${html`<${Icon} name="more" size=${20} />`} />
    </div>
  </article>`;
}

// ------------------------------------------------------------------ screen
/** The consoles set aside with "hide", and the way back. */
function HiddenConsoles({ list }) {
  return html`<section class="tile set-group" aria-label=${t('consoles.hidden.title')}>
    <h2 class="label set-group-title">${t('consoles.hidden.title')}</h2>
    <p class="muted pretty">${t('consoles.hidden.text')}</p>
    <div class="set-list">
      ${list.map(
        (c) => html`<div class="set-row" key=${c.id}>
          <div class="set-text">
            <span class="set-label">${c.name}</span>
            <span class="set-help">${c.model}${c.registered ? ` · ${t('consoles.hidden.paired')}` : ''}</span>
          </div>
          <div class="set-ctl">
            <${Button} icon="eye" onClick=${() => updateConsole(c.id, { hidden: false })}>${t('consoles.hidden.show')}<//>
          </div>
        </div>`,
      )}
    </div>
  </section>`;
}

/** Xbox consoles come from the Microsoft account: the way in when it is not signed in yet. */
function XboxAccountTile() {
  const [xbox, consoles] = useApp((s) => [s.xbox, s.consoles]);
  const count = consoles.filter(isXbox).length;
  if (xbox.signedIn && count > 0) return null;
  return html`<section class="tile xbox-tile" aria-label=${t('consoles.xbox.title')}>
    <div class="row row--wrap">
      <span class="pad-card-icon"><${Icon} name="gamepad" size=${24} /></span>
      <div class="grow">
        <h2 class="label">${t('consoles.xbox.title')}</h2>
        <p class="muted pretty">${xbox.signedIn ? t('consoles.xbox.none') : t('consoles.xbox.text')}</p>
      </div>
      ${xbox.signedIn
        ? html`<${Button} icon="refresh" onClick=${() => run('xbox.refresh')}>${t('consoles.xbox.refresh')}<//>`
        : html`<${Button} variant="primary" icon="globe" onClick=${xboxLogin}>${t('xbox.login')}<//>`}
    </div>
  </section>`;
}

export function Consoles({ route }) {
  const [consoles, hidden] = useApp((s) => [s.consoles, s.hiddenConsoles]);
  const scanning = useSession((s) => s.scanning);
  const [dialog, setDialog] = useState(null);
  const adding = route.query.add === '1';
  const paired = consoles.filter((c) => c.registered).length;
  const others = consoles.length - paired;
  const subtitle = consoles.length
    ? [paired ? tn('consoles.count.paired', paired) : null, others ? tn('consoles.count.found', others) : null].filter(Boolean).join(', ')
    : t('consoles.count.none');
  const closeDialog = () => setDialog(null);

  return html`<div class="page page--narrow">
    <${PageHeader} title=${t('nav.consoles')} subtitle=${subtitle}>
      <${Button} icon="refresh" busy=${scanning} onClick=${scanConsoles}>${scanning ? t('conn.scanning') : t('consoles.scan')}<//>
      <${Button} variant="primary" icon="plus" onClick=${() => navigate(href('consoles', { add: '1' }))}>${t('consoles.add')}<//>
    <//>

    ${consoles.length
      ? html`<div class="stack" style=${'gap:var(--gap)'}>${consoles.map((c) => html`<${ConsoleRow} key=${c.id} cons=${c} onDialog=${setDialog} />`)}</div>`
      : html`<div class="tile">
          <${EmptyState} icon="console" title=${scanning ? t('consoles.empty.scanning') : t('consoles.empty.title')} text=${t('consoles.empty.text')} />
        </div>`}

    <${XboxAccountTile} />

    ${hidden && hidden.length ? html`<${HiddenConsoles} list=${hidden} />` : null}

    ${consoles.length && consoles.every(isXbox)
      ? null
      : html`<${Notice} icon="info" title=${t('consoles.tips.title')}>
          <ul class="bullets" style="padding-left:1.8rem">
            <li>${t('consoles.tips.enable')}</li>
            <li>${t('consoles.tips.rest')}</li>
            <li>${t('consoles.tips.network')}</li>
          </ul>
        <//>`}

    ${adding ? html`<${AddConsoleDialog} onClose=${() => navigate(href('consoles'), { replace: true })} />` : null}
    ${dialog && dialog.kind === 'rename'
      ? html`<${TextDialog}
          title=${t('consoles.rename.title')}
          label=${t('consoles.rename.label')}
          initial=${dialog.cons.name}
          maxLength=${40}
          validate=${(v) => (v ? '' : t('consoles.rename.empty'))}
          onSubmit=${async (name) => (await updateConsole(dialog.cons.id, { name })).ok}
          onClose=${closeDialog}
        />`
      : null}
    ${dialog && dialog.kind === 'address'
      ? html`<${TextDialog}
          title=${t('consoles.address.title', { name: dialog.cons.name })}
          label=${t('consoles.addDialog.label')}
          initial=${dialog.cons.host}
          placeholder="192.168.1.20"
          mono
          validate=${(v) => (isValidHost(v) ? '' : t('consoles.addDialog.invalid'))}
          onSubmit=${async (host) => (await updateConsole(dialog.cons.id, { host })).ok}
          onClose=${closeDialog}
        />`
      : null}
    ${dialog && dialog.kind === 'customize'
      ? html`<${CustomizeDialog} console=${consoles.find((c) => c.id === dialog.cons.id) || dialog.cons} onClose=${closeDialog} />`
      : null}
  </div>`;
}
