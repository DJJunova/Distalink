// `ui.overlay`: what the page needs of the host while a session is on screen.
//   interactive  the keyboard, the clicks and the controllers (a menu, a dialog, a code to
//                type). Otherwise they belong to the game, and shortcuts arrive as "hotkey".
//   visible      the page shows something. Otherwise the host takes it out of the way: it costs
//                neither memory nor work until it is wanted again (some 4 ms to come back).
//   pointer      false: the pointer over the picture is hidden too.
// The host brings the page back by itself when the pointer moves ("pointer").
import { call } from '../bridge.js';
import { toastStore } from './toasts.js';

let active = false;           // a session is starting, running or ending
let interactive = true;
let pointer = true;
let until = 0;
let timer = 0;
let last = '';
const reasons = new Set();

function send() {
  const wanted = active
    ? { interactive, visible: interactive || reasons.size > 0 || performance.now() < until, pointer: interactive || pointer }
    : { interactive: true, visible: true, pointer: true };
  document.documentElement.dataset.overlay = wanted.interactive ? 'interactive' : 'passthrough';
  const key = JSON.stringify(wanted);
  if (key === last) return;
  // (outside a session the host needs nothing said, unless it was told something else)
  const quiet = !active && last === '';
  last = active ? key : '';
  if (!quiet) call('ui.overlay', wanted).catch(() => {});
}

/** @param wants  the page needs typing or clicks   @param session  the phase is not "idle" */
export function syncOverlay(wants, session) {
  active = session;
  interactive = wants;
  if (!session) {
    reasons.clear();
    until = 0;
    pointer = true;
  }
  send();
}

/** Something the page shows, for as long as it does. */
export function keepShown(reason, on) {
  if (reasons.has(reason) === on) return;
  if (on) reasons.add(reason);
  else reasons.delete(reason);
  send();
}

/** Something just happened that the page has to follow: there for this long at least. */
export function showFor(ms) {
  until = Math.max(until, performance.now() + ms);
  send();
  clearTimeout(timer);
  timer = setTimeout(send, until - performance.now() + 20);
}

export function setPointer(shown) {
  if (pointer === shown) return;
  pointer = shown;
  send();
}

// A message is shown the moment it arrives, before anything is drawn again.
toastStore.subscribe((list) => keepShown('toast', list.length > 0));
