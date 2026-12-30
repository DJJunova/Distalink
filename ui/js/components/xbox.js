// The sign-in of the Microsoft account that reaches the user's Xbox consoles. It happens on
// Microsoft's own page (microsoft.com/link), with a short code shown here: Distalink never sees
// the password.
import { html } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t } from '../lib/i18n.js';
import { run, copyText } from '../lib/actions.js';
import { Modal } from './modal.js';
import { Button, Spinner, Notice } from './ui.js';
import { Icon } from './icon.js';

/** Shown while a sign-in is under way: the code to type on Microsoft's page, then the wait. */
export function XboxLoginDialog() {
  const login = useApp((s) => s.xbox.login) || { phase: 'idle' };
  const phase = login.phase || 'idle';
  if (phase === 'idle' || phase === 'done') return null;
  const close = () => run('xbox.loginCancel');
  const uri = login.verificationUri || 'https://www.microsoft.com/link';
  const shown = uri.replace(/^https?:\/\//, '').replace(/\/$/, '');
  let body;
  if (phase === 'error') {
    body = html`<${Notice} tone="bad" title=${t('xbox.loginDialog.failed')}>${login.error || t('error.generic')}<//>`;
  } else if (phase === 'code' && login.userCode) {
    body = html`<ol class="steps">
        <li>${t('xbox.loginDialog.step1', { site: shown })}</li>
        <li>${t('xbox.loginDialog.step2')}</li>
      </ol>
      <div class="device-code" aria-label=${t('xbox.loginDialog.code')}>
        <span class="device-code-value mono selectable">${login.userCode}</span>
        <button type="button" class="btn btn--icon btn--ghost" aria-label=${t('xbox.loginDialog.copy')} title=${t('xbox.loginDialog.copy')} onClick=${() => copyText(login.userCode)}>
          <${Icon} name="copy" size=${18} />
        </button>
      </div>
      <div class="row row--wrap" style="justify-content:center">
        <${Button} variant="primary" iconEnd="external" onClick=${() => run('app.openExternal', { url: uri })}>${t('xbox.loginDialog.open', { site: shown })}<//>
      </div>
      <p class="muted small pretty" role="status"><${Spinner} /> ${t('xbox.loginDialog.waiting')}</p>`;
  } else {
    body = html`<p class="muted pretty" role="status"><${Spinner} /> ${phase === 'signingIn' ? t('xbox.loginDialog.signingIn') : t('xbox.loginDialog.starting')}</p>`;
  }
  return html`<${Modal}
    title=${t('xbox.loginDialog.title')}
    icon="gamepad"
    onClose=${close}
    footer=${html`<${Button} onClick=${close}>${phase === 'error' ? t('common.close') : t('common.cancel')}<//>`}
  >
    <div class="stack stack--loose xbox-login">
      <p class="pretty">${t('xbox.loginDialog.text')}</p>
      ${body}
    </div>
  <//>`;
}
