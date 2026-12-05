// In-game layer (phase "streaming", and "reconnecting" over the last frame).
// The native host draws the video underneath the page: this view is fully transparent,
// lets pointer events through when nothing is open, and stays as light as possible.
// The host owns the keyboard here: shortcuts arrive as "hotkey" events, and the page only
// receives keys while it has declared an interactive overlay (see lib/overlay.js).
import { html, useEffect, useRef, useState, useEvent } from '../lib/preact.js';
import { on, isMock } from '../bridge.js';
import { useApp, useSession, setSession } from '../store.js';
import { t } from '../lib/i18n.js';
import { fmtPct, fmtTime } from '../lib/format.js';
import { onStats, troubleDuration } from '../lib/stats.js';
import { useTrack } from '../lib/stream-track.js';
import { pictureInfo } from '../lib/domain.js';
import { run, toggleHud, stopStream, restartStream, windowAction } from '../lib/actions.js';
import { dialogStore, closeDialog } from '../lib/dialogs.js';
import { useStoreValue } from '../lib/mini-store.js';
import { comboFromEvent, sameCombo } from '../lib/hotkeys.js';
import { Button, Spinner, Kbd } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Modal } from '../components/modal.js';
import { StreamHud } from './stream-hud.js';
import { QuickMenu, StreamWindowButtons, disconnectFlow } from './stream-menu.js';

// ------------------------------------------------------------------ mock video
/** Preview only: a still scene behind the overlay so legibility can be judged. */
function MockScene({ bright }) {
  const c = bright
    ? { sky: '#BFD9F2', sun: '#FFF3C4', far: '#8FB3D9', near: '#6F9AC7', ground: '#DDE9C8', road: '#C9D6B0' }
    : { sky: '#18263A', sun: '#E9C98A', far: '#22344D', near: '#162438', ground: '#0E1826', road: '#1B2B42' };
  return html`<div class="mock-scene" aria-hidden="true">
    <svg viewBox="0 0 1440 810" preserveAspectRatio="xMidYMid slice">
      <rect width="1440" height="810" fill=${c.sky} />
      <circle cx="1010" cy="300" r="88" fill=${c.sun} />
      <polygon points="0,470 180,380 330,440 520,330 700,430 880,360 1060,440 1240,350 1440,430 1440,810 0,810" fill=${c.far} />
      <polygon points="0,560 220,470 420,540 640,450 860,550 1080,480 1300,560 1440,520 1440,810 0,810" fill=${c.near} />
      <rect y="620" width="1440" height="190" fill=${c.ground} />
      <polygon points="610,810 790,810 728,620 702,620" fill=${c.road} />
    </svg>
    <span class="mock-caption">${t('stream.mockCaption')}</span>
  </div>`;
}

// ------------------------------------------------------------------ small pieces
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
 * Loss above the warning level ("hud.lossWarnPct", 0 = never): returns the loss to show, in
 * whole percent, or 0. Held three seconds so the badge does not flicker, and re-rendered
 * only when the figure shown changes.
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
 *
 * @param strength  "input.visualRumbleStrength", in percent
 */
function RumbleGlow({ strength }) {
  const ref = useRef(null);
  useEffect(() => {
    const el = ref.current;
    if (!el) return undefined;
    const gain = Math.max(0.25, Math.min(2, (Number(strength) || 100) / 100));
    // A light vibration is a small number: the square root brings it into sight.
    const shown = (level) => {
      const v = Math.max(0, Math.min(1, Number(level) || 0));
      return v > 0 ? Math.min(1, Math.sqrt(v) * gain).toFixed(3) : '0';
    };
    const apply = (data) => {
      el.style.setProperty('--rumble-l', shown(data && data.left));
      el.style.setProperty('--rumble-r', shown(data && data.right));
    };
    apply(null);
    return on('stream.rumble', apply);
  }, [strength]);
  return html`<div class="stream-rumble" ref=${ref} aria-hidden="true"><i data-side="left" /><i data-side="right" /></div>`;
}

