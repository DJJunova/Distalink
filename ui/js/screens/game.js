// What lies over the game (phase "streaming", and "reconnecting" over the last picture). The
// program draws the game under the page: this view is transparent, lets the clicks through when
// nothing is open, and says when it shows nothing at all, so that the program can take the page
// out of the way (lib/overlay.js). The keyboard is the program's here: shortcuts arrive as "hotkey" events.
import { html, useEffect, useRef, useState, useEvent } from '../lib/preact.js';
import { on } from '../bridge.js';
import { useApp, setSession } from '../store.js';
import { t } from '../lib/i18n.js';
import { fmtPct, fmtTime } from '../lib/format.js';
import { onStats, troubleDuration } from '../lib/stats.js';
import { useTrack } from '../lib/stream-track.js';
import { pictureInfo } from '../lib/domain.js';
import { run, toggleHud, stopStream, restartStream, windowAction } from '../lib/actions.js';
import { dialogStore, closeDialog } from '../lib/dialogs.js';
import { useStoreValue } from '../lib/mini-store.js';
import { comboFromEvent, sameCombo } from '../lib/hotkeys.js';
import { keepShown, showFor, setPointer } from '../lib/overlay.js';
import { usePad } from '../lib/nav.js';
import { Button, Spinner, Kbd } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Modal } from '../components/modal.js';
import { WindowButtons, useWinbar } from '../components/top.js';
import { Hud } from '../components/hud.js';
import { GameMenu, leaveFlow } from '../components/game-menu.js';

function lowerProfileFor(profiles, currentId) {
  const current = profiles.find((p) => p.id === currentId);
  const res = current ? Number(current.values['video.resolution']) : 1080;
  const pickBy = (id) => profiles.find((p) => p.id === id && Number(p.values['video.resolution']) < res);
  return pickBy('stability') || pickBy('away') || null;
}

/** Tracks whether the link has been struggling for a few seconds (no re-render otherwise). */
function useTrouble() {
  const [trouble, setTrouble] = useState(false);
  const ref = useRef(false);
  useEffect(
    () =>
      onStats(() => {
        const now = troubleDuration() > 3000;
        if (now !== ref.current) {
          ref.current = now;
          setTrouble(now);
        }
      }),
    [],
  );
  return trouble;
}

/**
 * Loss above the warning level ("hud.lossWarnPct", 0 = never): the loss to show, in whole
 * percent, or 0. Held three seconds so that it does not flicker, and drawn again only when the
 * figure shown changes.
 */
function useLossWarning(threshold) {
  const [shown, setShown] = useState(0);
  const ref = useRef({ shown: 0, until: 0 });
  useEffect(() => {
    ref.current = { shown: 0, until: 0 };
    setShown(0);
    if (!threshold) return undefined;
    return onStats((s) => {
      const now = Date.now();
      const pct = Number(s && s.lossPct) || 0;
      if (pct >= threshold) ref.current.until = now + 3000;
      const next = now < ref.current.until ? (pct >= threshold ? Math.max(1, Math.round(pct)) : ref.current.shown) : 0;
      if (next !== ref.current.shown) {
        ref.current.shown = next;
        setShown(next);
      }
    });
  }, [threshold]);
  return shown;
}

/**
 * The game's vibrations shown at the edges of the picture ("input.visualRumble"): the heavy
 * motor on the left, the light one on the right. The host says when there is something to
 * show ("stream.rumble" events, levels from 0 to 1); they are patched straight into the
 * styles, so nothing re-renders while playing.
 */
function RumbleGlow({ strength }) {
  const ref = useRef(null);
  useEffect(() => () => keepShown('rumble', false), []);
  useEffect(() => {
    const el = ref.current;
    const gain = Math.max(0.25, Math.min(2, (Number(strength) || 100) / 100));
    // A light vibration is a small number: the square root brings it into sight.
    const shown = (level) => {
      const v = Math.max(0, Math.min(1, Number(level) || 0));
      return v > 0 ? Math.min(1, Math.sqrt(v) * gain).toFixed(3) : '0';
    };
    const apply = (data) => {
      const there = !!data && (data.left > 0 || data.right > 0);
      if (!there) showFor(1500); // (the page is not taken away between two of them)
      keepShown('rumble', there);
      el.style.setProperty('--rumble-l', shown(data && data.left));
      el.style.setProperty('--rumble-r', shown(data && data.right));
    };
    apply(null);
    return on('stream.rumble', apply);
  }, [strength]);
  return html`<div class="rumble" ref=${ref} aria-hidden="true"><i data-side="left" /><i data-side="right" /></div>`;
}

