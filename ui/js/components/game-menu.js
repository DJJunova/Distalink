// The menu over the game: eight things along the bottom, and above them, one at a time, the few
// lines of the one that is chosen. Up and down go from line to line, left and right change a
// value, L1 and R1 go to the next thing; the game stays in sight.
import { html, useEffect, useLayoutEffect, useRef, useState, useInterval } from '../lib/preact.js';
import { useApp, getState } from '../store.js';
import { t, pick } from '../lib/i18n.js';
import { fmtFps, fmtDuration } from '../lib/format.js';
import { getItem, formatValue } from '../lib/schema.js';
import { profileOf, isXbox, isCapture } from '../lib/domain.js';
import { run, setSetting, stopStream, restartStream, windowAction } from '../lib/actions.js';
import { askDialog, confirmDialog } from '../lib/dialogs.js';
import { pushToast } from '../lib/toasts.js';
import { modalOpened, modalClosing } from '../lib/top-layer.js';
import { usePad, steered, inputMode } from '../lib/nav.js';
import { isOn, shownFps, frameGenStats, fmtDelay } from '../lib/framegen.js';
import { latestStats } from '../lib/stats.js';
import { Icon } from './icon.js';
import { Slider } from './form.js';
import { changeSetting } from '../lib/smoothness.js';
import { Pick, choices } from './row.js';
import { HealthChip } from './hud.js';
import { CardLines } from './cards.js';
import { Hints, WindowButtons, useWinbar } from './top.js';