/** What the lookout is doing, or what it last saw ("stream.watch"), as badges. */
function watchBadges(watch) {
  if (!watch) return [];
  if (watch.armed) {
    const what = ['rumble', 'picture', 'sound'].filter((k) => watch.watching && watch.watching[k]).map((k) => t(`stream.watch.${k}`));
    return [
      html`<span class="stream-badge stream-badge--watch" key="watch" role="status">
        <${Icon} name="eye" size=${14} />${what.length ? t('stream.watch.armedDetail', { what: what.join(', ') }) : t('stream.watch.armed')}
      </span>`,
    ];
  }
  if (watch.fired && watch.fired.reason) {
    return [
      html`<span class="stream-badge stream-badge--fired" key="watch" role="status">
        <${Icon} name="eye" size=${14} />${t(`stream.watch.fired.${watch.fired.reason}`, { time: fmtTime(watch.fired.at) })}
      </span>`,
    ];
  }
  return [];
}

/** A session started without the picture ("session.media"): say so instead of an empty screen. */
function NoVideoCard({ media }) {
  const sound = media.audio !== false;
  return html`<div class="stream-novideo">
    <div class="stream-card" role="status">
      <${Icon} name=${sound ? 'volume' : 'gamepad'} size=${36} />
      <h2 class="display">${sound ? t('stream.noVideo.title') : t('stream.noMedia.title')}</h2>
      <p class="pretty">${sound ? t('stream.noVideo.text') : t('stream.noMedia.text')}</p>
    </div>
  </div>`;
}

/**
 * The window's own buttons over the picture, as on the main window: minimise, maximise or
 * restore, and a cross that leaves the stream and brings the main window back. With them, a
 * strip that moves the window (it carries the console's name). Everything appears when the
 * pointer reaches the top of the picture; the buttons can also stay ("display.streamButtons").
 *
 * @param always      the buttons stay visible
 * @param fullscreen  the picture fills the screen: the middle button leaves that mode, and
 *                    there is no window to move
 * @param maximized   the window is maximised
 * @param title       what the strip shows (the console's name)
 * @param onLeave     the cross
 * @param onShown     (what is visible: "" | "buttons" | "bar") => void, for the layout
 */
function StreamWindowBar({ always, fullscreen, maximized, title, onLeave, onShown }) {
  const [near, setNear] = useState(false);
  const over = useRef(false);
  const timer = useRef(0);

  useEffect(() => {
    const hideSoon = (ms) => {
      clearTimeout(timer.current);
      timer.current = setTimeout(() => {
        if (!over.current) setNear(false);
      }, ms);
    };
    const onMove = (e) => {
      // The top of the picture: about a tenth of it, never less than the bar itself.
      const zone = Math.max(64, window.innerHeight * 0.1);
      if (e.clientY > zone) return;
      setNear(true);
      hideSoon(3000);
    };
    // The strip that moves the window belongs to the window frame: no pointer event comes
    // from it, so the bar goes away a moment after the last one seen.
    const onOut = () => hideSoon(1500);
    window.addEventListener('pointermove', onMove, { passive: true });
    document.documentElement.addEventListener('pointerleave', onOut);
    return () => {
      clearTimeout(timer.current);
      window.removeEventListener('pointermove', onMove);
      document.documentElement.removeEventListener('pointerleave', onOut);
    };
  }, []);

  const shown = near ? 'bar' : always ? 'buttons' : '';
  useEffect(() => {
    onShown(shown);
  }, [shown]);
  useEffect(() => () => onShown(''), []);

  return html`<div
    class="stream-winbar"
    data-shown=${shown || null}
    data-movable=${fullscreen ? null : 'true'}
    onMouseDown=${(e) => e.preventDefault() /* a click here must not take the keyboard away from the game */}
    onPointerEnter=${() => {
      over.current = true;
    }}
    onPointerLeave=${() => {
      over.current = false;
      clearTimeout(timer.current);
      timer.current = setTimeout(() => setNear(false), 1500);
    }}
  >
    <div class="stream-winbar-grip" aria-hidden="true"><${Icon} name="console" size=${16} /><span>${title}</span></div>
    <${StreamWindowButtons} fullscreen=${fullscreen} maximized=${maximized} onLeave=${onLeave} passive />
  </div>`;
}

