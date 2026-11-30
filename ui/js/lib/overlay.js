// `ui.overlay`: tells the host whether the page needs the keyboard and clicks while a
// session is on screen. During a stream the host owns the keyboard; the page only gets
// key events while it has declared an interactive overlay (quick menu, dialogs, PIN,
// text entry). Shortcuts otherwise arrive as "hotkey" events.
import { call } from '../bridge.js';

let last = null;       // last value sent during the current session; null = nothing sent yet

/**
 * @param interactive    the page shows something that needs the pointer or typing
 * @param sessionActive  a session is starting, running or ending (phase is not "idle")
 */
export function syncOverlay(interactive, sessionActive) {
  const value = sessionActive ? interactive : true;
  document.documentElement.dataset.overlay = value ? 'interactive' : 'passthrough';
  if (!sessionActive) {
    // Back to the normal application: make sure the host is not left in pass-through.
    if (last === false) call('ui.overlay', { interactive: true }).catch(() => {});
    last = null;
    return;
  }
  if (last === value) return;
  last = value;
  call('ui.overlay', { interactive: value }).catch(() => {});
}

export const isOverlayInteractive = () => last !== false;
