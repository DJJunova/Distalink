// Quick menu shown over the stream. Opened by the host ("hotkey" event), it is a modal
// <dialog> with a transparent backdrop: nothing is painted over the video except the tiles.
// The same items render as a tile grid (dock / centre) or as a list (right panel).
import { html, cx, useEffect, useRef, useState, useInterval } from '../lib/preact.js';
import { useApp, getState } from '../store.js';
import { t, pick } from '../lib/i18n.js';
import { fmtClock, fmtPct, fmtFps } from '../lib/format.js';
import { getItem, optionBlock, formatValue } from '../lib/schema.js';
import { pictureInfo, profileOf, isXbox } from '../lib/domain.js';
import { run, setSetting, stopStream, restartStream, windowAction } from '../lib/actions.js';
import { askDialog, confirmDialog } from '../lib/dialogs.js';
import { pushToast } from '../lib/toasts.js';
import { usePref } from '../lib/prefs.js';
import { APPEARANCE_KEY, sanitizeAppearance } from '../lib/appearance.js';
import { modalOpened, modalClosing } from '../lib/top-layer.js';
import { useAdvanced, viewOptions, optionPending } from '../lib/settings-view.js';
import { isOn, shownFps, frameGenStats } from '../lib/framegen.js';
import { latestStats } from '../lib/stats.js';
import { Icon } from '../components/icon.js';
import { IconButton } from '../components/ui.js';
import { Menu } from '../components/popover.js';
import { Slider } from '../components/form.js';
import { HealthChip } from './stream-hud.js';

export async function disconnectFlow(settings) {
  const mode = settings['session.onDisconnect'];
  if (mode === 'leaveOn') return stopStream(false);
  if (mode === 'sleep') return stopStream(true);
  const answer = await askDialog({
    title: t('qm.disconnect.title'),
    text: t('qm.disconnect.text'),
    focus: 2,
    choices: [
      { id: 'cancel', label: t('common.cancel'), variant: 'ghost' },
      { id: 'sleep', label: t('qm.disconnect.sleep'), variant: 'soft' },
      { id: 'leave', label: t('qm.disconnect.leaveOn'), variant: 'primary' },
    ],
  });
  if (answer === 'sleep') return stopStream(true);
  if (answer === 'leave') return stopStream(false);
  return null;
}

/**
 * The window's buttons as they are over a stream: minimise, maximise or restore (which also
 * leaves fullscreen), and a cross that leaves the stream to bring the main window back.
 * `passive`: the buttons never take the keyboard (over the picture, it belongs to the game).
 */
export function StreamWindowButtons({ fullscreen, maximized, onLeave, passive = false }) {
  const restore = fullscreen || maximized;
  const tab = passive ? '-1' : null;
  return html`<div class="winbtns" role="group" aria-label=${t('stream.win.label')}>
    <${IconButton} icon="win-min" size=${15} tabindex=${tab} label=${t('win.minimize')} onClick=${() => windowAction('minimize')} />
    <${IconButton}
      icon=${restore ? 'win-restore' : 'win-max'}
      size=${15}
      tabindex=${tab}
      label=${fullscreen ? t('stream.win.exitFullscreen') : maximized ? t('win.restore') : t('win.maximize')}
      onClick=${() => windowAction(restore ? 'restore' : 'maximize')}
    />
    <${IconButton} icon="win-close" size=${15} tabindex=${tab} class="btn--close" label=${t('stream.win.leave')} onClick=${onLeave} />
  </div>`;
}

async function sleepFlow() {
  const ok = await confirmDialog({ title: t('qm.sleep.title'), text: t('qm.sleep.text'), confirmLabel: t('qm.sleep.confirm') });
  if (ok) stopStream(true);
}

async function switchProfile(profile) {
  const ok = await confirmDialog({
    title: t('qm.profile.title', { name: profile.name }),
    text: t('qm.profile.text'),
    confirmLabel: t('qm.profile.confirm'),
  });
  if (ok) restartStream(profile.id);
}