/**
 * The window's own buttons over the picture, as on the main window: minimise, maximise or
 * restore, and a cross that leaves the stream and brings the main window back. They appear when
 * the pointer reaches the top of the picture, or stay ("display.streamButtons"), in a strip that
 * moves the window.
 */
function WindowBar({ always, fullscreen }) {
  const [near, setNear] = useState(false);
  const over = useRef(false);
  const timer = useRef(0);
  const hideSoon = (ms) => {
    clearTimeout(timer.current);
    timer.current = setTimeout(() => {
      if (!over.current) setNear(false);
    }, ms);
  };
  useEffect(() => {
    const onMove = (e) => {
      // The top of the picture: about a tenth of it, never less than the strip itself.
      if (e.clientY > Math.max(64, window.innerHeight * 0.1)) return;
      setNear(true);
      hideSoon(3000);
    };
    // The strip that moves the window belongs to the window's frame: no pointer event comes
    // from it, so the buttons go away a moment after the last one seen.
    const onOut = () => hideSoon(1500);
    window.addEventListener('pointermove', onMove, { passive: true });
    document.documentElement.addEventListener('pointerleave', onOut);
    return () => {
      clearTimeout(timer.current);
      window.removeEventListener('pointermove', onMove);
      document.documentElement.removeEventListener('pointerleave', onOut);
    };
  }, []);
  const shown = near || always;
  useWinbar(shown);
  useEffect(() => {
    keepShown('winbar', shown);
    return () => keepShown('winbar', false);
  }, [shown]);
  return html`<div
    class="winbar"
    data-shown=${shown ? 'true' : null}
    data-movable=${fullscreen ? null : 'true'}
    onMouseDown=${(e) => e.preventDefault() /* a click here must not take the keyboard away from the game */}
    onPointerEnter=${() => {
      over.current = true;
    }}
    onPointerLeave=${() => {
      over.current = false;
      hideSoon(1500);
    }}
  ><div class="winbar-in"><${WindowButtons} passive onClose=${leaveFlow} closeLabel=${t('stream.win.leave')} /></div></div>`;
}

const Sign = ({ icon, tone, children }) => html`<span class=${`sign${tone ? ` sign--${tone}` : ''}`} role="status">${icon ? html`<${Icon} name=${icon} size=${19} />` : null}${children}</span>`;

/** What the lookout is doing, or what it last saw ("stream.watch"). */
function watchSign(watch) {
  if (watch && watch.armed) {
    const what = ['rumble', 'picture', 'sound'].filter((k) => watch.watching && watch.watching[k]).map((k) => t(`stream.watch.${k}`));
    return html`<${Sign} key="watch" icon="eye" tone="ok">${what.length ? t('stream.watch.armedDetail', { what: what.join(', ') }) : t('stream.watch.armed')}<//>`;
  }
  if (watch && watch.fired && watch.fired.reason) return html`<${Sign} key="watch" icon="eye" tone="warn">${t(`stream.watch.fired.${watch.fired.reason}`, { time: fmtTime(watch.fired.at) })}<//>`;
  return null;
}

