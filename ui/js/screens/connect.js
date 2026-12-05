// Full-window view while a session is being set up or torn down: wake (with countdown),
// connection, reconnection, the console's login passcode, and errors with their way out.
import { html, cx, useState, useEffect, useInterval } from '../lib/preact.js';
import { useApp, useSession } from '../store.js';
import { t, typo } from '../lib/i18n.js';
import { useTrack } from '../lib/stream-track.js';
import { run, retryStream, stopStream, runDiagnostic } from '../lib/actions.js';
import { isXbox } from '../lib/domain.js';
import { href, navigate } from '../lib/router.js';
import { TitleStrip } from '../components/chrome.js';
import { Button, Progress, Spinner } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Modal } from '../components/modal.js';
import { CodeInput } from '../components/form.js';
import { ConsoleAvatar } from '../components/console-avatar.js';

const STEPS = ['waking', 'connecting', 'streaming'];

function Steps({ phase, woke }) {
  const active = phase === 'waking' ? 0 : phase === 'streaming' ? 2 : 1;
  const list = woke ? STEPS : STEPS.slice(1);
  const offset = woke ? 0 : 1;
  return html`<ol class="connect-steps" aria-label=${t('connect.steps')}>
    ${list.map((id, i) => {
      const index = i + offset;
      const state = index < active ? 'done' : index === active ? 'current' : 'todo';
      return html`<li key=${id} data-state=${state} aria-current=${state === 'current' ? 'step' : null}>
        <span class="connect-step-dot">${state === 'done' ? html`<${Icon} name="check" size=${13} />` : null}</span>
        ${t(`connect.step.${id}`)}
      </li>`;
    })}
  </ol>`;
}

function PinDialog({ incorrect, stamp, onCancel }) {
  const [pin, setPin] = useState('');
  const [busy, setBusy] = useState(false);
  const [tries, setTries] = useState(0);
  // A refused code comes back as pinIncorrect in a fresh stream slice (`stamp`):
  // clear the boxes for the next try, also when it is refused twice in a row.
  useEffect(() => {
    if (incorrect) {
      setPin('');
      setBusy(false);
      setTries((n) => n + 1);
    }
  }, [incorrect, stamp]);
  const send = async (code) => {
    if (busy || code.length !== 4) return;
    setBusy(true);
    const res = await run('stream.sendPin', { pin: code });
    if (!res.ok) setBusy(false);
  };
  return html`<${Modal}
    title=${t('connect.pin.title')}
    subtitle=${t('connect.pin.text')}
    icon="lock"
    size="sm"
    dismissible=${false}
    footer=${html`<${Button} onClick=${onCancel}>${t('connect.cancel')}<//>
      <${Button} variant="primary" busy=${busy} disabled=${pin.length !== 4} onClick=${() => send(pin)}>${t('connect.pin.send')}<//>`}
  >
    <${CodeInput}
      length=${4}
      value=${pin}
      onChange=${setPin}
      onComplete=${send}
      label=${t('connect.pin.label')}
      invalid=${incorrect && !pin}
      disabled=${busy}
      focusToken=${tries}
      autoFocus
      large
    />
    ${incorrect && !busy ? html`<p class="field-error" role="alert">${t('connect.pin.incorrect')}</p>` : null}
    <p class="muted small pretty">${t('connect.pin.help')}</p>
  <//>`;
}