/** Moves the focus to the nearest control in a direction (arrow keys in the grid). */
function moveSpatial(container, from, key) {
  const items = [...container.querySelectorAll('button:not(:disabled), input:not(:disabled)')].filter((el) => el.offsetParent !== null && !el.closest('[popover]'));
  if (!items.length) return;
  if (!from || !items.includes(from)) {
    items[0].focus();
    return;
  }
  // Nearest control beyond the edge in that direction; one that overlaps the current
  // control on the other axis (same row or column, even when it spans two) comes first.
  const a = from.getBoundingClientRect();
  const vertical = key === 'ArrowDown' || key === 'ArrowUp';
  let best = null;
  let bestScore = Infinity;
  for (const el of items) {
    if (el === from) continue;
    const b = el.getBoundingClientRect();
    let primary;
    let overlap;
    let gap;
    if (vertical) {
      primary = key === 'ArrowDown' ? b.top - a.bottom : a.top - b.bottom;
      overlap = Math.min(a.right, b.right) - Math.max(a.left, b.left);
      gap = Math.max(b.left - a.right, a.left - b.right);
    } else {
      primary = key === 'ArrowRight' ? b.left - a.right : a.left - b.right;
      overlap = Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top);
      gap = Math.max(b.top - a.bottom, a.top - b.bottom);
    }
    if (primary < -2) continue;
    const score = primary + (overlap > 2 ? 0 : (gap + 40) * 4);
    if (score < bestScore) {
      bestScore = score;
      best = el;
    }
  }
  if (best) best.focus();
}

function Tile({ icon, label, sub, hint, tone, pressed, span, disabled, onClick, soon }) {
  return html`<button
    type="button"
    class="qm-tile"
    data-tone=${tone || null}
    data-span=${span || null}
    aria-pressed=${pressed === undefined ? null : pressed ? 'true' : 'false'}
    disabled=${disabled === true}
    title=${hint || null}
    onClick=${onClick}
  >
    <span class="qm-top">
      ${icon ? html`<${Icon} name=${icon} size=${22} />` : html`<span class="qm-over">${sub}</span>`}
      ${soon ? html`<span class="badge">${t('common.soon')}</span>` : hint ? html`<kbd class="qm-key">${hint}</kbd>` : null}
    </span>
    <span class="qm-label">${label}${icon && sub ? html`<span class="qm-sub">${sub}</span>` : null}</span>
  </button>`;
}

/** `toggle` ({ pressed, hint, onClick }) turns the name of the tile into a switch (the sound: cut or not). */
function SliderTile({ icon, label, value, min, max, step, format, onChange, span = 2, toggle }) {
  const [preview, setPreview] = useState(null);
  const last = useRef(0);
  const lastInput = useRef(0);
  useEffect(() => {
    // (the value echoed during the gesture does not pull the figure back)
    if (Date.now() - lastInput.current >= 400) setPreview(null);
  }, [value]);
  const shown = preview === null ? value : preview;
  return html`<div class="qm-tile qm-tile--slider" data-span=${span}>
    <span class="qm-top">
      ${toggle
        ? html`<button type="button" class="qm-slider-label qm-slider-toggle" aria-pressed=${toggle.pressed ? 'true' : 'false'} title=${toggle.hint} onClick=${toggle.onClick}>
            <${Icon} name=${icon} size=${18} />${label}
          </button>`
        : html`<span class="qm-slider-label"><${Icon} name=${icon} size=${18} />${label}</span>`}
      <span class="qm-value tnum">${format(shown)}</span>
    </span>
    <${Slider}
      label=${label}
      value=${value}
      min=${min}
      max=${max}
      step=${step}
      valueText=${format}
      onInput=${(v) => {
        lastInput.current = Date.now();
        setPreview(v);
        if (Date.now() - last.current > 120) {
          last.current = Date.now();
          onChange(v);
        }
      }}
      onCommit=${(v) => onChange(v)}
    />
  </div>`;
}

