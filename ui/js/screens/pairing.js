// Pairing wizard: PSN identity -> 8 digit code shown by the console -> key exchange.
// Driven by `consoles.register` and the "regist.state" events; can be cancelled at any time.
import { html, cx, useState, useEffect, useRef } from '../lib/preact.js';
import { on } from '../bridge.js';
import { useApp, useStreamerMode } from '../store.js';
import { t, typo, has } from '../lib/i18n.js';
import { run, startStream } from '../lib/actions.js';
import { href, navigate } from '../lib/router.js';
import { PageHeader, Button, ButtonLink, Notice, Spinner, EmptyState } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { CodeInput } from '../components/form.js';
import { ConsoleAvatar } from '../components/console-avatar.js';
import { psnLogin } from '../components/status.js';
import { mask } from '../lib/domain.js';

const STEP_IDS = ['account', 'code', 'link'];

function Stepper({ current, skipAccount }) {
  const steps = skipAccount ? STEP_IDS.slice(1) : STEP_IDS;
  const index = current === 'done' ? steps.length : steps.indexOf(current);
  return html`<ol class="stepper" aria-label=${t('pair.steps')}>
    ${steps.map(
      (id, i) => html`<li key=${id} data-state=${i < index ? 'done' : i === index ? 'current' : 'todo'} aria-current=${i === index ? 'step' : null}>
        <span class="stepper-num">${i < index ? html`<${Icon} name="check" size=${14} />` : i + 1}</span>
        <span>${t(`pair.step.${id}`)}</span>
      </li>`,
    )}
  </ol>`;
}