function Unstable({ mode, lower, onDismiss }) {
  const offered = mode === 'ask' && lower;
  return html`<div class="ask" role="status">
    <${Icon} name="alert" size=${24} />
    <div><strong>${t('stream.unstable.title')}</strong><p>${mode === 'auto' ? t('stream.unstable.auto') : offered ? t('stream.unstable.ask') : t('stream.unstable.off')}</p></div>
    ${offered ? html`<${Button} variant="solid" onClick=${() => restartStream(lower.id)}>${t('stream.unstable.lower', { profile: lower.name })}<//>` : null}
    <button type="button" class="top-btn" aria-label=${t('common.dismiss')} title=${t('common.dismiss')} onClick=${onDismiss}><${Icon} name="close" size=${18} /></button>
  </div>`;
}

function ConsoleKeyboard({ text, onHide }) {
  const [draft, setDraft] = useState(text || '');
  const timer = useRef(0);
  const sent = useRef(text || '');
  // Keep the console in step while typing, without one command per key press.
  const push = (value) => {
    clearTimeout(timer.current);
    timer.current = setTimeout(() => {
      if (value === sent.current) return;
      sent.current = value;
      run('stream.keyboard', { action: 'set', text: value }, { silent: true });
    }, 180);
  };
  useEffect(() => () => clearTimeout(timer.current), []);
  const accept = async (e) => {
    if (e) e.preventDefault();
    clearTimeout(timer.current);
    if (draft !== sent.current) {
      sent.current = draft;
      await run('stream.keyboard', { action: 'set', text: draft });
    }
    run('stream.keyboard', { action: 'accept' });
  };
  const reject = () => {
    clearTimeout(timer.current);
    run('stream.keyboard', { action: 'reject' });
  };
  return html`<${Modal} title=${t('stream.keyboard.title')} subtitle=${t('stream.keyboard.text')} onClose=${reject}>
    <form class="stack stack--loose" onSubmit=${accept}>
      <input class="input" type="text" autofocus autocomplete="off" spellcheck=${false} maxlength="500" aria-label=${t('stream.keyboard.field')} placeholder=${t('stream.keyboard.placeholder')} value=${draft}
        onInput=${(e) => {
          setDraft(e.target.value);
          push(e.target.value);
        }}
      />
      <div class="modal-foot">
        <${Button} variant="ghost" onClick=${onHide}>${t('stream.keyboard.usePad')}<//>
        <${Button} onClick=${reject}>${t('common.cancel')}<//>
        <${Button} variant="primary" type="submit" icon="check">${t('stream.keyboard.send')}<//>
      </div>
    </form>
  <//>`;
}

/** The game may come back at any moment, and its player goes on pressing: only a button held ends the session. */
function Reconnecting({ stream, attempts, max, pads }) {
  const shown = stream.reconnect ? stream.reconnect.attempt : attempts;
  const total = stream.reconnect ? stream.reconnect.max : max;
  return html`<div class="back" role="alertdialog" aria-label=${t('phase.reconnecting')}>
    <${Spinner} large />
    <h2 class="display">${t(stream.via === 'card' ? 'cards.waiting.title' : 'connect.reconnecting.title')}</h2>
    <p>${stream.via === 'card' ? t('cards.waiting.text') : shown > 0 && total > 0 ? t('connect.reconnecting.attempt', { n: shown, max: total }) : t('connect.reconnecting.text')}</p>
    <${Button} data-skip onClick=${() => stopStream(false)}>${t('stream.stopSession')}<//>
    ${pads ? html`<p class="hold muted small"><${Icon} name="pad-right" size=${20} />${t('stream.holdToStop')}</p>` : null}
  </div>`;
}

