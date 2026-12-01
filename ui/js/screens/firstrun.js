// First run (`app.firstRun`): a short welcome, the language, finding a console, pairing.
// Can be left at any step; "onboarded" is remembered with ui.set.
import { html, cx, useState, useEffect } from '../lib/preact.js';
import { useApp, useSession, useStreamerMode } from '../store.js';
import { t, getLang } from '../lib/i18n.js';
import { setPref } from '../lib/prefs.js';
import { scanConsoles, setSetting } from '../lib/actions.js';
import { navigate, href } from '../lib/router.js';
import { STATUS_TONE, statusLabel, mask, isXbox } from '../lib/domain.js';
import { TitleStrip } from '../components/chrome.js';
import { Button, Chip, Spinner, Notice } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { LogoGlyph } from '../components/logo.js';
import { Segmented } from '../components/form.js';
import { ConsoleAvatar } from '../components/console-avatar.js';
import { AddConsoleDialog } from './consoles.js';
import { PairingFlow } from './pairing.js';
import { xboxLogin } from '../components/xbox.js';

const STEPS = ['welcome', 'find', 'pair'];

export function FirstRun() {
  const [consoles, settings, xbox] = useApp((s) => [s.consoles, s.settings, s.xbox]);
  const scanning = useSession((s) => s.scanning);
  const hide = useStreamerMode();
  const [step, setStep] = useState('welcome');
  const [chosen, setChosen] = useState(null);
  const [adding, setAdding] = useState(false);

  const finish = () => {
    setPref('onboarded', true);
    navigate(href('home'), { replace: true });
  };

  useEffect(() => {
    if (step === 'find' && !consoles.length) scanConsoles();
  }, [step]);

  // Preselect the first console that answers.
  useEffect(() => {
    if (step !== 'find') return;
    if (chosen && consoles.some((c) => c.id === chosen)) return;
    const first = consoles.find((c) => !c.registered && c.status === 'ready') || consoles[0];
    setChosen(first ? first.id : null);
  }, [consoles, step]);

  const selected = consoles.find((c) => c.id === chosen) || null;
  const lang = settings['system.language'] || getLang();

  let body;
  if (step === 'welcome') {
    body = html`<div class="firstrun-hero">
      <span class="brand-mark firstrun-mark"><${LogoGlyph} /></span>
      <h1 class="firstrun-title display">${t('firstrun.welcome.title')}</h1>
      <p class="firstrun-text pretty">${t('firstrun.welcome.text')}</p>
      <ul class="firstrun-points">
        <li><${Icon} name="console" size=${18} />${t('firstrun.welcome.point1')}</li>
        <li><${Icon} name="sparkles" size=${18} />${t('firstrun.welcome.point2')}</li>
        <li><${Icon} name="gamepad" size=${18} />${t('firstrun.welcome.point3')}</li>
      </ul>
      <div class="field" style="align-items:center">
        <span class="field-label" id="fr-lang">${t('firstrun.language')}</span>
        <${Segmented}
          labelledBy="fr-lang"
          value=${lang}
          onChange=${(v) => setSetting('system.language', v)}
          options=${[{ value: 'fr', label: 'Français' }, { value: 'en', label: 'English' }]}
        />
      </div>
      <div class="row row--wrap" style="justify-content:center">
        <${Button} variant="primary" size="lg" iconEnd="arrow-right" onClick=${() => setStep('find')}>${t('firstrun.start')}<//>
        <${Button} variant="ghost" size="lg" onClick=${finish}>${t('firstrun.skip')}<//>
      </div>
    </div>`;
  } else if (step === 'find') {
    body = html`<div class="stack stack--loose">
      <div>
        <h1 class="wizard-title display">${t('firstrun.find.title')}</h1>
        <p class="muted pretty">${t('firstrun.find.text')}</p>
      </div>
      ${consoles.length
        ? html`<div class="stack" role="radiogroup" aria-label=${t('firstrun.find.title')}>
            ${consoles.map(
              (c) => html`<button
                key=${c.id}
                type="button"
                class="pick-row"
                role="radio"
                aria-checked=${c.id === chosen ? 'true' : 'false'}
                onClick=${() => setChosen(c.id)}
              >
                <${ConsoleAvatar} console=${c} large />
                <span class="grow">
                  <span class="strong">${c.name}</span>
                  <span class="muted small" style="display:block">${c.model}${c.host ? ` · ${mask(c.host, hide)}` : ''}</span>
                </span>
                <${Chip} small tone=${STATUS_TONE[c.status]} hollow=${c.status === 'offline' || c.status === 'unknown'}>${statusLabel(c.status)}<//>
                ${isXbox(c) ? html`<${Chip} small dot=${false}>${t('consoles.viaXbox')}<//>` : c.registered ? html`<${Chip} small tone="ok" dot=${false}>${t('firstrun.find.paired')}<//>` : null}
                <span class="pick-check"><${Icon} name="check" size=${16} /></span>
              </button>`,
            )}
          </div>`
        : scanning
          ? html`<div class="tile center" style="min-height:16rem" role="status">
              <div class="stack" style="align-items:center"><${Spinner} large /><span class="muted">${t('firstrun.find.searching')}</span></div>
            </div>`
          : html`<${Notice} tone="warn" title=${t('firstrun.find.noneTitle')}>
              <ul class="bullets" style="padding-left:1.8rem;color:inherit">
                <li>${t('consoles.tips.enable')}</li>
                <li>${t('consoles.tips.rest')}</li>
                <li>${t('consoles.tips.network')}</li>
              </ul>
            <//>`}
      <div class="row row--wrap">
        <${Button} icon="refresh" busy=${scanning} onClick=${scanConsoles}>${scanning ? t('conn.scanning') : t('firstrun.find.again')}<//>
        <${Button} icon="plus" onClick=${() => setAdding(true)}>${t('consoles.addByAddress')}<//>
        ${xbox.signedIn ? null : html`<${Button} icon="globe" onClick=${xboxLogin}>${t('xbox.login')}<//>`}
      </div>
      <div class="row row--wrap row--between">
        <${Button} variant="ghost" icon="arrow-left" onClick=${() => setStep('welcome')}>${t('common.back')}<//>
        <div class="row">
          <${Button} variant="ghost" onClick=${finish}>${t('firstrun.skip')}<//>
          ${selected && selected.registered
            ? html`<${Button} variant="primary" size="lg" onClick=${finish}>${t('firstrun.finish')}<//>`
            : html`<${Button} variant="primary" size="lg" iconEnd="arrow-right" disabled=${!selected} onClick=${() => setStep('pair')}>${t('firstrun.find.next')}<//>`}
        </div>
      </div>
    </div>`;
  } else {
    body = html`<div class="stack stack--loose">
      <${PairingFlow} consoleId=${chosen} onDone=${finish} onCancel=${() => setStep('find')} doneLabel=${t('firstrun.finish')} />
      <div class="row row--wrap row--between">
        <${Button} variant="ghost" icon="arrow-left" onClick=${() => setStep('find')}>${t('firstrun.pair.back')}<//>
        <${Button} variant="ghost" onClick=${finish}>${t('firstrun.skip')}<//>
      </div>
    </div>`;
  }

  return html`<div class="firstrun">
    <div class="ground" />
    <${TitleStrip}>
      <ol class="dots" aria-label=${t('firstrun.progress')}>
        ${STEPS.map((id) => html`<li key=${id} data-current=${id === step ? 'true' : null} aria-current=${id === step ? 'step' : null}><span class="sr-only">${t(`firstrun.step.${id}`)}</span></li>`)}
      </ol>
    <//>
    <main class=${cx('firstrun-main', step === 'welcome' && 'firstrun-main--center')}>
      <div class="firstrun-col">${body}</div>
    </main>
    ${adding ? html`<${AddConsoleDialog} onClose=${() => setAdding(false)} />` : null}
  </div>`;
}