export function QuickMenu({ onClose, compare, watch, onOpenKeyboard, lowerProfile, trouble }) {
  const [stream, settings, profiles, consoles, system, app] = useApp((s) => [s.stream, s.settings, s.profiles, s.consoles, s.system, s.app]);
  const appearance = sanitizeAppearance(usePref(APPEARANCE_KEY, null));
  const advanced = useAdvanced();
  const ref = useRef(null);
  const gridRef = useRef(null);
  const [, setTick] = useState(0);
  useInterval(() => setTick((n) => n + 1), 1000);

  const mounted = useRef(true);
  useEffect(() => {
    const dialog = ref.current;
    if (dialog && !dialog.open) dialog.showModal();
    if (dialog) modalOpened(dialog);
    // The keyboard starts on the first tile, not on the window's buttons that come first
    // in the page (Enter or Space there would minimise the window).
    const first = gridRef.current && gridRef.current.querySelector('button.qm-tile:not(:disabled)');
    if (first) first.focus({ preventScroll: true });
    return () => {
      mounted.current = false;
      if (dialog) modalClosing(dialog);
      if (dialog && dialog.open) dialog.close();
    };
  }, []);

  const cons = consoles.find((c) => c.id === stream.consoleId);
  const profile = profiles.find((p) => p.id === stream.profileId) || (cons ? profileOf(cons, profiles) : null);
  const info = pictureInfo({ settings, system, stream });
  const hk = (key) => settings[`hotkey.${key}`] || '';
  const list = appearance.menuPosition === 'right';
  const upscaler = getItem('image.upscaler');
  const hudItem = getItem('hud.mode');
  // The mouse can only be given to the game when it has a role there ("mouse.mode").
  const mouseUsed = settings['mouse.mode'] !== 'off';
  // The lookout ("stream.watch"): set from here, it tells when something happens.
  const watching = !!(watch && watch.armed);

  const upscalerItems = viewOptions(upscaler, settings['image.upscaler'], advanced, system).map((o) => {
    const block = optionBlock(o, system);
    // Not looked for yet in this run (nothing needed it): it can be chosen, and choosing it
    // is what makes the host look. If the card cannot run it, the host says what it uses.
    const pending = optionPending(o, system);
    return {
      label: pick(o.label),
      checked: settings['image.upscaler'] === o.value,
      disabled: block !== null && !pending,
      badge: block === 'soon' ? t('common.soon') : pending ? null : block === 'needs' ? t('settings.unavailable') : o.experimental ? t('common.experimental') : null,
      badgeTone: o.experimental && !block ? 'warn' : null,
      onSelect: () => setSetting('image.upscaler', o.value),
    };
  });
  // Frame generation: what it shows right now (the figures come with the statistics, this menu
  // redraws every second), and under each choice what it would show on this display.
  const genItem = getItem('image.frameGen');
  const genAsked = settings['image.frameGen'];
  const genLive = frameGenStats(latestStats());
  const genFps = stream.video && stream.video.fps > 0 ? stream.video.fps : 60;
  const genHz = system.display ? system.display.refreshHz : 0;
  const genValue = !genItem
    ? ''
    : !isOn(genAsked)
      ? formatValue(genItem, 'off')
      : genLive.fps > 0 && !genLive.active
        ? t('qm.frameGen.idle')
        : genLive.gameFps > 0
          ? t('qm.frameGen.game', { shown: fmtFps(genLive.displayFps), game: fmtFps(genLive.gameFps) })
          : t('qm.frameGen.shown', { shown: fmtFps(genLive.active ? genLive.displayFps : shownFps(genAsked, genHz, genFps)) });
  const genItems = genItem
    ? genItem.options.map((o) => ({
        label: pick(o.label),
        sub: isOn(o.value) && genHz > 0 ? t('qm.frameGen.shown', { shown: fmtFps(shownFps(o.value, genHz, genFps)) }) : null,
        checked: genAsked === o.value,
        onSelect: () => setSetting('image.frameGen', o.value),
      }))
    : [];
  const lookItem = getItem('image.look');
  const lookItems = lookItem
    ? lookItem.options.map((o) => ({ label: pick(o.label), checked: settings['image.look'] === o.value, onSelect: () => setSetting('image.look', o.value) }))
    : null;
  const hudItems = hudItem.options.map((o) => ({ label: pick(o.label), checked: settings['hud.mode'] === o.value, onSelect: () => setSetting('hud.mode', o.value) }));
  const profileItems = profiles.map((p) => ({
    label: p.name,
    sub: p.summary,
    checked: profile && p.id === profile.id,
    badge: p.experimental ? t('common.experimental') : null,
    badgeTone: 'warn',
    onSelect: () => {
      if (!profile || p.id !== profile.id) switchProfile(p);
    },
  }));
  const xbox = isXbox(cons);
  const padItems = xbox
    ? [
        { label: t('qm.pad.xbox'), icon: 'pshome', onSelect: () => run('stream.button', { button: 'ps', action: 'tap' }) },
        { label: t('qm.pad.view'), onSelect: () => run('stream.button', { button: 'share', action: 'tap' }) },
        { label: t('qm.pad.menu'), onSelect: () => run('stream.button', { button: 'options', action: 'tap' }) },
      ]
    : [
        { label: t('qm.pad.home'), icon: 'pshome', onSelect: () => run('stream.goHome') },
        { label: t('qm.pad.ps'), onSelect: () => run('stream.button', { button: 'ps', action: 'tap' }) },
        { label: t('qm.pad.create'), onSelect: () => run('stream.button', { button: 'share', action: 'tap' }) },
        { label: t('qm.pad.options'), onSelect: () => run('stream.button', { button: 'options', action: 'tap' }) },
        { label: t('qm.pad.touchpad'), onSelect: () => run('stream.button', { button: 'touchpad', action: 'tap' }) },
      ];

  const pickerTile = (icon, label, value, items, { span, accent } = {}) =>
    html`<${Menu}
      items=${items}
      place=${list ? 'bottom-end' : 'top-start'}
      wide
      buttonClass=${cx('qm-tile', 'qm-tile--pick', span === 2 && 'qm-span-2', accent && 'qm-tile--accent')}
      label=${`${label} : ${value}`}
      trigger=${html`<span class="qm-top">
          ${icon ? html`<${Icon} name=${icon} size=${22} />` : html`<span class="qm-over">${label}</span>`}
          <${Icon} name=${list ? 'chevron-down' : 'chevron-up'} size=${16} class="qm-chev" />
        </span>
        <span class=${icon ? 'qm-label' : 'qm-label qm-label--clamp'}>${icon ? label : value}${icon ? html`<span class="qm-sub">${value}</span>` : null}</span>`}
    />`;

  const onKeyDown = (e) => {
    if (!['ArrowRight', 'ArrowLeft', 'ArrowUp', 'ArrowDown'].includes(e.key)) return;
    const target = e.target;
    if (target.closest('[popover]')) return;
    // A slider keeps left/right for its value.
    if (target.tagName === 'INPUT' && (e.key === 'ArrowLeft' || e.key === 'ArrowRight')) return;
    e.preventDefault();
    moveSpatial(gridRef.current, target, e.key);
  };

  const elapsed = stream.startedAt ? (Date.now() - stream.startedAt) / 1000 : 0;

  return html`<dialog
    ref=${ref}
    class="qm"
    data-layout=${list ? 'list' : 'grid'}
    data-fullscreen=${stream.fullscreen ? 'true' : null}
    aria-label=${t('qm.title')}
    onCancel=${(e) => {
      e.preventDefault();
      onClose();
    }}
    onClose=${() => {
      // Closed by the browser itself: the page follows.
      if (mounted.current && ref.current && !ref.current.open) onClose();
    }}
    onClick=${(e) => {
      if (e.target === ref.current) onClose();
    }}
  >
    <header class="qm-strip">
      <div class="qm-session">
        <strong class="display">${cons ? cons.name : t('qm.title')}</strong>
        <span class="tnum">${fmtClock(elapsed)}</span>
        <${HealthChip} />
        <span class="qm-session-dim">${stream.via === 'internet' ? t('hud.via.internet') : t('hud.via.lan')}</span>
      </div>
      <div class="qm-window">
        <${StreamWindowButtons}
          fullscreen=${stream.fullscreen === true}
          maximized=${!!app && app.maximized === true}
          onLeave=${() => disconnectFlow(settings)}
        />
      </div>
    </header>

    <div class="qm-panel" ref=${gridRef} onKeyDown=${onKeyDown}>
      ${list
        ? html`<div class="qm-list-head">
            <div class="grow">
              <strong>${t('qm.title')}</strong>
              <span class="qm-sub">${profile ? profile.name : ''}</span>
            </div>
            <button type="button" class="btn btn--icon btn--ghost" aria-label=${t('qm.close')} title=${t('qm.close')} onClick=${onClose}><${Icon} name="close" size=${18} /></button>
          </div>`
        : null}

      ${trouble && lowerProfile
        ? html`<${Tile} icon="alert" tone="warn" span="6" label=${t('qm.lower', { profile: lowerProfile.name })} sub=${t('qm.lowerSub')} onClick=${() => { onClose(); restartStream(lowerProfile.id); }} />`
        : null}

      <${Tile} icon="camera" label=${t('qm.screenshot')} hint=${hk('screenshot')} onClick=${() => run('stream.screenshot')} />
      ${settings['input.consoleKeyboard'] === true
        ? html`<${Tile}
            icon="keyboard"
            label=${t('qm.text')}
            sub=${stream.keyboard.open ? t('qm.textReady') : null}
            onClick=${() => {
              if (stream.keyboard.open) onOpenKeyboard();
              else pushToast({ level: 'info', message: t('qm.textNeedsField') });
            }}
          />`
        : null}
      ${pickerTile(null, t('qm.image'), `${info.outName} · ${info.method}${info.inactive ? ` (${t('hud.inactive')})` : ''}`, upscalerItems, { span: 2, accent: true })}
      ${genItem ? pickerTile(null, t('qm.frameGen'), genValue, genItems) : null}
      ${lookItems ? pickerTile(null, t('qm.look'), formatValue(lookItem, settings['image.look']), lookItems) : null}
      ${pickerTile(null, t('qm.profile'), profile ? profile.name : '–', profileItems)}

      <${SliderTile}
        icon=${stream.audio.muted ? 'volume-off' : 'volume'}
        label=${stream.audio.muted ? t('qm.volumeMuted') : t('qm.volume')}
        value=${Number(settings['audio.volume'])}
        min=${0}
        max=${150}
        step=${1}
        format=${(v) => fmtPct(v)}
        onChange=${(v) => {
          // Moving the volume brings a cut sound back.
          if (stream.audio.muted) run('stream.mute', { muted: false }, { silent: true });
          setSetting('audio.volume', v);
        }}
        toggle=${{
          pressed: stream.audio.muted,
          hint: `${stream.audio.muted ? t('qm.unmute') : t('qm.mute')}${hk('mute') ? ` (${hk('mute')})` : ''}`,
          onClick: () => run('stream.mute', { muted: !stream.audio.muted }),
        }}
      />
      <${SliderTile}
        icon="sharpen"
        label=${t('qm.sharpen')}
        value=${Number(settings['image.sharpen'])}
        min=${0}
        max=${100}
        step=${5}
        format=${(v) => formatValue(getItem('image.sharpen'), v)}
        onChange=${(v) => setSetting('image.sharpen', v)}
      />
      ${pickerTile(null, t('qm.stats'), formatValue(hudItem, settings['hud.mode']), hudItems)}

      <${Tile}
        icon=${stream.fullscreen ? 'fullscreen-exit' : 'fullscreen'}
        label=${stream.fullscreen ? t('qm.windowed') : t('qm.fullscreen')}
        hint=${hk('fullscreen')}
        pressed=${stream.fullscreen}
        onClick=${() => windowAction('toggleFullscreen')}
      />
      <${Tile}
        icon="compare"
        label=${t('qm.compare')}
        sub=${compare ? t('common.on') : null}
        hint=${hk('compare')}
        pressed=${compare}
        onClick=${() => run('stream.compare', { enabled: !compare, split: 0.5 })}
      />
      <${Tile}
        icon="mouse"
        label=${t('qm.mouse')}
        sub=${mouseUsed ? null : t('qm.mouseOff')}
        hint=${mouseUsed ? hk('captureMouse') : null}
        disabled=${!mouseUsed}
        onClick=${async () => {
          const res = await run('stream.captureMouse', { enabled: true });
          if (res.ok) onClose();
        }}
      />
      <${Tile}
        icon="eye"
        label=${t('qm.watch')}
        sub=${watching ? t('qm.watchOn') : t('qm.watchSub')}
        hint=${hk('watch')}
        pressed=${watching}
        onClick=${async () => {
          const res = await run('stream.watch', { enabled: !watching });
          // Set: the player is about to look elsewhere, the menu is in the way. (The host also
          // answers yes when it found nothing to watch, and says so: then the menu stays.)
          if (res.ok && !watching && getState().stream.watch.armed) onClose();
        }}
      />
      ${pickerTile('gamepad', t('qm.pad'), xbox ? t('qm.padSubXbox') : t('qm.padSub'), padItems)}
      <${Tile} icon="moon" label=${t('qm.sleep')} onClick=${sleepFlow} />
      <${Tile} icon="logout" tone="exit" label=${t('qm.disconnect')} hint=${hk('disconnect')} onClick=${() => disconnectFlow(settings)} />
    </div>
  </dialog>`;
}
