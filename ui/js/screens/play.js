// Jouer, the first screen: one console, its last picture behind it, one gesture to be back in
// the game. The other consoles are along the bottom; what is moved to is what is shown.
import { html, useState, useEffect, useRef } from '../lib/preact.js';
import { useApp, useSession, setSession } from '../store.js';
import { t } from '../lib/i18n.js';
import { fmtWhen, fmtDuration, fmtNumber, fmtResName, fmtAgo } from '../lib/format.js';
import { primaryAction, consoleState, profileOf, isCapture, resolveUpscalerId, upscalerShort } from '../lib/domain.js';
import { href, navigate } from '../lib/router.js';
import { startStream, scanConsoles, wakeConsole } from '../lib/actions.js';
import { QUICK_PRESETS, currentPreset, applyPreset } from '../lib/quick-presets.js';
import { shownFps } from '../lib/framegen.js';
import { showScene, shownConsole } from '../lib/scene.js';
import { usePad, useFirstFocus, steered } from '../lib/nav.js';
import { lazy } from '../lib/lazy.js';
import { Icon } from '../components/icon.js';
import { Segmented } from '../components/form.js';
import { Hints } from '../components/top.js';

// (after the first screen is there: it does not wait for them)
const RecentGames = lazy(() => import('../components/recent-games.js'), 'RecentGames', ['games']);

/** "Tu t'es arrêté là hier à 23 h 12, après 1 h 42 de jeu." */
function lastLine(cons) {
  if (!cons.registered) return t(['ready', 'standby'].includes(cons.status) ? 'play.needsPairing' : 'play.pairOnce');
  const s = cons.lastSession;
  if (cons.status === 'offline' && isCapture(cons)) return t('cards.offline');
  if (cons.status === 'offline' && cons.lastSeen > 0) return t('play.lastSeen', { when: fmtAgo(cons.lastSeen) });
  if (!s) return t('play.never');
  const vars = { when: fmtWhen(s.startedAt + s.durationSec * 1000), duration: fmtDuration(s.durationSec) };
  return t(cons.scene && cons.scene.at > 0 ? 'play.stopped' : 'play.last', vars);
}

/** What the express choice gives on this PC: "4K par RTX VSR, jusqu'à 240 images par seconde". */
function result({ settings, system, profile, rate }) {
  const height = (system.display && system.display.height) || 1080;
  const fps = rate || Number(profile && profile.values['video.fps']) || 60;
  const shown = shownFps(settings['image.frameGen'], (system.display && system.display.refreshHz) || 0, fps);
  const id = resolveUpscalerId(settings, system);
  const vars = { out: fmtResName(height), method: id === 'lanczos' ? t('play.fastFilter') : upscalerShort(id), n: fmtNumber(Math.max(shown, fps)) };
  return t(shown > fps ? 'play.result.more' : 'play.result', vars);
}

/** rate: pictures per second a capture card is asked for (0: a stream, whose profile says it). */
function Express({ profile, rate }) {
  const [settings, system] = useApp((s) => [s.settings, s.system]);
  const current = currentPreset(settings, system);
  const line = result({ settings, system, profile, rate });
  return html`<div class="play-ex">
      <${Segmented}
        value=${current}
        options=${QUICK_PRESETS.map((p) => ({ value: p.id, label: t(`quick.${p.id}`), title: t(`quick.${p.id}.what`) }))}
        onChange=${(id) => applyPreset(id, settings, system)}
        label=${t('quick.label')}
      />
    </div>
    <p class="play-res" role="status">${current ? line : t('play.result.own', { line })}</p>`;
}

function Shelf({ consoles, current, onPick, onGo }) {
  return html`<section class="shelf" aria-label=${t('nav.consoles')} data-region="shelf">
    ${consoles.map(
      (c) => html`<button
        key=${c.id}
        type="button"
        class="card"
        aria-pressed=${c.id === current ? 'true' : 'false'}
        data-off=${c.status === 'offline' ? 'true' : null}
        onFocus=${() => steered() && onPick(c.id)}
        onClick=${() => (c.id !== current ? onPick(c.id) : onGo(c))}
      >
        <span class="card-pic">${c.scene && c.scene.small ? html`<img src=${c.scene.small} alt="" decoding="async" />` : null}</span>
        <span class="card-name truncate">${c.name}</span>
        <span class="card-sub"><i class="dot" data-s=${c.status} />${consoleState(c)}</span>
      </button>`,
    )}
    <button type="button" class="card card--add" onClick=${() => navigate(href('add'))}>
      <span class="card-pic"><${Icon} name="plus" size=${30} /></span>
      <span class="card-name truncate">${t('play.add')}</span>
      <span class="card-sub">${t('play.addSub')}</span>
    </button>
  </section>`;
}

