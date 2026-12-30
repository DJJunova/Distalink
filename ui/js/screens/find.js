// Finding a console: the ones that answer on the network, one by its address, the Xbox of a
// Microsoft account. And the first steps, which are the same after a word of welcome.
import { html, useState, useEffect, useRef } from '../lib/preact.js';
import { useApp, useSession, useStreamerMode } from '../store.js';
import { t, typo, getLang } from '../lib/i18n.js';
import { setPref } from '../lib/prefs.js';
import { run, scanConsoles, setSetting } from '../lib/actions.js';
import { navigate, href } from '../lib/router.js';
import { consoleState, mask, isXbox, isCapture } from '../lib/domain.js';
import { isValidHost } from '../lib/hosts.js';
import { pushToast } from '../lib/toasts.js';
import { showScene } from '../lib/scene.js';
import { usePad, useFirstFocus } from '../lib/nav.js';
import { Button, ButtonLink, Notice, Spinner } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { LogoGlyph } from '../components/logo.js';
import { Segmented } from '../components/form.js';
import { xboxLogin } from '../components/accounts.js';
import { FindTips } from '../components/find-tips.js';
import { PluggedCards } from '../components/cards.js';
import { PairingFlow } from './pairing.js';

function ByAddress() {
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
      setHost('');
      pushToast({ level: 'success', message: t('consoles.addDialog.added', { host: value }) });
      return;
    }
    const known = { unreachable: 'consoles.addDialog.unreachable', already_exists: 'consoles.addDialog.exists', invalid_host: 'consoles.addDialog.invalid', invalid: 'consoles.addDialog.invalid' }[res.error.code];
    setError(known ? t(known, { host: value }) : res.error.message ? typo(res.error.message) : t('error.generic'));
  };
  return html`<form class="field" onSubmit=${submit} novalidate>
    <label for="add-host">${t('find.byAddress')}</label>
    <div class="row">
      <input id="add-host" class="input mono" type="text" inputmode="url" placeholder="192.168.1.20" autocomplete="off" spellcheck=${false} value=${host} aria-invalid=${error ? 'true' : null} aria-describedby="add-host-help"
        onInput=${(e) => { setHost(e.target.value); if (error) setError(''); }} />
      <${Button} size="lg" type="submit" busy=${busy} disabled=${!host.trim()}>${busy ? t('consoles.addDialog.searching') : t('common.add')}<//>
    </div>
    ${error ? html`<p class="field-error" role="alert">${error}</p>` : null}
    <p class="field-help" id="add-host-help">${t('consoles.addDialog.help')}</p>
  </form>`;
}

/** @param onPick (console) => void: the one to pair, or to go to when it is already. */
function FindBody({ onPick }) {
  const [consoles, xbox] = useApp((s) => [s.consoles, s.xbox]);
  const scanning = useSession((s) => s.scanning);
  const hide = useStreamerMode();
  useEffect(() => {
    scanConsoles();
  }, []);
  // (the capture cards have their own place below)
  const list = consoles.filter((c) => !isCapture(c)).sort((a, b) => Number(a.registered) - Number(b.registered));
  return html`<div>
      <h1 class="display">${t('firstrun.find.title')}</h1>
      <p class="flow-text">${t('find.text')}</p>
    </div>
    ${list.length
      ? html`<div class="rows">${list.map(
          (c, i) => html`<div class="r" key=${c.id}>
            <span class="r-icon"><${Icon} name="console" size=${24} /></span>
            <div class="r-text"><span class="r-name">${c.name}</span><span class="cons-sub"><i class="dot" data-s=${c.status} />${consoleState(c)} · ${[c.model || c.kind, isXbox(c) ? t('consoles.viaXbox') : mask(c.host, hide)].filter(Boolean).join(' · ')}</span></div>
            <div class="r-ctl">${c.registered
              ? html`<${Button} icon="check" data-first=${i === 0 ? 'true' : null} onClick=${() => onPick(c)}>${t('find.already')}<//>`
              : html`<${Button} variant="primary" icon="link" data-first=${i === 0 ? 'true' : null} onClick=${() => onPick(c)}>${t('action.pair')}<//>`}</div>
          </div>`,
        )}</div>`
      : scanning
        ? html`<div class="row" role="status"><${Spinner} /><span>${t('firstrun.find.searching')}</span></div>`
        : html`<${Notice} tone="warn" title=${t('firstrun.find.noneTitle')}><${FindTips} /><//>`}
    <div class="flow-end">
      <${Button} icon="refresh" busy=${scanning} onClick=${scanConsoles}>${scanning ? t('conn.scanning') : t('firstrun.find.again')}<//>
      ${xbox.signedIn ? html`<${Button} icon="refresh" onClick=${() => run('xbox.refresh')}>${t('consoles.xbox.refresh')}<//>` : html`<${Button} icon="globe" onClick=${xboxLogin}>${t('find.xbox')}<//>`}
    </div>
    <${PluggedCards} onPick=${(id) => onPick({ id, registered: true })} />
    <${ByAddress} />`;
}

export function Find() {
  const root = useRef(null);
  useEffect(() => showScene('', 'flow'), []);
  useFirstFocus('find', root);
  usePad('back', () => navigate(href('home')));
  return html`<main class="flow" ref=${root}><div class="flow-box">
    <${FindBody} onPick=${(c) => navigate(c.registered ? href('settings', 'consoles', c.id) : href('pair', c.id))} />
    <div class="flow-end flow-end--last"><${ButtonLink} variant="ghost" icon="arrow-left" href=${href('home')}>${t('common.back')}<//></div>
  </div></main>`;
}

export function FirstRun() {
  const settings = useApp((s) => s.settings);
  const [step, setStep] = useState('welcome');
  const [chosen, setChosen] = useState(null);
  const root = useRef(null);
  useEffect(() => showScene('', 'flow'), []);
  useFirstFocus(step, root);
  usePad('back', () => setStep(step === 'pair' ? 'find' : 'welcome'));
  const finish = () => {
    setPref('onboarded', true);
    navigate(href('home'), { replace: true });
  };
  const later = html`<${Button} variant="ghost" onClick=${finish}>${t('firstrun.skip')}<//>`;
  let body;
  if (step === 'welcome') {
    body = html`<span class="flow-mark"><${LogoGlyph} /></span>
      <div><h1 class="display">${t('firstrun.welcome.title')}</h1><p class="flow-text">${t('firstrun.welcome.text')}</p></div>
      <div><${Segmented} label=${t('firstrun.language')} value=${settings['system.language'] || getLang()} onChange=${(v) => setSetting('system.language', v)} options=${[{ value: 'fr', label: 'Français' }, { value: 'en', label: 'English' }]} /></div>
      <div class="flow-end"><${Button} variant="primary" size="lg" iconEnd="arrow-right" data-first="true" onClick=${() => setStep('find')}>${t('firstrun.start')}<//>${later}</div>`;
  } else if (step === 'find') {
    body = html`<${FindBody} onPick=${(c) => { if (c.registered) finish(); else { setChosen(c.id); setStep('pair'); } }} />
      <div class="flow-end flow-end--last"><${Button} variant="ghost" icon="arrow-left" onClick=${() => setStep('welcome')}>${t('common.back')}<//><span class="grow" />${later}</div>`;
  } else body = html`<${PairingFlow} consoleId=${chosen} onDone=${finish} onCancel=${() => setStep('find')} />`;
  return html`<main class="flow" ref=${root}><div class="flow-box" key=${step}>${body}</div></main>`;
}