function UnstableBanner({ mode, lowerProfile, onDismiss, side }) {
  return html`<div class="stream-banner" data-side=${side} role="status">
    <${Icon} name="alert" size=${20} />
    <div class="grow">
      <strong>${t('stream.unstable.title')}</strong>
      <span class="stream-banner-sub">
        ${mode === 'auto' ? t('stream.unstable.auto') : mode === 'ask' && lowerProfile ? t('stream.unstable.ask') : t('stream.unstable.off')}
      </span>
    </div>
    ${mode === 'ask' && lowerProfile
      ? html`<${Button} variant="solid" onClick=${() => restartStream(lowerProfile.id)}>${t('stream.unstable.lower', { profile: lowerProfile.name })}<//>`
      : null}
    <button type="button" class="btn btn--icon btn--ghost" aria-label=${t('common.dismiss')} title=${t('common.dismiss')} onClick=${onDismiss}><${Icon} name="close" size=${16} /></button>
  </div>`;
}

function ConsoleKeyboardDialog({ text, onHide }) {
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
  return html`<${Modal} title=${t('stream.keyboard.title')} subtitle=${t('stream.keyboard.text')} icon="keyboard" onClose=${reject} class="modal--stream">
    <form class="stack stack--loose" onSubmit=${accept}>
      <input
        class="input"
        type="text"
        autofocus
        autocomplete="off"
        spellcheck=${false}
        maxlength="500"
        aria-label=${t('stream.keyboard.field')}
        placeholder=${t('stream.keyboard.placeholder')}
        value=${draft}
        onInput=${(e) => {
          setDraft(e.target.value);
          push(e.target.value);
        }}
      />
      <div class="modal-foot" style="padding:0">
        <${Button} variant="ghost" onClick=${onHide}>${t('stream.keyboard.usePad')}<//>
        <${Button} onClick=${reject}>${t('common.cancel')}<//>
        <${Button} variant="primary" type="submit" icon="check">${t('stream.keyboard.send')}<//>
      </div>
    </form>
  <//>`;
}

function ReconnectCard({ stream, attempts, max }) {
  const shown = stream.reconnect ? stream.reconnect.attempt : attempts;
  const total = stream.reconnect ? stream.reconnect.max : max;
  return html`<div class="stream-center">
    <div class="stream-card" role="alertdialog" aria-label=${t('phase.reconnecting')}>
      <${Spinner} large />
      <h2 class="display">${t('connect.reconnecting.title')}</h2>
      <p>${shown > 0 && total > 0 ? t('connect.reconnecting.attempt', { n: shown, max: total }) : t('connect.reconnecting.text')}</p>
      <${Button} variant="outline" autofocus onClick=${() => stopStream(false)}>${t('stream.stopSession')}<//>
    </div>
  </div>`;
}