export function Play() {
  const [consoles, profiles, psn] = useApp((s) => [s.consoles, s.profiles, s.psn]);
  const [selected, scanning] = useSession((s) => [s.selectedConsoleId, s.scanning]);
  const [busy, setBusy] = useState(false);
  const cons = shownConsole(consoles, selected);
  const view = useRef(null);
  useFirstFocus('play', view);

  useEffect(() => {
    showScene(cons ? cons.id : '', 'home', { home: true });
  }, [cons && cons.id]);

  const action = cons ? primaryAction(cons) : null;
  const internet = !!cons && cons.registered && cons.internetPlay && action.kind === 'retry';
  const go = async (which = cons) => {
    const what = primaryAction(which);
    if (what.kind === 'pair') navigate(href('pair', which.id));
    else if (what.kind === 'retry') scanConsoles();
    else {
      setBusy(true);
      // ("wake and play" wakes the console even when automatic waking is off)
      await startStream(which.id, what.kind === 'wake' || which.status === 'unknown' ? { wake: true } : undefined);
      setBusy(false);
    }
  };
  // The second thing one may want of this console, on a button of its own.
  const second = !cons
    ? null
    : action.kind === 'wake'
      ? { label: t('action.wakeOnly'), icon: 'power', run: () => wakeConsole(cons.id) }
      : internet
        ? { label: t('home.shortcut.internet'), icon: 'globe', disabled: !psn.signedIn, title: psn.signedIn ? null : t('home.shortcut.internetNeedsPsn'), run: () => startStream(cons.id, { via: 'internet' }) }
        : null;
  const options = () => navigate(cons ? href('settings', 'consoles', cons.id) : href('settings', 'consoles'));
  usePad('more', () => (second && !second.disabled ? second.run() : undefined));
  usePad('extra', options);

  if (!cons) {
    return html`<main class="play" ref=${view}>
      <div class="play-main">
        <div class="play-state"><i class="dot dot--hollow" />${scanning ? t('conn.scanning') : t('home.hero.noneChip')}</div>
        <h1 class="play-name">${t('home.hero.noneTitle')}</h1>
        <p class="play-last">${t('home.hero.noneText')}</p>
        <div class="play-act"><button type="button" class="go" data-first onClick=${() => navigate(href('add'))}><${Icon} name="search" size=${24} />${t('home.hero.find')}</button></div>
      </div>
    </main>`;
  }

  const waiting = busy || (action.kind === 'retry' && scanning);
  const label = action.kind === 'connect' ? t('play.go') : action.kind === 'retry' ? (scanning ? t('conn.scanning') : t('play.again')) : action.label;
  const game = cons.runningApp && cons.runningApp.name;
  return html`<main class="play" ref=${view}>
    <div class="play-main" key=${cons.id} data-region="main">
      <div class="play-state"><i class="dot" data-s=${cons.status} />${consoleState(cons, true)}${game ? html`<span class="muted">· ${game}</span>` : null}</div>
      <h1 class="play-name" data-long=${cons.name.length > 16 ? 'true' : null}>${cons.name}</h1>
      <p class="play-last">${lastLine(cons)}</p>
      <div class="play-act">
        <button type="button" class="go" data-first aria-disabled=${waiting ? 'true' : null} onClick=${() => !waiting && go() /* (disabled, it would lose the focus of the controller) */}>
          ${waiting ? html`<span class="spinner" />` : html`<${Icon} name="pad-bottom" size=${27} class="pad-hint" /><${Icon} name=${action.kind === 'connect' ? 'play' : action.icon} size=${25} />`}${label}
        </button>
        ${second
          ? html`<button type="button" class="alt" disabled=${second.disabled === true} title=${second.title || null} onClick=${second.run}>
              <${Icon} name="pad-top" size=${23} class="pad-hint" /><${Icon} name=${second.icon} size=${21} />${second.label}
            </button>`
          : null}
      </div>
      <${Express} profile=${isCapture(cons) ? null : profileOf(cons, profiles)} rate=${isCapture(cons) ? Number((/@(\d+)/.exec(cons.card.format) || [])[1]) || 60 : 0} />
    </div>
    <div class="shelves">
      <${Shelf} consoles=${consoles} current=${cons.id} onPick=${(id) => setSession({ selectedConsoleId: id })} onGo=${go} />
      <${RecentGames} cons=${cons} onGo=${go} />
    </div>
    <${Hints} list=${[['pad-bottom', label], ['dpad', t('play.hint.choose')], ['pad-left', t('play.hint.options')], second && !second.disabled ? ['pad-top', second.label] : null]} />
  </main>`;
}