export function Game() {
  const [stream, settings, profiles, system, pads] = useApp((s) => [s.stream, s.settings, s.profiles, s.system, s.controllers.length > 0]);
  const track = useTrack();
  const [menuOpen, setMenuOpen] = useState(false);
  const [kbHidden, setKbHidden] = useState(false);
  const [askOff, setAskOff] = useState(false);
  const [hint, setHint] = useState(true);
  const trouble = useTrouble();
  const dialogs = useStoreValue(dialogStore);
  const loss = useLossWarning(Number(settings['hud.lossWarnPct']) || 0);
  const guard = useRef({ toggle: 0, escape: 0 });

  const picture = pictureInfo({ settings, system, stream });
  const streaming = stream.phase === 'streaming';
  const kbOpen = streaming && stream.keyboard.open && !kbHidden;
  const panel = menuOpen || kbOpen || !streaming;
  const card = stream.via === 'card';
  const lower = card ? null : lowerProfileFor(profiles, stream.profileId);
  const hudMode = settings['hud.mode'];
  const fallback = settings['net.qualityFallback'];
  const menuKey = settings['hotkey.quickMenu'];

  // Tell the app (and through it the host) when the page needs the keyboard and clicks.
  useEffect(() => {
    setSession({ streamPanel: panel });
  }, [panel]);
  useEffect(() => () => setSession({ streamPanel: false }), []);

  useEffect(() => {
    if (!stream.keyboard.open) setKbHidden(false);
  }, [stream.keyboard.open]);
  useEffect(() => {
    if (!trouble) setAskOff(false);
  }, [trouble]);
  // The menu belongs to a picture that is there: a reconnection closes it, and it does
  // not come back by itself afterwards.
  useEffect(() => {
    if (!streaming) setMenuOpen(false);
  }, [streaming]);
  useEffect(() => {
    const id = setTimeout(() => setHint(false), 6000);
    return () => clearTimeout(id);
  }, []);
  usePad('back', (again) => {
    if (again) stopStream(false);
  }, !streaming);

  const toggleMenu = () => {
    if (!streaming) return;
    const now = performance.now();
    if (now - guard.current.toggle < 250) return;
    guard.current.toggle = now;
    setHint(false);
    setMenuOpen((open) => !open);
  };
  const escape = () => {
    const now = performance.now();
    if (now - guard.current.escape < 300) return;
    guard.current.escape = now;
    const open = dialogStore.get();
    if (open.length) closeDialog(open[open.length - 1].id, null);
    else if (menuOpen) setMenuOpen(false);
  };

  // Shortcuts come from the host.
  const handlers = useRef({});
  handlers.current = { toggleMenu, escape };
  useEffect(
    () =>
      on('hotkey', (data) => {
        const action = data && data.action;
        // (the page is there before what was asked is drawn)
        showFor(800);
        if (action === 'quickMenu') handlers.current.toggleMenu();
        else if (action === 'hud') toggleHud();
        else if (action === 'escape') handlers.current.escape();
      }),
    [],
  );

  // While a panel is open the page has the keyboard. Native <dialog>s close themselves
  // on Escape; we only note it so a duplicate "hotkey escape" is ignored, and we let the
  // menu's shortcut close the menu it opened.
  useEvent(
    'keydown',
    (e) => {
      if (!panel) return;
      if (e.key === 'Escape') {
        guard.current.escape = performance.now();
        return;
      }
      // Alone, a key that moves in a text field, a slider or a list (Home, End...) belongs to
      // it there, as the host has it: only a combination with Ctrl, Alt or Win, or a function
      // key, is the shortcut when it lands on one of them.
      const inField = e.target && e.target.closest && e.target.closest('input, textarea, [contenteditable], [popover]');
      if (inField && !e.ctrlKey && !e.altKey && !e.metaKey && !/^F\d{1,2}$/.test(e.key)) return;
      const combo = comboFromEvent(e);
      if (combo && sameCombo(combo, menuKey)) {
        e.preventDefault();
        // (a shortcut held down repeats: it opened the menu, it must not close it again)
        if (!e.repeat) toggleMenu();
      }
    },
    window,
    true,
  );

  // Double-click on the picture: fullscreen on / off ("display.fullscreenDoubleClick").
  // Not while a panel is open, nor on what sits over the picture.
  const dblFullscreen = settings['display.fullscreenDoubleClick'] !== false;
  useEvent(
    'dblclick',
    (e) => {
      if (!dblFullscreen || panel) return;
      if (e.target && e.target.closest && e.target.closest('button, a, input, dialog, .ask, .winbar')) return;
      windowAction('toggleFullscreen');
    },
    window,
  );
  // (the first of the two brought the page back, when it was out of the way: this is the other one)
  useEffect(() => {
    let first = 0;
    const off = on('pointer', (e) => {
      first = e && e.pressed ? performance.now() : 0;
    });
    const second = (e) => {
      if (!first || e.button !== 0) return;
      const both = performance.now() - first < 500;
      first = 0;
      if (both && e.target.closest && !e.target.closest('button, a, input, dialog, .ask, .winbar')) e.target.dispatchEvent(new MouseEvent('dblclick', { bubbles: true }));
    };
    window.addEventListener('pointerdown', second);
    return () => {
      off();
      window.removeEventListener('pointerdown', second);
    };
  }, []);

  // The pointer over the picture: it brings the page back (what is at the top appears as it
  // comes near), and goes away when it rests ("display.hideCursorSec"; 0 = never).
  const hideSec = Number(settings['display.hideCursorSec']) || 0;
  useEffect(() => {
    const root = document.documentElement;
    if (panel) return undefined;
    let timer = 0;
    let last = 0;
    const hide = () => {
      root.dataset.cursor = 'hidden';
      setPointer(false);
    };
    const moved = () => {
      const now = performance.now();
      if (root.dataset.cursor) {
        delete root.dataset.cursor;
        setPointer(true);
      } else if (now - last < 250) return;
      last = now;
      showFor(1500);
      clearTimeout(timer);
      if (hideSec) timer = setTimeout(hide, hideSec * 1000);
    };
    moved();
    const off = on('pointer', moved);
    window.addEventListener('pointermove', moved, { passive: true });
    window.addEventListener('pointerdown', moved, { passive: true });
    return () => {
      off();
      clearTimeout(timer);
      window.removeEventListener('pointermove', moved);
      window.removeEventListener('pointerdown', moved);
      delete root.dataset.cursor;
      setPointer(true);
    };
  }, [hideSec, panel]);

  const asking = streaming && !card && trouble && !askOff && !menuOpen;
  const chord = settings['input.menuChord'];
  const signs = [];
  if (stream.audio.muted) signs.push(html`<${Sign} key="mute" icon="volume-off">${t('qm.volumeMuted')}<//>`);
  if (streaming && loss > 0) signs.push(html`<${Sign} key="loss" icon=${card ? 'alert' : 'wifi'} tone="warn">${t(card ? 'cards.lossWarning' : 'stream.lossWarning', { v: fmtPct(loss) })}<//>`);
  if (picture.inactive) signs.push(html`<${Sign} key="vsr" icon="alert" tone="warn">${t('stream.upscalerInactive', { method: picture.method })}<//>`);
  if (stream.compare && stream.compare.enabled) signs.push(html`<${Sign} key="cmp" icon="compare">${t('stream.compareOn')}<//>`);
  if (stream.mouseCaptured) signs.push(html`<${Sign} key="mouse" icon="mouse">${t('stream.mouseCaptured', { key: settings['hotkey.captureMouse'] })}<//>`);
  signs.push(watchSign(stream.watch));
  if (streaming && hint && !menuOpen && !asking && (menuKey || (pads && chord !== 'off'))) {
    signs.push(html`<${Sign} key="hint">${menuKey ? html`<${Kbd} combo=${menuKey} />` : null}${pads && chord !== 'off' ? html`<b class="key">${t(`qm.chord.${chord}`)}</b>` : null}${t('stream.hint')}<//>`);
  }
  const shownSigns = signs.filter(Boolean);
  const noVideo = streaming && stream.media && stream.media.video === false;
  const something = panel || asking || shownSigns.length > 0 || noVideo;
  useEffect(() => {
    keepShown('signs', something);
  }, [something]);
  useEffect(() => () => keepShown('signs', false), []);

  // The window's buttons: not under the menu (it has its own), nor while the game has the mouse
  // (they could not be clicked).
  const barOn = !menuOpen && !kbOpen && !stream.mouseCaptured && dialogs.length === 0;
  return html`<div class="game">
    ${streaming && settings['input.visualRumble'] !== 'off' ? html`<${RumbleGlow} strength=${settings['input.visualRumbleStrength']} />` : null}
    ${barOn ? html`<${WindowBar} always=${settings['display.streamButtons'] === 'always'} fullscreen=${stream.fullscreen === true} />` : null}
    ${noVideo
      ? html`<div class="back" role="status"><${Icon} name=${stream.media.audio !== false ? 'volume' : 'gamepad'} size=${36} /><h2 class="display">${t(stream.media.audio !== false ? 'stream.noVideo.title' : 'stream.noMedia.title')}</h2><p>${t(stream.media.audio !== false ? 'stream.noVideo.text' : 'stream.noMedia.text')}</p></div>`
      : null}
    ${streaming && hudMode !== 'off' ? html`<${Hud} mode=${hudMode} position=${settings['hud.position']} warnOnly=${settings['hud.warnOnly'] === true} stream=${stream} />` : null}
    ${shownSigns.length ? html`<div class="signs" data-low=${asking ? 'true' : null}>${shownSigns}</div>` : null}
    ${asking ? html`<${Unstable} mode=${fallback} lower=${lower} onDismiss=${() => setAskOff(true)} />` : null}
    ${menuOpen && streaming
      ? html`<${GameMenu}
          onClose=${() => setMenuOpen(false)}
          lower=${trouble && fallback !== 'off' ? lower : null}
          onType=${() => {
            setKbHidden(false);
            setMenuOpen(false);
          }}
        />`
      : null}
    ${kbOpen && !menuOpen ? html`<${ConsoleKeyboard} text=${stream.keyboard.text} onHide=${() => setKbHidden(true)} />` : null}
    ${streaming ? null : html`<${Reconnecting} stream=${stream} attempts=${track.attempts} max=${Number(settings['net.reconnectAttempts']) || 0} pads=${pads} />`}
  </div>`;
}