// ------------------------------------------------------------------ the view
export function StreamView() {
  const [stream, settings, profiles, system, consoles, app] = useApp((s) => [s.stream, s.settings, s.profiles, s.system, s.consoles, s.app]);
  const mockBright = useSession((s) => s.mockBright === true);
  const picture = pictureInfo({ settings, system, stream });
  const track = useTrack();
  const [menuOpen, setMenuOpen] = useState(false);
  const [kbHidden, setKbHidden] = useState(false);
  const [bannerOff, setBannerOff] = useState(false);
  const [hint, setHint] = useState(true);
  const [winbar, setWinbar] = useState('');
  const trouble = useTrouble();
  const dialogs = useStoreValue(dialogStore);
  const lossShown = useLossWarning(Number(settings['hud.lossWarnPct']) || 0);
  const guard = useRef({ toggle: 0, escape: 0 });

  const streaming = stream.phase === 'streaming';
  // The host says whether the comparison is on: its shortcut switches it too.
  const compare = !!(stream.compare && stream.compare.enabled);
  const kbOpen = streaming && stream.keyboard.open && !kbHidden;
  const panel = menuOpen || kbOpen || !streaming;
  const lowerProfile = lowerProfileFor(profiles, stream.profileId);
  const hudMode = settings['hud.mode'];
  const fallback = settings['net.qualityFallback'];
  const menuKey = settings['hotkey.quickMenu'];

  // Tell the app (and through it the host) when the page needs the keyboard and clicks.
  useEffect(() => {
    setSession({ streamPanel: panel });
  }, [panel]);
  useEffect(() => () => setSession({ streamPanel: false }), []);

  // Lets the stylesheet keep toasts away from the statistics corner.
  const hudPos = hudMode === 'off' ? 'off' : String(settings['hud.position']);
  useEffect(() => {
    document.documentElement.dataset.hudPos = hudPos;
    return () => {
      delete document.documentElement.dataset.hudPos;
    };
  }, [hudPos]);

  useEffect(() => {
    if (!stream.keyboard.open) setKbHidden(false);
  }, [stream.keyboard.open]);
  useEffect(() => {
    if (!trouble) setBannerOff(false);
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
    const dialogs = dialogStore.get();
    if (dialogs.length) closeDialog(dialogs[dialogs.length - 1].id, null);
    else if (menuOpen) setMenuOpen(false);
  };

  // Shortcuts come from the host.
  const handlers = useRef({});
  handlers.current = { toggleMenu, escape };
  useEffect(
    () =>
      on('hotkey', (data) => {
        const action = data && data.action;
        if (action === 'quickMenu') handlers.current.toggleMenu();
        else if (action === 'hud') toggleHud();
        else if (action === 'escape') handlers.current.escape();
      }),
    [],
  );

  // While a panel is open the page has the keyboard. Native <dialog>s close themselves
  // on Escape; we only note it so a duplicate "hotkey escape" is ignored, and we let the
  // quick-menu shortcut close the menu it opened.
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
      if (e.target && e.target.closest && e.target.closest('button, a, input, dialog, .hud, .stream-banner, .stream-badges, .stream-winbar')) return;
      windowAction('toggleFullscreen');
    },
    window,
  );

  // Hide the idle pointer over the video ("display.hideCursorSec"; 0 = never).
  const hideSec = Number(settings['display.hideCursorSec']) || 0;
  useEffect(() => {
    const root = document.documentElement;
    if (!hideSec || panel) {
      delete root.dataset.cursor;
      return undefined;
    }
    let timer = 0;
    let last = 0;
    const arm = () => {
      clearTimeout(timer);
      timer = setTimeout(() => {
        root.dataset.cursor = 'hidden';
      }, hideSec * 1000);
    };
    const onMove = () => {
      const now = performance.now();
      if (root.dataset.cursor) delete root.dataset.cursor;
      if (now - last < 250) return;
      last = now;
      arm();
    };
    arm();
    window.addEventListener('pointermove', onMove, { passive: true });
    window.addEventListener('pointerdown', onMove, { passive: true });
    return () => {
      clearTimeout(timer);
      window.removeEventListener('pointermove', onMove);
      window.removeEventListener('pointerdown', onMove);
      delete root.dataset.cursor;
    };
  }, [hideSec, panel]);

  const bannerShown = streaming && trouble && !bannerOff && !menuOpen;
  const badges = [];
  if (stream.audio.muted) badges.push(html`<span class="stream-badge" key="mute"><${Icon} name="volume-off" size=${14} />${t('qm.volumeMuted')}</span>`);
  if (streaming && lossShown > 0) badges.push(html`<span class="stream-badge stream-badge--warn" key="loss" role="status"><${Icon} name="wifi" size=${14} />${t('stream.lossWarning', { v: fmtPct(lossShown) })}</span>`);
  if (picture.inactive) badges.push(html`<span class="stream-badge stream-badge--warn" key="vsr"><${Icon} name="alert" size=${14} />${t('stream.upscalerInactive', { method: picture.method })}</span>`);
  if (compare) badges.push(html`<span class="stream-badge" key="cmp"><${Icon} name="compare" size=${14} />${t('stream.compareOn')}</span>`);
  if (stream.mouseCaptured) badges.push(html`<span class="stream-badge" key="mouse"><${Icon} name="mouse" size=${14} />${t('stream.mouseCaptured', { key: settings['hotkey.captureMouse'] })}</span>`);
  badges.push(...watchBadges(stream.watch));

  // The window's buttons: not under the quick menu, nor while the game has the mouse
  // (they could not be clicked).
  const cons = consoles.find((c) => c.id === stream.consoleId);
  const winbarOn = !menuOpen && !kbOpen && !stream.mouseCaptured && dialogs.length === 0;

  return html`<div class="stream" data-panel=${panel ? 'true' : 'false'} data-winbar=${winbarOn && winbar ? winbar : null}>
    ${isMock() ? html`<${MockScene} bright=${mockBright} />` : null}

    ${streaming && settings['input.visualRumble'] !== 'off' ? html`<${RumbleGlow} strength=${settings['input.visualRumbleStrength']} />` : null}

    ${winbarOn
      ? html`<${StreamWindowBar}
          always=${settings['display.streamButtons'] === 'always'}
          fullscreen=${stream.fullscreen === true}
          maximized=${!!app && app.maximized === true}
          title=${cons ? cons.name : 'Distalink'}
          onLeave=${() => disconnectFlow(settings)}
          onShown=${setWinbar}
        />`
      : null}

    ${streaming && stream.media && stream.media.video === false ? html`<${NoVideoCard} media=${stream.media} />` : null}

    ${streaming && hudMode !== 'off'
      ? html`<${StreamHud} mode=${hudMode} position=${settings['hud.position']} warnOnly=${settings['hud.warnOnly'] === true} stream=${stream} />`
      : null}

    ${badges.length ? html`<div class="stream-badges" data-hud-pos=${hudMode !== 'off' ? settings['hud.position'] : null}>${badges}</div>` : null}

    ${bannerShown
      ? html`<${UnstableBanner}
          mode=${fallback}
          lowerProfile=${lowerProfile}
          side=${hudMode !== 'off' && String(settings['hud.position']).startsWith('top') ? 'bottom' : 'top'}
          onDismiss=${() => setBannerOff(true)}
        />`
      : null}

    ${streaming && hint && !menuOpen && !bannerShown && menuKey
      ? html`<div class="stream-hint" role="status"><${Kbd} combo=${menuKey} /> ${t('stream.hint')}</div>`
      : null}

    ${menuOpen && streaming
      ? html`<${QuickMenu}
          onClose=${() => setMenuOpen(false)}
          compare=${compare}
          watch=${stream.watch}
          trouble=${trouble}
          lowerProfile=${fallback === 'off' ? null : lowerProfile}
          onOpenKeyboard=${() => {
            setKbHidden(false);
            setMenuOpen(false);
          }}
        />`
      : null}

    ${kbOpen && !menuOpen ? html`<${ConsoleKeyboardDialog} text=${stream.keyboard.text} onHide=${() => setKbHidden(true)} />` : null}

    ${!streaming ? html`<${ReconnectCard} stream=${stream} attempts=${track.attempts} max=${Number(settings['net.reconnectAttempts']) || 0} />` : null}
  </div>`;
}
