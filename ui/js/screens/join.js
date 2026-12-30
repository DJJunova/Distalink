// On the way to the game, and out of it: the console woken, the session opened, the code the
// console may ask for, and what went wrong with its way out. A few words over the last picture.
import { html, useState, useEffect, useInterval } from '../lib/preact.js';
import { useApp, useSession } from '../store.js';
import { t, typo } from '../lib/i18n.js';
import { useTrack } from '../lib/stream-track.js';
import { run, retryStream, stopStream, runDiagnostic } from '../lib/actions.js';
import { isPlayStation, isCapture } from '../lib/domain.js';
import { href, navigate } from '../lib/router.js';
import { showScene } from '../lib/scene.js';
import { usePad } from '../lib/nav.js';
import { Button, Progress } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Modal } from '../components/modal.js';
import { CodeInput } from '../components/form.js';
import { Digits } from '../components/digits.js';
import { WindowButtons } from '../components/top.js';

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
  usePad('back', onCancel);
  const typed = (code) => {
    setPin(code);
    if (code.length === 4) send(code);
  };
  return html`<${Modal}
    title=${t('connect.pin.title')}
    subtitle=${t('connect.pin.text')}
    size="sm"
    dismissible=${false}
    footer=${html`<${Button} onClick=${onCancel}>${t('common.cancel')}<//><${Button} variant="primary" busy=${busy} disabled=${pin.length !== 4} onClick=${() => send(pin)}>${t('connect.pin.send')}<//>`}
  >
    <${CodeInput} length=${4} value=${pin} onChange=${setPin} onComplete=${send} label=${t('connect.pin.label')} invalid=${incorrect && !pin} disabled=${busy} focusToken=${tries} autoFocus />
    <${Digits} length=${4} value=${pin} onChange=${typed} disabled=${busy} />
    ${incorrect && !busy ? html`<p class="field-error" role="alert">${t('connect.pin.incorrect')}</p>` : null}
    <p class="muted small pretty">${t('connect.pin.help')}</p>
  <//>`;
}

export function Join() {
  const [stream, consoles, profiles, settings, pads] = useApp((s) => [s.stream, s.consoles, s.profiles, s.settings, s.controllers.length > 0]);
  const restarting = useSession((s) => s.restarting);
  const track = useTrack();
  const [, setTick] = useState(0);
  const phase = stream.phase;
  useInterval(() => setTick((n) => n + 1), 500, phase === 'waking');

  const consoleId = stream.consoleId || (restarting && restarting.consoleId);
  const cons = consoles.find((c) => c.id === consoleId) || null;
  const profile = profiles.find((p) => p.id === ((restarting && restarting.profileId) || stream.profileId)) || null;
  const name = cons ? cons.name : t('connect.theConsole');
  const card = isCapture(cons);
  const cancel = () => stopStream(false);
  useEffect(() => {
    showScene(consoleId || '', 'join');
  }, [consoleId]);
  usePad('back', cancel, phase !== 'ending');

  let title;
  let text = '';
  let progress = null;
  // (with a controller, only its "back" button: a second press on "Jouer" must not call it off)
  let actions = html`<${Button} variant="outline" size="lg" data-skip onClick=${cancel}>${pads ? html`<${Icon} name="pad-right" size=${23} />` : null}${t('connect.cancel')}<//>`;
  if (phase === 'error') {
    const err = stream.error || { code: 'error', message: '', canRetry: false };
    title = t(card ? 'cards.join.error' : 'connect.error.title');
    text = err.message ? typo(err.message) : t('connect.error.fallback');
    progress = html`<p class="mono subtle selectable">${t('connect.error.code', { code: err.code })}</p>`;
    const diagnose = async () => {
      await stopStream(false);
      navigate(href('settings', 'connection', 'network'));
      runDiagnostic(cons ? { consoleId: cons.id } : {});
    };
    const options = async () => {
      await stopStream(false);
      navigate(href('settings', 'consoles', cons.id));
    };
    actions = html`${err.canRetry && cons ? html`<${Button} variant="primary" size="lg" icon="refresh" autofocus data-first="true" onClick=${() => retryStream(cons.id)}>${t('common.retry')}<//>` : null}
      ${cons && !isPlayStation(cons) ? null : html`<${Button} variant="outline" size="lg" icon="activity" onClick=${diagnose}>${t('network.runDiag')}<//>`}
      ${card ? html`<${Button} variant="outline" size="lg" icon="settings" onClick=${options}>${t('cards.settings')}<//>` : null}
      <${Button} variant="outline" size="lg" onClick=${cancel}>${t('connect.backHome')}<//>`;
  } else if (phase === 'ending' && !restarting) {
    title = t('connect.ending.title');
    text = card ? '' : t('connect.ending.text', { name });
    actions = null;
  } else {
    let share = null;
    title = t(card ? 'cards.join.title' : 'connect.connecting.title');
    text = card ? t('cards.join.text') : profile ? t('connect.connecting.text', { profile: profile.name }) : '';
    if (restarting && phase !== 'pin') {
      // A profile switch: the old session ends, the new one starts.
      title = t('connect.restarting.title');
      text = profile ? t('connect.restarting.text', { profile: profile.name }) : '';
    } else if (phase === 'waking') {
      const max = Number(settings['net.wakeTimeoutSec']) || 30;
      const elapsed = (Date.now() - track.since) / 1000;
      title = t('connect.waking.title');
      text = `${t('connect.waking.text')} ${t('connect.waking.left', { n: Math.max(0, Math.ceil(max - elapsed)) })}`;
      share = Math.min(1, elapsed / max);
    } else if (phase === 'reconnecting') {
      const attempt = stream.reconnect ? stream.reconnect.attempt : track.attempts;
      const max = stream.reconnect ? stream.reconnect.max : Number(settings['net.reconnectAttempts']) || 0;
      title = t('connect.reconnecting.title');
      text = attempt > 0 && max > 0 ? t('connect.reconnecting.attempt', { n: attempt, max }) : t('connect.reconnecting.text');
    } else if (phase === 'pin') {
      title = t('connect.pin.waiting');
      text = t('connect.pin.text');
    }
    progress = html`<div class="join-bar"><${Progress} value=${share} label=${title} /></div>`;
  }
  return html`<main class="join" aria-live="polite">
      <p class="join-name">${name}${stream.via === 'internet' ? ` · ${t('hud.via.internet')}` : ''}</p>
      <h1 class="join-title" role="status">${title}</h1>
      <p class="join-text" role=${phase === 'error' ? 'alert' : null}>${text}</p>
      ${progress}
      ${actions ? html`<div class="join-act" key=${phase === 'error' ? 'error' : 'going'}>${actions}</div>` : null}
    </main>
    <header class="top"><${WindowButtons} /></header>
    ${phase === 'pin' ? html`<${PinDialog} incorrect=${stream.pinIncorrect} stamp=${stream} onCancel=${cancel} />` : null}`;
}
