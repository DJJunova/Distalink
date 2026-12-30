// The two accounts Distalink can be linked to: PlayStation Network (pairing, playing away from
// home) and Microsoft (the Xbox consoles of the account).
import { html, cx, useRef } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t } from '../lib/i18n.js';
import { run } from '../lib/actions.js';
import { pushToast } from '../lib/toasts.js';
import { isXbox } from '../lib/domain.js';
import { Button } from './ui.js';
import { useFound } from './row.js';

/** Opens Sony's own sign-in window. */
export async function psnLogin() {
  const res = await run('psn.login');
  // (a sign-in that failed has the host's own message: "cancelled" would be wrong)
  if (res.ok && res.result && res.result.signedIn === false && res.result.cancelled !== false) {
    pushToast({ level: 'info', message: t('psn.loginCancelled') });
  }
  return res;
}

export const xboxLogin = () => run('xbox.login');

function Account({ name, state, linked, onLogin, onLogout }) {
  return html`<div class="r">
    <div class="r-text"><span class="r-name">${name}</span><span class="r-help">${state}</span></div>
    <div class="r-ctl">${linked
      ? html`<${Button} size="sm" onClick=${onLogout}>${t('account.unlink')}<//>`
      : html`<${Button} size="sm" variant="solid" onClick=${onLogin}>${t('account.link')}<//>`}</div>
  </div>`;
}

export function Accounts({ focus }) {
  const [psn, xbox, some] = useApp((s) => [s.psn, s.xbox, s.consoles.some(isXbox)]);
  const ref = useRef(null);
  const found = focus === 'account.title';
  useFound(ref, found);
  return html`<section class=${cx('g', found && 'g--found')} ref=${ref}>
    <h2 class="g-head">${t('account.title')}</h2>
    <div class="rows">
      <${Account}
        name="PlayStation Network"
        linked=${psn.signedIn}
        state=${t(psn.signedIn ? 'account.psn.on' : psn.hasAccountId ? 'account.psn.id' : 'account.psn.off')}
        onLogin=${psnLogin}
        onLogout=${() => run('psn.logout')}
      />
      <${Account}
        name="Microsoft (Xbox)"
        linked=${xbox.signedIn}
        state=${xbox.signedIn ? t(some ? 'account.xbox.on' : 'consoles.xbox.none', { gamertag: xbox.gamertag || '–' }) : t('account.xbox.off')}
        onLogin=${xboxLogin}
        onLogout=${() => run('xbox.logout')}
      />
    </div>
  </section>`;
}
