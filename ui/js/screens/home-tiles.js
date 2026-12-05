// The tiles of the home screen. Each one reads the slices it needs from the store.
import { html, useState } from '../lib/preact.js';
import { useApp, useSession, setSession, useStreamerMode } from '../store.js';
import { t, pick } from '../lib/i18n.js';
import { getItem } from '../lib/schema.js';
import { fmtDateTime, fmtDuration, fmtLink, fmtMs, fmtPct, fmtAgo, fmtFps } from '../lib/format.js';
import {
  STATUS_TONE, statusLabel, primaryAction, profileOf, defaultProfile, hasOwnProfile, lastSessionLine, pictureInfo, primaryAdapter,
  adapterLabel, VERDICT_TONE, controllerFeatures, connectionLabel, batteryTone, mask, isXbox,
} from '../lib/domain.js';
import { href, navigate } from '../lib/router.js';
import { startStream, scanConsoles, wakeConsole, updateConsole, runDiagnostic } from '../lib/actions.js';
import { factorOf, usedFactor } from '../lib/framegen.js';
import { usePref } from '../lib/prefs.js';
import { Button, ButtonLink, IconButton, Chip, Meter, Progress, Badge, Kbd } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Menu } from '../components/popover.js';
import { BarStrip } from '../components/charts.js';
import { ConsoleAvatar } from '../components/console-avatar.js';
import { xboxLogin } from '../components/xbox.js';

// ------------------------------------------------------------------ profile picker
export function ProfilePicker({ console: cons, small = false, place = 'top-start' }) {
  const profiles = useApp((s) => s.profiles);
  const current = profileOf(cons, profiles);
  const usual = defaultProfile(profiles);
  const own = hasOwnProfile(cons, profiles);
  // First the default profile (chosen in Flux), then a profile of its own.
  const items = [
    {
      label: t('home.hero.profileDefault'),
      sub: usual ? `${usual.name} · ${usual.summary}` : '',
      checked: !own,
      onSelect: () => updateConsole(cons.id, { defaultProfileId: null }),
    },
    { separator: true },
    ...profiles.map((p) => ({
      label: p.name,
      sub: p.summary,
      checked: own && p.id === cons.defaultProfileId,
      badge: p.experimental ? t('common.experimental') : null,
      badgeTone: 'warn',
      onSelect: () => updateConsole(cons.id, { defaultProfileId: p.id }),
    })),
  ];
  if (current) {
    items.push(
      { separator: true },
      { label: t('home.hero.editProfile', { name: current.name }), icon: 'edit', onSelect: () => navigate(href('profiles', current.id)) },
    );
  }
  const trigger = html`<span class="grow">
      <span class="profile-pick-label">${t('home.hero.profile')}</span>
      <span class="profile-pick-value">${current ? current.name : '–'}</span>
    </span>
    <${Icon} name="chevron-down" size=${16} />`;
  return html`<${Menu}
    items=${items}
    trigger=${trigger}
    buttonClass=${small ? 'profile-pick profile-pick--sm' : 'profile-pick'}
    place=${place}
    wide
  />`;
}

// ------------------------------------------------------------------ hero
// The tile's background: a glow and rings, no picture.
function HeroArt() {
  return html`<div class="home-hero-art" aria-hidden="true"></div>`;
}