export function ConnectView() {
  const [stream, consoles, profiles, settings] = useApp((s) => [s.stream, s.consoles, s.profiles, s.settings]);
  const restarting = useSession((s) => s.restarting);
  const track = useTrack();
  const [woke, setWoke] = useState(false);
  const [, setTick] = useState(0);
  const phase = stream.phase;

  useEffect(() => {
    if (phase === 'waking') setWoke(true);
    if (phase === 'idle' && !restarting) setWoke(false);
  }, [phase]);
  useInterval(() => setTick((n) => n + 1), 500, phase === 'waking');

  const consoleId = stream.consoleId || (restarting && restarting.consoleId);
  const profileId = (restarting && restarting.profileId) || stream.profileId;
  const cons = consoles.find((c) => c.id === consoleId) || null;
  const profile = profiles.find((p) => p.id === profileId) || null;
  const name = cons ? cons.name : t('connect.theConsole');
  const cancel = () => stopStream(false);

  let body;
  if (phase === 'error') {
    const err = stream.error || { code: 'error', message: '', canRetry: false };
    body = html`<div class="connect-icon connect-icon--bad"><${Icon} name="alert" size=${28} /></div>
      <h1 class="connect-title display">${t('connect.error.title')}</h1>
      <p class="connect-text pretty" role="alert">${err.message ? typo(err.message) : t('connect.error.fallback')}</p>
      <p class="mono subtle selectable">${t('connect.error.code', { code: err.code })}</p>
      <div class="connect-actions">
        ${err.canRetry && cons
          ? html`<${Button} variant="primary" size="lg" icon="refresh" autofocus onClick=${() => retryStream(cons.id)}>${t('common.retry')}<//>`
          : null}
        ${isXbox(cons)
          ? null
          : html`<${Button}
              size="lg"
              icon="activity"
              onClick=${async () => {
                await stopStream(false);
                navigate(href('network'));
                runDiagnostic(cons ? { consoleId: cons.id } : {});
              }}
            >${t('network.runDiag')}<//>`}
        <${Button} size="lg" variant="ghost" onClick=${cancel}>${t('connect.backHome')}<//>
      </div>`;
  } else if (phase === 'ending' && !restarting) {
    body = html`<${Spinner} large />
      <h1 class="connect-title display">${t('connect.ending.title')}</h1>
      <p class="connect-text">${t('connect.ending.text', { name })}</p>`;
  } else {
    let title = t('connect.connecting.title');
    let text = profile ? t('connect.connecting.text', { profile: profile.name }) : '';
    let progress = null;
    let extra = null;
    if (restarting && phase !== 'pin') {
      // A profile switch: the old session ends, the new one starts.
      title = t('connect.restarting.title');
      text = profile ? t('connect.restarting.text', { profile: profile.name }) : '';
    } else if (phase === 'waking') {
      const max = Number(settings['net.wakeTimeoutSec']) || 30;
      const elapsed = (Date.now() - track.since) / 1000;
      const left = Math.max(0, Math.ceil(max - elapsed));
      title = t('connect.waking.title');
      text = t('connect.waking.text');
      progress = Math.min(1, elapsed / max);
      extra = html`<p class="muted small tnum" role="timer">${t('connect.waking.left', { n: left })}</p>`;
    } else if (phase === 'reconnecting') {
      const attempt = stream.reconnect ? stream.reconnect.attempt : track.attempts;
      const max = stream.reconnect ? stream.reconnect.max : Number(settings['net.reconnectAttempts']) || 0;
      title = t('connect.reconnecting.title');
      text = attempt > 0 && max > 0 ? t('connect.reconnecting.attempt', { n: attempt, max }) : t('connect.reconnecting.text');
    } else if (phase === 'pin') {
      title = t('connect.pin.waiting');
      text = t('connect.pin.text');
    }
    body = html`${cons ? html`<${ConsoleAvatar} console=${cons} large />` : null}
      <p class="connect-name">${name}${stream.via === 'internet' ? ` · ${t('hud.via.internet')}` : ''}</p>
      <h1 class="connect-title display" role="status">${title}</h1>
      <p class="connect-text pretty">${text}</p>
      <div class="connect-progress"><${Progress} value=${progress} label=${title} /></div>
      ${extra}
      <${Steps} phase=${phase} woke=${woke} />
      <div class="connect-actions">
        <${Button} size="lg" autofocus onClick=${cancel}>${t('connect.cancel')}<//>
      </div>`;
  }

  return html`<div class="connect">
    <div class="ground" />
    <${TitleStrip} />
    <main class="connect-main">
      <section class=${cx('tile', 'connect-card', phase === 'error' && 'connect-card--error')} aria-live="polite">${body}</section>
    </main>
    ${phase === 'pin' ? html`<${PinDialog} incorrect=${stream.pinIncorrect} stamp=${stream} onCancel=${cancel} />` : null}
  </div>`;
}
