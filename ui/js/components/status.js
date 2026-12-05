// Status indicators shown in the window chrome: global connection state and PSN link.
import { html, cx } from '../lib/preact.js';
import { useApp, useSession } from '../store.js';
import { t, tn } from '../lib/i18n.js';
import { psnStatus } from '../lib/domain.js';
import { Menu } from './popover.js';
import { Icon } from './icon.js';
import { run } from '../lib/actions.js';
import { pushToast } from '../lib/toasts.js';
import { href } from '../lib/router.js';

/** What the app is doing right now, in a few words. */
/** `label` is the full sentence (tooltip, screen readers), `short` what the chip shows. */
export function connectionState(stream, consoles, scanning) {
  const phase = stream ? stream.phase : 'idle';
  if (phase !== 'idle') {
    const tone = phase === 'streaming' ? 'ok' : phase === 'error' ? 'bad' : phase === 'ending' ? 'neutral' : 'warn';
    return { tone, label: t(`phase.${phase}`), short: t(`phase.${phase}`), pulse: tone === 'warn' };
  }
  if (scanning) return { tone: 'neutral', label: t('conn.scanning'), short: t('conn.scanning.short'), pulse: true };
  const paired = consoles.filter((c) => c.registered);
  if (!paired.length) return { tone: 'neutral', label: t('conn.none'), short: t('conn.none.short'), hollow: true };
  const ready = paired.filter((c) => c.status === 'ready').length;
  if (ready) return { tone: 'ok', label: tn('conn.ready', ready), short: tn('conn.ready.short', ready) };
  if (paired.some((c) => c.status === 'standby')) return { tone: 'warn', label: t('conn.standby'), short: t('status.standby') };
  return { tone: 'neutral', label: t('conn.offline'), short: t('conn.offline.short'), hollow: true };
}

export function ConnectionChip() {
  const [stream, consoles] = useApp((s) => [s.stream, s.consoles]);
  const scanning = useSession((s) => s.scanning);
  const state = connectionState(stream, consoles, scanning);
  return html`<a class=${cx('chip', state.tone !== 'neutral' && `chip--${state.tone}`)} href=${href('consoles')} role="status" title=${state.label} aria-label=${state.label}>
    <span class=${cx('dot', state.hollow && 'dot--hollow', state.pulse && 'dot--pulse')} />
    <span class="chip-text">${state.short}</span>
    <span class="chip-short" aria-hidden="true"><${Icon} name="console" size=${16} /></span>
  </a>`;
}

export async function psnLogin() {
  const res = await run('psn.login');
  // (a sign-in that failed has the host's own message: "cancelled" would be wrong)
  if (res.ok && res.result && res.result.signedIn === false && res.result.cancelled !== false) {
    pushToast({ level: 'info', message: t('psn.loginCancelled') });
  }
  return res;
}

export function PsnChip() {
  const psn = useApp((s) => s.psn);
  const status = psnStatus(psn);
  const items = [
    {
      // (no date: tokenExpiresAt is that of the access token, renewed every hour or so, not
      // of the link, which lasts until Sony refuses the session)
      title: psn.signedIn
        ? t('psn.menu.linked')
        : psn.hasAccountId
          ? t('psn.menu.idOnly')
          : t('psn.menu.notLinked'),
    },
    psn.signedIn
      ? { label: t('psn.logout'), icon: 'logout', onSelect: () => run('psn.logout') }
      : { label: t('psn.login'), icon: 'globe', onSelect: psnLogin },
  ];
  const trigger = html`<span class=${cx('dot', status.hollow && 'dot--hollow')} />
    <span class="chip-text">${status.label}</span>
    <span class="chip-short" aria-hidden="true">PSN</span>`;
  return html`<${Menu}
    items=${items}
    trigger=${trigger}
    label=${status.label}
    buttonClass=${cx('chip', status.tone !== 'neutral' && `chip--${status.tone}`)}
    wide
  />`;
}