export function HeroTile({ console: cons }) {
  const [psn, xbox] = useApp((s) => [s.psn, s.xbox]);
  const scanning = useSession((s) => s.scanning);
  const hide = useStreamerMode();
  const [busy, setBusy] = useState(false);

  if (!cons) {
    return html`<${HeroArt} />
      <div class="hero-top"><${Chip} hollow>${scanning ? t('conn.scanning') : t('home.hero.noneChip')}<//></div>
      <h2 class="hero-name display">${t('home.hero.noneTitle')}</h2>
      <p class="hero-sub">${t('home.hero.noneText')}</p>
      <div class="tile-grow" />
      <div class="hero-actions">
        <${Button} variant="primary" size="lg" icon="search" busy=${scanning} disabled=${scanning} onClick=${scanConsoles}>${t('home.hero.find')}<//>
        <${ButtonLink} variant="outline" href=${href('consoles', { add: '1' })}>${t('consoles.addByAddress')}<//>
        ${xbox.signedIn ? null : html`<${Button} variant="outline" icon="globe" onClick=${xboxLogin}>${t('xbox.login')}<//>`}
      </div>`;
  }

  const action = primaryAction(cons);
  const meta = [cons.model || cons.kind, isXbox(cons) ? t('consoles.viaXbox') : mask(cons.host, hide) || t('consoles.noAddress')].filter(Boolean);

  const onPrimary = async () => {
    if (action.kind === 'pair') {
      navigate(href('pair', cons.id));
    } else if (action.kind === 'retry') {
      scanConsoles();
    } else {
      setBusy(true);
      // ("wake and play" wakes the console even when automatic waking is off)
      await startStream(cons.id, action.kind === 'wake' ? { wake: true } : undefined);
      setBusy(false);
    }
  };
  const canInternet = cons.registered && cons.internetPlay;

  return html`<${HeroArt} />
    <div class="hero-top">
      <${Chip} tone=${STATUS_TONE[cons.status]} hollow=${cons.status === 'offline' || cons.status === 'unknown'}>${statusLabel(cons.status)}<//>
      ${cons.registered ? null : html`<${Chip} dot=${false}>${t('consoles.notPaired')}<//>`}
      ${cons.registered
        ? html`<div class="hero-tools">
            <${IconButton}
              icon="pin"
              variant=${cons.pinned ? 'solid' : 'ghost'}
              aria-pressed=${cons.pinned ? 'true' : 'false'}
              label=${cons.pinned ? t('consoles.unpin') : t('consoles.pin')}
              onClick=${() => updateConsole(cons.id, { pinned: !cons.pinned })}
            />
          </div>`
        : null}
    </div>
    <h2 class="hero-name display">${cons.name}</h2>
    <p class="hero-meta">${meta.join(' · ')}</p>
    ${cons.runningApp?.name ? html`<p class="hero-sub"><${Icon} name="gamepad" size=${16} /> ${cons.runningApp.name}</p>` : null}
    <p class="hero-sub">${lastSessionLine(cons)}</p>
    <div class="tile-grow" />
    <div class="hero-actions">
      <${Button} variant="primary" size="lg" icon=${action.icon} busy=${busy || (action.kind === 'retry' && scanning)} disabled=${busy || (action.kind === 'retry' && scanning)} onClick=${onPrimary}>${action.kind === 'retry' ? t('home.hero.findAgain') : action.label}<//>
      ${action.kind === 'wake'
        ? html`<${Button} variant="outline" onClick=${() => wakeConsole(cons.id)}>${t('action.wakeOnly')}<//>`
        : null}
      ${action.kind === 'retry' && canInternet
        ? html`<${Button}
            variant="outline"
            icon="globe"
            disabled=${!psn.signedIn}
            title=${psn.signedIn ? null : t('home.shortcut.internetNeedsPsn')}
            onClick=${() => startStream(cons.id, { via: 'internet' })}
          >${t('home.shortcut.internet')}<//>`
        : null}
      ${cons.registered ? html`<${ProfilePicker} console=${cons} small />` : null}
    </div>`;
}

function TileHeading({ icon, title, children }) {
  return html`<div class="home-tile-heading">
    <span class="home-tile-icon"><${Icon} name=${icon} size=${19} /></span>
    <h2>${title}</h2>${children}
  </div>`;
}

// ------------------------------------------------------------------ network
export function NetworkTile({ console: shown }) {
  // An Xbox is reached through Microsoft's servers: the diagnostic measures the local
  // path to a PlayStation, so for an Xbox the tile only shows this PC's link.
  const xbox = Boolean(shown && isXbox(shown));
  const cons = xbox ? null : shown;
  const system = useApp((s) => s.system);
  const [diag, target] = useSession((s) => [s.diag, s.diagTarget]);
  const saved = usePref('lastDiag', null);
  const last = cons && saved?.consoleId === cons.id ? saved : null;
  const adapter = primaryAdapter(system);
  const running = diag?.phase === 'running';
  const measuringThis = running && cons && target?.consoleId === cons.id;
  const ok = last && last.reachable !== false;
  const linkInfo = [adapterLabel(adapter), adapter?.linkMbps > 0 ? fmtLink(adapter.linkMbps) : null].filter(Boolean).join(' · ');
  let caption = adapter ? t('home.network.linkSpeed', { speed: fmtLink(adapter.linkMbps) }) : t('network.noAdapterText');
  if (last) caption = ok ? t('home.network.measuredFor', { name: cons.name, when: fmtAgo(last.at) }) : t('home.network.unreachableCaption');

  return html`<${TileHeading} icon="activity" title=${t('home.network.title')}>
      ${last && !measuringThis ? html`<${Chip} small tone=${ok ? VERDICT_TONE[last.verdict] : 'bad'}>${ok ? t(`verdict.${last.verdict}`) : t('verdict.unreachable')}<//>` : null}
    <//>
    <div class="home-readout display">${ok ? fmtMs(last.latencyMs, last.latencyMs < 10 && !Number.isInteger(last.latencyMs) ? 1 : 0) : adapterLabel(adapter)}</div>
    <p class="muted pretty">${caption}</p>
    ${xbox ? html`<p class="small muted pretty">${t('home.network.xbox')}</p>` : null}
    ${ok ? html`<div class="home-net-metrics">
      <span>${t('metric.jitter')} <strong>${fmtMs(last.jitterMs, 1)}</strong></span>
      <span>${t('metric.loss')} <strong>${fmtPct(last.lossPct, 1)}</strong></span>
      <span>${linkInfo}</span>
    </div>` : null}
    ${ok && !measuringThis && last.samples?.length ? html`<${BarStrip} samples=${last.samples} label=${t('home.network.chartLabel')} />` : null}
    <div class="home-card-footer">
      ${measuringThis ? html`<div role="status"><span class="small muted">${diag.step || t('network.measuring')}</span><${Progress} value=${diag.progress} label=${t('network.measuring')} /></div>`
        : cons ? html`<button type="button" class="link" disabled=${running} onClick=${() => runDiagnostic({ consoleId: cons.id })}>${last ? t('network.diag.again') : t('network.runDiag')} <${Icon} name="arrow-right" size=${15} /></button>`
        : html`<a class="link" href=${href('network')}>${t('home.network.details')} <${Icon} name="arrow-right" size=${15} /></a>`}
    </div>`;
}

// ------------------------------------------------------------------ image
export function ImageTile({ console: cons }) {
  const [settings, system, stream, profiles] = useApp((s) => [s.settings, s.system, s.stream, s.profiles]);
  const info = pictureInfo({ settings, system, stream });
  const profile = profileOf(cons, profiles);
  const src = Number(profile?.values?.['video.resolution']);
  const fps = Number(profile?.values?.['video.fps']);
  const parts = [info.method];
  if (src && info.outHeight && src < info.outHeight) parts.push(`${src}p → ${info.outHeight}p`);
  if (info.hdrAuto) parts.push(t('home.image.hdrAuto'));
  if (fps) {
    const gen = usedFactor(factorOf(settings['image.frameGen']), system.display?.refreshHz || 0, fps);
    if (gen > 1) parts.push(t('home.image.frameGen', { k: gen }));
  }
  return html`<${TileHeading} icon="monitor" title=${t('home.image.title')} />
    <div class="home-readout display">${info.outName}</div>
    <p class="muted pretty">${parts.join(' · ')}</p>
    ${src && fps ? html`<p class="small muted">${t('home.image.requested', { resolution: `${src}p`, rate: fmtFps(fps) })}</p>` : null}
    <div class="home-card-footer"><a class="link" href=${href('settings', 'image')}>${t('home.image.adjust')} <${Icon} name="arrow-right" size=${15} /></a></div>`;
}

// ------------------------------------------------------------------ controller
export function ControllerTile() {
  const controllers = useApp((s) => s.controllers);
  const pad = controllers[0];
  const features = pad ? controllerFeatures(pad) : [];
  return html`<${TileHeading} icon="gamepad" title=${t('home.controller.title')}>
      ${controllers.length > 1 ? html`<${Badge}>${t('home.controller.more', { n: controllers.length - 1 })}<//>` : null}
    <//>
    <div class="home-readout display">${pad ? pad.name : t('home.controller.none')}</div>
    <p class="muted pretty">${pad ? [connectionLabel(pad), ...features.slice(0, 2)].join(' · ') : t('home.controller.noneText')}</p>
    ${pad && Number.isFinite(pad.batteryPct) && pad.batteryPct >= 0
      ? html`<div class="battery-row">
          <${Icon} name=${pad.charging ? 'bolt' : 'battery'} size=${16} />
          ${pad.charging ? html`<span class="sr-only">${t('controllers.charging')}</span>` : null}
          <${Meter} value=${pad.batteryPct} tone=${batteryTone(pad.batteryPct)} label=${t('controllers.battery', { pct: fmtPct(pad.batteryPct) })} />
          <span class="strong">${fmtPct(pad.batteryPct)}</span>
        </div>` : pad ? html`<p class="muted small">${t('controllers.batteryUnknown')}</p>` : null}
    <div class="home-card-footer"><a class="link" href=${href('controllers')}>${t('home.controller.link')} <${Icon} name="arrow-right" size=${15} /></a></div>`;
}

// ------------------------------------------------------------------ recent sessions
export function SessionsTile() {
  const consoles = useApp((s) => s.consoles);
  const log = usePref('sessionLog', null);
  let rows = Array.isArray(log) ? log : [];
  if (!rows.length) {
    rows = consoles.filter((c) => c.lastSession).map((c) => ({ consoleId: c.id, consoleName: c.name, ...c.lastSession }));
  }
  rows = rows.filter((r) => r && r.startedAt > 0).sort((a, b) => b.startedAt - a.startedAt).slice(0, 3);
  return html`<${TileHeading} icon="clock" title=${t('home.sessions.title')} />
    ${rows.length
      ? html`<ul class="home-sessions">${rows.map((r) => html`<li key=${`${r.consoleId}-${r.startedAt}`}>
          <div class="home-session-time"><strong>${fmtDateTime(r.startedAt)}</strong><span>${fmtDuration(r.durationSec)}</span></div>
          <div class="small muted">${[r.consoleName, r.profileName].filter(Boolean).join(' · ')}</div>
        </li>`)}</ul>`
      : html`<p class="muted pretty">${t('home.sessions.empty')}</p>`}`;
}

// ------------------------------------------------------------------ shortcuts during play
export function HotkeysTile() {
  const settings = useApp((s) => s.settings);
  return html`<${TileHeading} icon="keyboard" title=${t('home.tile.hotkeys')} />
    <dl class="home-hotkeys">
      ${['hotkey.quickMenu', 'hotkey.screenshot', 'hotkey.fullscreen', 'hotkey.hud'].map((key) => html`<div key=${key}>
        <dt>${pick(getItem(key)?.label)}</dt><dd>${settings[key] ? html`<${Kbd} combo=${settings[key]} />` : t('settings.hotkeyNone')}</dd>
      </div>`)}
    </dl>
    <div class="home-card-footer"><a class="link" href=${href('settings', 'shortcuts')}>${t('home.hotkeys.edit')} <${Icon} name="arrow-right" size=${15} /></a></div>`;
}

// ------------------------------------------------------------------ console selector
export function ConsolesTile({ selectedId }) {
  const consoles = useApp((s) => s.consoles);
  return html`<${TileHeading} icon="console" title=${t('home.consoles.title')}><${Badge}>${consoles.length}<//><//>
    ${consoles.length ? html`<div class="home-console-list">${consoles.map((c) => html`<button
        key=${c.id} type="button" class="home-console" aria-pressed=${c.id === selectedId ? 'true' : 'false'}
        onClick=${() => setSession({ selectedConsoleId: c.id })}
      >
        <${ConsoleAvatar} console=${c} />
        <span class="home-console-text"><strong>${c.name}</strong>
          <span class="home-console-state"><i class="status-dot" data-status=${c.status}></i>${statusLabel(c.status)}${!c.registered ? ` · ${t('consoles.notPaired')}` : ''}</span>
        </span>
        ${c.id === selectedId ? html`<${Icon} name="check" size=${17} />` : null}
      </button>`)}</div>` : html`<p class="muted pretty">${t('home.consoles.empty')}</p>`}
    <div class="home-card-footer"><a class="link" href=${href('consoles', { add: '1' })}><${Icon} name="plus" size=${15} /> ${t('consoles.add')}</a></div>`;
}