export async function leaveFlow() {
  // (nothing can be asked of a console behind a capture card)
  if (getState().stream.via === 'card') return stopStream(false);
  const mode = getState().settings['session.onDisconnect'];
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

async function sleepFlow() {
  if (await confirmDialog({ title: t('qm.sleep.title'), text: t('qm.sleep.text'), confirmLabel: t('qm.sleep.confirm') })) stopStream(true);
}

async function switchProfile(profile) {
  if (await confirmDialog({ title: t('qm.profile.title', { name: profile.name }), text: t('qm.profile.text'), confirmLabel: t('qm.profile.confirm') })) restartStream(profile.id);
}

// ------------------------------------------------------------------ the lines
/** keys: the setting that holds the shortcut which does the same. */
function Line({ label, sub, keys, children }) {
  const combo = useApp((s) => (keys && s.settings[`hotkey.${keys}`]) || '');
  return html`<div class="ln"><span class="ln-text">${label}${sub || combo ? html`<small>${sub}${combo ? html`<span class="ln-keys">${combo.replace(/\+/g, ' + ')}</span>` : null}</small>` : null}</span>${children}</div>`;
}

/** A choice of the settings. */
function Choice({ name, label, sub, keys }) {
  const [value, settings, system] = useApp((s) => [s.settings[name], s.settings, s.system]);
  const item = getItem(name);
  const text = label || pick(item.label);
  return html`<${Line} label=${text} sub=${sub} keys=${keys}><${Pick} label=${text} value=${value} options=${choices(item, value, system, (key) => settings[key])} onChange=${(v) => changeSetting(name, v)} place="top-start" /><//>`;
}

/** An amount, followed while it is dragged. */
function Amount({ name, label, before }) {
  const value = Number(useApp((s) => s.settings[name]));
  const item = getItem(name);
  const [preview, setPreview] = useState(null);
  const sent = useRef(0);
  const touched = useRef(0);
  useEffect(() => {
    // (the value echoed during the gesture does not pull the figure back)
    if (Date.now() - touched.current >= 400) setPreview(null);
  }, [value]);
  const change = (v) => {
    if (before) before();
    setSetting(name, v);
  };
  return html`<${Line} label=${label} sub=${formatValue(item, preview === null ? value : preview)}>
    <${Slider}
      label=${label}
      value=${value}
      min=${item.min}
      max=${item.max}
      step=${Math.max(item.step, 5)}
      valueText=${(v) => formatValue(item, v)}
      onInput=${(v) => {
        touched.current = Date.now();
        setPreview(v);
        if (Date.now() - sent.current > 120) {
          sent.current = Date.now();
          change(v);
        }
      }}
      onCommit=${change}
    />
  <//>`;
}

const Press = ({ label, sub, keys, action, pressed, disabled, onClick }) =>
  html`<${Line} label=${label} sub=${sub} keys=${keys}><button type="button" class="btn" aria-pressed=${pressed === undefined ? null : pressed ? 'true' : 'false'} disabled=${disabled === true} aria-label=${`${label} : ${action}`} onClick=${onClick}>${action}</button><//>`;

// ------------------------------------------------------------------ what each thing holds
function Motion() {
  const [stream, settings, system] = useApp((s) => [s.stream, s.settings, s.system]);
  const [, tick] = useState(0);
  useInterval(() => tick((n) => n + 1), 1000);
  const asked = settings['image.frameGen'];
  const live = frameGenStats(latestStats());
  const fps = stream.video && stream.video.fps > 0 ? stream.video.fps : 60;
  let sub = null;
  if (isOn(asked)) {
    // What it really does, once it does: the pictures shown, the delay it adds, the game's own rate.
    if (live.active && live.displayFps > 0) sub = [t('motion.shown', { n: Math.round(live.displayFps) }), live.delayMs > 0 ? `+${fmtDelay(live.delayMs)} ms` : null, live.gameFps > 0 ? t('qm.gameAt', { fps: fmtFps(live.gameFps) }) : null].filter(Boolean).join(', ');
    else if (live.fps > 0 && !live.active) sub = t('qm.frameGen.idle');
    else sub = t('motion.shown', { n: shownFps(asked, system.display.refreshHz, fps) });
  }
  return html`<${Choice} name="image.frameGen" sub=${sub} keys="frameGen" />
    ${isOn(asked) ? html`<${Choice} name="image.frameGenPriority" label=${t('qm.priority')} />` : html`<${Choice} name="display.smoothness" label=${t('qm.smoothness')} />`}
    ${isOn(asked) && system.gpu.vfg ? html`<${Choice} name="image.frameGenEngine" label=${t('qm.engine')} />` : null}`;
}

function Picture() {
  const stream = useApp((s) => s.stream);
  const comparing = !!(stream.compare && stream.compare.enabled);
  const up = stream.upscaler || {};
  const idle = up.active === false && /^(vsr|dlss|fsr|xess)/.test(up.id || '');
  return html`<${Choice} name="image.upscaler" label=${t('qm.upscaler')} sub=${idle ? t(up.id === 'vsr_driver' ? 'image.inactive.text' : 'hud.inactive') : up.label || null} />
    <${Amount} name="image.sharpen" label=${t('qm.sharpen')} />
    <${Choice} name="image.look" label=${t('qm.look')} keys="look" />
    <${Press} label=${t('qm.compare')} keys="compare" action=${t(comparing ? 'qm.stop' : 'qm.compareGo')} pressed=${comparing} onClick=${() => run('stream.compare', { enabled: !comparing, split: 0.5 })} />`;
}

function Sound() {
  const muted = useApp((s) => s.stream.audio.muted);
  // (moving the volume brings a cut sound back)
  return html`<${Amount} name="audio.volume" label=${t('qm.volume')} before=${() => muted && run('stream.mute', { muted: false }, { silent: true })} />
    <${Press} label=${t('qm.gameSound')} keys="mute" action=${t(muted ? 'qm.unmute' : 'qm.mute')} pressed=${muted} onClick=${() => run('stream.mute', { muted: !muted })} />`;
}

function Display({ lower, onClose }) {
  const [stream, profiles, consoles] = useApp((s) => [s.stream, s.profiles, s.consoles]);
  const cons = consoles.find((c) => c.id === stream.consoleId);
  const profile = profiles.find((p) => p.id === stream.profileId) || (cons ? profileOf(cons, profiles) : null);
  const options = profiles.map((p) => ({ value: p.id, label: p.name, sub: p.summary, badge: p.experimental ? t('common.experimental') : null, badgeTone: 'warn' }));
  return html`${lower ? html`<${Press} label=${t('qm.lower', { profile: lower.name })} sub=${t('qm.lowerSub')} action=${t('qm.lowerGo')} onClick=${() => { onClose(); restartStream(lower.id); }} />` : null}
    <${Choice} name="hud.mode" label="HUD" keys="hud" />
    <${Press} label=${t('qm.fullscreen')} keys="fullscreen" action=${t(stream.fullscreen ? 'qm.leaveIt' : 'qm.turnOn')} pressed=${stream.fullscreen} onClick=${() => windowAction('toggleFullscreen')} />
    <${Choice} name="image.scaling" label=${t('qm.framing')} />
    ${stream.via === 'card' ? null : html`<${Line} label=${t('qm.profile')} sub=${t('qm.profile.sub')}><${Pick} listed place="top-start" label=${t('qm.profile')} value=${profile ? profile.id : ''} options=${options} onChange=${(id) => switchProfile(profiles.find((p) => p.id === id))} /><//>`}`;
}

function TheConsole({ onClose, onType }) {
  const [stream, settings, consoles] = useApp((s) => [s.stream, s.settings, s.consoles]);
  const cons = consoles.find((c) => c.id === stream.consoleId);
  const xbox = isXbox(cons);
  const tap = (button) => () => run('stream.button', { button, action: 'tap' });
  const go = t('qm.pressIt');
  const take = async () => {
    if ((await run('stream.captureMouse', { enabled: true })).ok) onClose();
  };
  if (isCapture(cons)) return html`<${CardLines} cons=${cons} Line=${Line} Pick=${Pick} />`;
  return html`${xbox
      ? html`<${Press} label=${t('qm.pad.xbox')} action=${go} onClick=${tap('ps')} /><${Press} label=${t('qm.pad.view')} action=${go} onClick=${tap('share')} /><${Press} label=${t('qm.pad.menu')} action=${go} onClick=${tap('options')} />`
      : html`<${Press} label=${t('qm.pad.home')} action=${t('qm.show')} onClick=${() => run('stream.goHome')} /><${Press} label=${t('qm.pad.ps')} keys="psButton" action=${go} onClick=${tap('ps')} /><${Press} label=${t('qm.pad.create')} action=${go} onClick=${tap('share')} /><${Press} label=${t('qm.pad.options')} action=${go} onClick=${tap('options')} /><${Press} label=${t('qm.pad.touchpad')} action=${go} onClick=${tap('touchpad')} />`}
    ${settings['input.consoleKeyboard'] === true ? html`<${Press} label=${t('qm.text')} action=${t('qm.type')} onClick=${() => (stream.keyboard.open ? onType() : pushToast({ level: 'info', message: t('qm.textNeedsField') }))} />` : null}
    ${settings['mouse.mode'] !== 'off' ? html`<${Press} label=${t('qm.mouse')} keys="captureMouse" action=${t('qm.give')} onClick=${take} />` : null}
    <${Press} label=${t('qm.sleep')} action=${t('qm.sleepGo')} onClick=${sleepFlow} />`;
}

const THINGS = [
  { id: 'motion', icon: 'frames', panel: Motion },
  { id: 'image', icon: 'image', panel: Picture },
  { id: 'sound', icon: 'volume', panel: Sound },
  { id: 'display', icon: 'monitor', panel: Display },
  { id: 'console', icon: 'gamepad', panel: TheConsole },
];

// Opened again where it was left.
let lastThing = 'motion';

function Since({ at, via }) {
  const [, tick] = useState(0);
  useInterval(() => tick((n) => n + 1), 10000);
  return html`<span><${HealthChip} />${at ? html`<span>· ${fmtDuration((Date.now() - at) / 1000)}</span>` : null}${via === 'internet' ? html`<span>· ${t('hud.via.internet')}</span>` : null}</span>`;
}

/**
 * @param lower   the profile to fall back on while the connection struggles, or null
 * @param onType  the text the console waits for is wanted
 */
export function GameMenu({ onClose, lower, onType }) {
  const [name, startedAt, via, watching, settings] = useApp((s) => [(s.consoles.find((c) => c.id === s.stream.consoleId) || {}).name, s.stream.startedAt, s.stream.via, !!s.stream.watch.armed, s.settings]);
  const withKeys = (text, keys) => (settings[`hotkey.${keys}`] ? `${text} (${settings[`hotkey.${keys}`].replace(/\+/g, ' + ')})` : text);
  const [thing, setThing] = useState(lower ? 'display' : lastThing);
  const [left, setLeft] = useState(null);
  const ref = useRef(null);
  const panel = useRef(null);
  const mounted = useRef(true);
  const at = THINGS.findIndex((x) => x.id === thing);
  const Panel = THINGS[at].panel;

  const begin = () => {
    const first = panel.current && panel.current.querySelector('.pick-value:not(:disabled), .btn:not(:disabled), input:not(:disabled)');
    if (first) first.focus({ preventScroll: true });
  };
  // (before anything measures it: what is in a closed dialog has no size)
  useLayoutEffect(() => {
    const dialog = ref.current;
    dialog.showModal();
    modalOpened(dialog);
    return () => {
      mounted.current = false;
      modalClosing(dialog);
      if (dialog.open) dialog.close();
    };
  }, []);
  // enter: the first line of what is chosen is wanted, once it is there to be reached.
  const enter = useRef(true);
  const choose = (id, into = false) => {
    lastThing = id;
    enter.current = into;
    setThing(id);
    if (into && id === thing) begin();
  };
  const step = (dir) => () => choose(THINGS[(at + dir + THINGS.length) % THINGS.length].id, true);
  usePad('previous', step(-1));
  usePad('next', step(1));
  usePad('menu', onClose);
  useWinbar(true);

  // The lines stand above what they belong to, and never out of the window.
  useLayoutEffect(() => {
    const place = () => {
      const from = ref.current && ref.current.querySelector(`[data-thing="${thing}"]`);
      if (!from || !panel.current) return;
      const most = window.innerWidth - panel.current.offsetWidth - 24;
      setLeft(Math.max(16, Math.min(most, from.getBoundingClientRect().left)));
    };
    place();
    window.addEventListener('resize', place);
    return () => window.removeEventListener('resize', place);
  }, [thing]);
  useLayoutEffect(() => {
    if (!enter.current || left === null) return;
    enter.current = false;
    begin();
  }, [thing, left]);

  const watch = async () => {
    const res = await run('stream.watch', { enabled: !watching });
    // Set: the player is about to look elsewhere, the menu is in the way. (The host also
    // answers yes when it found nothing to watch, and says so: then the menu stays.)
    if (res.ok && !watching && getState().stream.watch.armed) onClose();
  };
  const capture = () => {
    onClose();
    run('stream.screenshot');
  };

  return html`<dialog
    ref=${ref}
    class="menu"
    aria-label=${t('qm.title')}
    onCancel=${(e) => {
      e.preventDefault();
      onClose();
    }}
    onClose=${() => {
      // Closed by the browser itself: the page follows.
      if (mounted.current && ref.current && !ref.current.open) onClose();
    }}
    onClick=${(e) => e.target === ref.current && onClose()}
  >
    <div class="menu-shade" />
    <div class="winbar" data-shown="true"><div class="winbar-in"><${WindowButtons} onClose=${leaveFlow} closeLabel=${t('stream.win.leave')} /></div></div>
    <div class="menu-who"><strong class="truncate">${name || t('qm.title')}</strong><${Since} at=${startedAt} via=${via} /></div>
    <section class="panel" ref=${panel} key=${thing} aria-label=${t(thing === 'console' && via === 'card' ? 'qm.card' : `qm.${thing}`)} style=${left === null ? 'visibility:hidden' : `left:${left}px`} data-region="lines">
      <${Panel} lower=${lower} onClose=${onClose} onType=${onType} />
    </section>
    <nav class="dock" aria-label=${t('qm.title')} data-region="dock">
      ${THINGS.map(
        (x) => html`<button type="button" key=${x.id} class="dock-it" data-thing=${x.id} aria-expanded=${x.id === thing ? 'true' : 'false'} data-first=${x.id === thing ? 'true' : null} onFocus=${() => steered() && x.id !== thing && choose(x.id)} onClick=${() => choose(x.id, inputMode() !== 'mouse')}><${Icon} name=${x.id === 'console' && via === 'card' ? 'usb' : x.icon} size=${27} /><span>${t(x.id === 'console' && via === 'card' ? 'qm.card' : `qm.${x.id}`)}</span></button>`,
      )}
      <i class="dock-sep" />
      <button type="button" class="dock-it" title=${withKeys(t('qm.screenshot'), 'screenshot')} onClick=${capture}><${Icon} name="camera" size=${27} /><span>${t('qm.screenshot')}</span></button>
      <button type="button" class="dock-it" aria-pressed=${watching ? 'true' : 'false'} title=${withKeys(t('qm.watchSub'), 'watch')} onClick=${watch}><${Icon} name="eye" size=${27} /><span>${t('qm.watch')}</span></button>
      <button type="button" class="dock-it dock-it--leave" title=${withKeys(t('qm.leave'), 'disconnect')} onClick=${leaveFlow}><${Icon} name="logout" size=${27} /><span>${t('qm.leave')}</span></button>
    </nav>
    <${Hints} list=${[['key:L1+R1', t('qm.hint.thing')], ['dpad', t('qm.hint.set')], ['pad-right', t('qm.hint.back')]]} />
  </dialog>`;
}