function AccountStep({ psn }) {
  const [busy, setBusy] = useState(false);
  const [manual, setManual] = useState(false);
  const [accountId, setAccountId] = useState('');
  const [error, setError] = useState('');
  const [saving, setSaving] = useState(false);

  const login = async () => {
    setBusy(true);
    await psnLogin();
    setBusy(false);
  };
  const saveId = async (e) => {
    e.preventDefault();
    const value = accountId.trim();
    if (!/^[A-Za-z0-9+/]{11}=$/.test(value)) {
      setError(t('pair.account.invalid'));
      return;
    }
    setSaving(true);
    const res = await run('psn.setAccountId', { accountId: value }, { silent: true });
    setSaving(false);
    if (!res.ok) setError(res.error.code === 'not_implemented' ? t('common.soonNotice') : t('pair.account.invalid'));
  };

  return html`<div class="stack stack--loose">
    <div>
      <h2 class="wizard-title display">${t('pair.account.title')}</h2>
      <p class="muted pretty">${t('pair.account.text')}</p>
    </div>
    <div class="row row--wrap">
      <${Button} variant="primary" size="lg" icon="globe" busy=${busy} onClick=${login}>${t('psn.login')}<//>
      ${psn.hasAccountId ? null : html`<${Button} variant="ghost" size="lg" aria-expanded=${manual ? 'true' : 'false'} onClick=${() => setManual(!manual)}>${t('pair.account.manualToggle')}<//>`}
    </div>
    ${busy ? html`<${Notice} icon="external">${t('pair.account.window')}<//>` : null}
    ${manual
      ? html`<form class="stack" onSubmit=${saveId} novalidate>
          <div class="field">
            <label for="pair-account">${t('pair.account.manualLabel')}</label>
            <input
              id="pair-account"
              class="input mono"
              type="text"
              style="max-width:32rem"
              placeholder="AbCdEfGhIjk="
              maxlength="16"
              autocomplete="off"
              spellcheck=${false}
              value=${accountId}
              aria-invalid=${error ? 'true' : null}
              aria-describedby="pair-account-help"
              onInput=${(e) => {
                setAccountId(e.target.value);
                if (error) setError('');
              }}
            />
            ${error ? html`<p class="field-error" role="alert">${error}</p>` : null}
            <p class="field-help" id="pair-account-help">${t('pair.account.manualHelp')}</p>
          </div>
          <div><${Button} type="submit" variant="solid" busy=${saving}>${t('pair.account.manualSave')}<//></div>
        </form>`
      : null}
  </div>`;
}

function CodeStep({ cons, code, setCode, consolePin, setConsolePin, onSubmit, note }) {
  const [more, setMore] = useState(!!consolePin);
  const ps4 = cons.kind === 'PS4';
  const off = cons.status === 'standby' || cons.status === 'offline';
  const ready = code.length === 8 && (!consolePin || consolePin.length === 4);
  return html`<form
    class="stack stack--loose"
    novalidate
    onSubmit=${(e) => {
      e.preventDefault();
      if (ready) onSubmit();
    }}
  >
    <div>
      <h2 class="wizard-title display">${t('pair.code.title')}</h2>
      <p class="muted pretty">${t('pair.code.text', { name: cons.name })}</p>
    </div>
    ${off ? html`<${Notice} tone="warn" title=${t('pair.code.offTitle')}>${t('pair.code.offText')}<//>` : null}
    <ol class="wizard-steps">
      <li>${t(ps4 ? 'pair.code.ps4.step1' : 'pair.code.step1')}</li>
      <li>${t(ps4 ? 'pair.code.ps4.step2' : 'pair.code.step2')}</li>
      <li>${t('pair.code.step3')}</li>
    </ol>
    <div class="field">
      <span class="field-label">${t('pair.code.label')}</span>
      <${CodeInput} length=${8} group=${4} value=${code} onChange=${setCode} label=${t('pair.code.label')} autoFocus large />
      <p class="field-help">${t('pair.code.help')}</p>
      ${note ? html`<p class="field-error" role="status">${note}</p>` : null}
    </div>
    ${more
      ? html`<div class="field">
          <span class="field-label">${t('pair.code.consolePin')}</span>
          <${CodeInput} length=${4} value=${consolePin} onChange=${setConsolePin} label=${t('pair.code.consolePin')} />
          <p class="field-help">${t('pair.code.consolePinHelp')}</p>
        </div>`
      : html`<div><button type="button" class="link small" onClick=${() => setMore(true)}>${t('pair.code.consolePinToggle')}</button></div>`}
    <div class="row row--wrap">
      <${Button} variant="primary" size="lg" type="submit" icon="link" disabled=${!ready}>${t('action.pair')}<//>
    </div>
  </form>`;
}

/**
 * The wizard itself, reusable (also embedded in the first-run flow).
 * onDone(consoleId) after success, onCancel() when the user leaves.
 */
export function PairingFlow({ consoleId, onDone, onCancel, doneLabel }) {
  const [consoles, psn] = useApp((s) => [s.consoles, s.psn]);
  const hide = useStreamerMode();
  // A console added by its address is known by that address until it answers or is paired:
  // it then takes its real identifier. The wizard follows it rather than losing it.
  const followed = useRef(null);
  if (!followed.current || followed.current.asked !== consoleId) {
    const text = String(consoleId || '');
    followed.current = { asked: consoleId, id: consoleId, host: text.startsWith('manual-') ? text.slice(7) : '' };
  }
  let cons = consoles.find((c) => c.id === followed.current.id) || null;
  if (!cons && followed.current.host) cons = consoles.find((c) => c.host === followed.current.host) || null;
  if (cons) {
    followed.current.id = cons.id;
    if (cons.host) followed.current.host = cons.host;
  }
  const [phase, setPhase] = useState('form');          // form | running | success | failed
  const [code, setCode] = useState('');
  const [consolePin, setConsolePin] = useState('');
  const [message, setMessage] = useState('');
  const [note, setNote] = useState('');
  const startedWithAccount = useRef(psn.hasAccountId);
  const phaseRef = useRef(phase);
  phaseRef.current = phase;

  useEffect(
    () =>
      on('regist.state', (data) => {
        if (!data) return;
        if (data.state === 'running') {
          setPhase('running');
          setMessage(data.message ? typo(data.message) : '');
        } else if (data.state === 'success') {
          // (the identifier the console has from now on)
          if (data.consoleId && followed.current) followed.current.id = data.consoleId;
          setPhase('success');
        } else if (data.state === 'failed') {
          setPhase('failed');
          // The host message already says what to do; ours is only the fallback.
          setMessage(data.message ? typo(data.message) : `${t('pair.failed.generic')} ${t('pair.failed.next')}`);
        } else if (data.state === 'canceled') {
          setPhase('form');
          setNote(t('pair.canceled'));
        }
      }),
    [],
  );

  // Leaving the wizard while the exchange runs cancels it.
  useEffect(
    () => () => {
      if (phaseRef.current === 'running') run('consoles.registerCancel', undefined, { silent: true });
    },
    [],
  );

  if (!cons) {
    return html`<div class="tile"><${EmptyState} icon="console" title=${t('pair.missing.title')} text=${t('pair.missing.text')}>
      <${Button} variant="primary" onClick=${onCancel}>${t('nav.consoles')}<//>
    <//></div>`;
  }

  const submit = async () => {
    setNote('');
    setMessage('');
    setPhase('running');
    const args = { id: cons.id, pin: code };
    if (consolePin) args.consolePin = consolePin;
    const res = await run('consoles.register', args, { silent: true });
    if (!res.ok) {
      const key = `error.${res.error.code}`;
      setPhase('failed');
      // The host's own sentence says what is wrong; ours is only the fallback.
      setMessage(
        res.error.code === 'not_implemented' ? t('common.soonNotice')
          : has(key) ? t(key)
          : res.error.message ? typo(res.error.message)
          : `${t('pair.failed.generic')} ${t('pair.failed.next')}`,
      );
    }
  };

  const step = !psn.hasAccountId ? 'account' : phase === 'form' ? 'code' : phase === 'success' ? 'done' : 'link';

  let body;
  if (step === 'account') {
    body = html`<${AccountStep} psn=${psn} />`;
  } else if (phase === 'form') {
    body = html`<${CodeStep} cons=${cons} code=${code} setCode=${setCode} consolePin=${consolePin} setConsolePin=${setConsolePin} onSubmit=${submit} note=${note} />`;
  } else if (phase === 'running') {
    body = html`<div class="wizard-state" role="status">
      <${Spinner} large />
      <h2 class="wizard-title display">${t('pair.running.title')}</h2>
      <p class="muted pretty">${message || t('pair.running.text')}</p>
      <${Button} onClick=${() => run('consoles.registerCancel')}>${t('common.cancel')}<//>
    </div>`;
  } else if (phase === 'success') {
    body = html`<div class="wizard-state" role="status">
      <span class="wizard-icon wizard-icon--ok"><${Icon} name="check" size=${30} /></span>
      <h2 class="wizard-title display">${t('pair.success.title', { name: cons.name })}</h2>
      <p class="muted pretty">${t('pair.success.text')}</p>
      <div class="row row--wrap" style="justify-content:center">
        <${Button} variant="primary" size="lg" icon="play" onClick=${() => { startStream(cons.id, cons.status === 'standby' ? { wake: true } : undefined); onDone(cons.id); }}>
          ${cons.status === 'standby' ? t('action.wakeAndPlay') : t('action.connect')}
        <//>
        <${Button} size="lg" onClick=${() => onDone(cons.id)}>${doneLabel || t('common.done')}<//>
      </div>
    </div>`;
  } else {
    body = html`<div class="wizard-state">
      <span class="wizard-icon wizard-icon--bad"><${Icon} name="close" size=${30} /></span>
      <h2 class="wizard-title display">${t('pair.failed.title')}</h2>
      <p class="pretty" role="alert">${message}</p>
      <div class="row row--wrap" style="justify-content:center">
        <${Button}
          variant="primary"
          size="lg"
          icon="refresh"
          onClick=${() => {
            setCode('');
            setPhase('form');
          }}
        >${t('pair.failed.retry')}<//>
        <${Button} size="lg" onClick=${onCancel}>${t('common.cancel')}<//>
      </div>
    </div>`;
  }

  return html`<div class="wizard">
    <div class="wizard-head">
      <${ConsoleAvatar} console=${cons} large />
      <div class="grow">
        <p class="strong">${cons.name}</p>
        <p class="muted small">${cons.model}${cons.host ? ` · ${mask(cons.host, hide)}` : ''}</p>
      </div>
      <${Stepper} current=${step} skipAccount=${startedWithAccount.current} />
    </div>
    <section class=${cx('tile', 'wizard-body')}>${body}</section>
  </div>`;
}

export function Pairing({ route }) {
  const back = () => navigate(href('consoles'));
  return html`<div class="page page--form">
    <${PageHeader} title=${t('pair.title')} subtitle=${t('pair.subtitle')} back=${href('consoles')}>
      <${ButtonLink} variant="ghost" href=${href('consoles')}>${t('pair.leave')}<//>
    <//>
    <${PairingFlow} consoleId=${route.parts[1]} onDone=${back} onCancel=${back} />
  </div>`;
}
