// Moving through the interface with a controller or the arrow keys.
//
// The host tells what the controller asks ("pad" events: a direction, accept, back...); the
// keyboard asks the same things with its arrows, Enter and Escape. A direction goes to the
// nearest control on that side, inside what is on top (a menu, a dialog, or the page). The
// control that has the focus is asked first (a "nav" event): a slider keeps left and right for
// its value, a choice too.
//
//   data-region="name"   one area of the page: coming into it leads to where one was in it, or
//                        to what is chosen there, rather than to whatever is nearest
//   data-skip            never reached this way (a second button for the mouse)
//   data-first           where to begin in a view
import { on } from '../bridge.js';
import { useEffect, useLatest } from './preact.js';
import { topModal } from './top-layer.js';

const root = document.documentElement;
const FOCUSABLE = 'a[href], button:not(:disabled), input:not(:disabled), textarea:not(:disabled), [tabindex="0"]';
const DIRECTIONS = { up: 1, down: 1, left: 1, right: 1 };

let mode = 'mouse';
/** What the user holds: it says whether the focus is shown, and which signs are. */
function setMode(next) {
  if (next === mode) return;
  mode = next;
  root.dataset.input = next;
}
root.dataset.input = mode;
export const inputMode = () => mode;

const seen = (el) => {
  if (el.closest('[data-skip]') || el.offsetParent === null && getComputedStyle(el).position !== 'fixed') return false;
  const r = el.getBoundingClientRect();
  return r.width > 1 && r.height > 1 && el.checkVisibility({ visibilityProperty: true });
};

/** What is on top: the last menu opened, else the dialog in front, else the page. */
function layer() {
  const pops = [...document.querySelectorAll('[popover="auto"]:popover-open')];
  return pops[pops.length - 1] || topModal() || document.getElementById('root');
}

function controls(scope) {
  return [...scope.querySelectorAll(FOCUSABLE)].filter((el) => {
    // (of a group of radio buttons, the chosen one stands for all)
    if (el.type === 'radio' && !el.checked && el.name) {
      const chosen = scope.querySelector(`input[type="radio"][name="${CSS.escape(el.name)}"]:checked`);
      if (chosen) return false;
    }
    return el.tabIndex >= 0 || el.classList.contains('pop-item') ? seen(el) : false;
  });
}

let steering = false;
/** During a focus event: the controller or the arrows led there (not the Tab key, not a click). */
export const steered = () => steering;

function focus(el) {
  if (!el) return false;
  steering = true;
  el.focus({ preventScroll: true });
  steering = false;
  // (whole rows come into view, not only their control)
  const row = el.closest('.r, .cons, .shot, .look, .g') || el;
  row.scrollIntoView({ block: 'nearest', inline: 'nearest' });
  return document.activeElement === el;
}

// Where the focus was last in each area.
const places = new Map();
document.addEventListener('focusin', (e) => {
  const region = e.target.closest && e.target.closest('[data-region]');
  if (region) places.set(region.dataset.region, new WeakRef(e.target));
});

function entryOf(region, list) {
  const last = places.get(region.dataset.region);
  const el = last && last.deref();
  if (el && el.isConnected && list.includes(el)) return el;
  return list.find((x) => region.contains(x) && (x.hasAttribute('data-first') || x.getAttribute('aria-current') || x.getAttribute('aria-pressed') === 'true')) || null;
}

/** Puts the focus where a view begins. */
export function focusFirst(scope = layer()) {
  const list = controls(scope);
  return focus(list.find((el) => el.hasAttribute('data-first')) || list.find((el) => el.matches(':checked, [aria-selected="true"], [aria-checked="true"]')) || list[0]);
}

function nearest(from, list, dir) {
  const a = from.getBoundingClientRect();
  const vertical = dir === 'up' || dir === 'down';
  let best = null;
  let bestScore = Infinity;
  for (const el of list) {
    if (el === from) continue;
    const b = el.getBoundingClientRect();
    const ahead = dir === 'down' ? b.top - a.bottom : dir === 'up' ? a.top - b.bottom : dir === 'right' ? b.left - a.right : a.left - b.right;
    // (its middle must be past ours: what overlaps a little still counts as being on that side)
    const middle = dir === 'down' ? (b.top + b.bottom) - (a.top + a.bottom) : dir === 'up' ? (a.top + a.bottom) - (b.top + b.bottom) : dir === 'right' ? (b.left + b.right) - (a.left + a.right) : (a.left + a.right) - (b.left + b.right);
    if (middle <= 2 || ahead < -Math.min(vertical ? a.height : a.width, vertical ? b.height : b.width) * 0.6) continue;
    const apart = vertical ? Math.max(b.left - a.right, a.left - b.right) : Math.max(b.top - a.bottom, a.top - b.bottom);
    const centre = vertical ? Math.abs((b.left + b.right) - (a.left + a.right)) / 2 : Math.abs((b.top + b.bottom) - (a.top + a.bottom)) / 2;
    // Straight ahead first; what is off to the side counts for four times its distance.
    const score = Math.max(0, ahead) + (apart > 0 ? 40 + apart * 4 : 0) + centre * (vertical ? 0.06 : 0.3);
    if (score < bestScore) {
      bestScore = score;
      best = el;
    }
  }
  return best;
}

function move(dir) {
  const scope = layer();
  const from = document.activeElement;
  const list = controls(scope);
  if (!from || from === document.body || !scope.contains(from) || !seen(from)) return focusFirst(scope);
  let next = nearest(from, list, dir);
  if (!next) return false;
  const here = from.closest('[data-region]');
  const there = next.closest('[data-region]');
  if (there && there !== here) next = entryOf(there, list) || next;
  return focus(next);
}

/** The control that has the focus is asked first. true: it did something with it. */
function askControl(action, again) {
  const el = document.activeElement;
  if (!el || el === document.body) return false;
  return !el.dispatchEvent(new CustomEvent('nav', { detail: { action, again }, bubbles: true, cancelable: true }));
}

// What the page itself does with "back", "previous" and the like: the last one asked for wins.
// Each belongs to the dialog that was in front when it was asked for (a dialog says what these
// buttons do in it), or to the page: under a dialog, the page does nothing with them.
const handlers = { back: [], previous: [], next: [], extra: [], more: [], menu: [] };

/** While mounted (and `active`), this is what the button does. Return false to let the one before have it. */
export function usePad(action, fn, active = true) {
  const latest = useLatest(fn);
  useEffect(() => {
    if (!active) return undefined;
    const entry = { run: (again) => latest.current(again), dialog: topModal() };
    handlers[action].push(entry);
    return () => {
      const at = handlers[action].lastIndexOf(entry);
      if (at >= 0) handlers[action].splice(at, 1);
    };
  }, [action, active]);
}

function ask(action, again) {
  const list = handlers[action] || [];
  const front = topModal();
  for (let i = list.length - 1; i >= 0; i--) {
    const { run, dialog } = list[i];
    // (asked for while a dialog was there that has gone since: the page's own)
    const owner = dialog && dialog.isConnected && dialog.open ? dialog : null;
    if (owner === front && run(again) !== false) return true;
  }
  return false;
}

function scrollBox() {
  const scope = layer();
  let el = document.activeElement;
  for (; el && el !== document.body; el = el.parentElement) if (el.scrollHeight > el.clientHeight + 4 && /auto|scroll/.test(getComputedStyle(el).overflowY)) return el;
  return [...scope.querySelectorAll('.sheet-body, .cap-grid, .modal-body, .flow, .palette-list')].find((x) => x.scrollHeight > x.clientHeight + 4) || (scope.scrollHeight > scope.clientHeight + 4 ? scope : null);
}

function back() {
  const scope = layer();
  if (scope.matches('[popover]')) {
    scope.hidePopover();
    return;
  }
  if (ask('back', false)) return;
  if (scope.tagName === 'DIALOG') scope.dispatchEvent(new Event('cancel', { cancelable: true }));
}

/** One thing asked by the controller (or by a key that stands for it). */
export function press(action, again = false) {
  const el = document.activeElement;
  if (action in DIRECTIONS) {
    if (!askControl(action, again)) move(action);
    return;
  }
  if (action === 'accept') {
    if (askControl('accept', again)) return;
    const scope = layer();
    if (!el || el === document.body || !scope.contains(el) || !seen(el)) focusFirst(scope); // (nothing is shown as chosen yet: first, what would be)
    else el.click();
    return;
  }
  if (action === 'back') {
    if (again) ask('back', true);
    else back();
    return;
  }
  // (a list of choices that is open only moves, chooses and closes)
  if (layer().matches('[popover]') && action !== 'pageUp' && action !== 'pageDown') return;
  if (action === 'pageUp' || action === 'pageDown') {
    const box = scrollBox();
    if (box) box.scrollBy({ top: (action === 'pageDown' ? 0.8 : -0.8) * box.clientHeight, behavior: again ? 'auto' : 'smooth' });
    return;
  }
  ask(action, again);
}

// The right stick: a push is a speed, told some hundred times a second.
let speed = 0;
let speedAt = 0;
let running = false;
function scrollOn(last) {
  requestAnimationFrame((now) => {
    if (performance.now() - speedAt > 90) {
      running = false;
      return;
    }
    const box = scrollBox();
    if (box) box.scrollTop += speed * Math.min(40, last ? now - last : 8) * 1.7;
    scrollOn(now);
  });
}

// While a test shows what each button does, that is all they do: only "back", held, leaves it.
let testing = 0;
export function useQuietPad() {
  useEffect(() => {
    testing++;
    return () => {
      testing--;
    };
  }, []);
}

export function startNav() {
  on('pad', (data) => {
    if (!data || !data.action) return;
    if (testing && !(data.action === 'back' && data.again)) return;
    setMode('pad');
    if (data.action === 'scroll') {
      speed = Number(data.amount) || 0;
      speedAt = performance.now();
      if (!running) {
        running = true;
        scrollOn(0);
      }
      return;
    }
    press(data.action, data.again === true);
  });
  const mouse = () => setMode('mouse');
  window.addEventListener('pointermove', (e) => { if (e.movementX || e.movementY) mouse(); }, { passive: true });
  window.addEventListener('pointerdown', mouse, { passive: true });
  window.addEventListener('keydown', (e) => {
    if (e.defaultPrevented || e.ctrlKey || e.altKey || e.metaKey) return;
    if (e.key === 'Tab') setMode('keys');
    const dir = { ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right' }[e.key];
    if (!dir) {
      if (e.key === 'Enter' || e.key === ' ') setMode('keys');
      // (a menu and a dialog close by themselves)
      if (e.key === 'Escape' && !e.repeat && layer().id === 'root' && ask('back', false)) e.preventDefault();
      return;
    }
    const el = e.target;
    // (a text keeps its caret, a list of choices its own keys)
    if (el.closest('[popover], [role="combobox"]')) return;
    const typed = el.tagName === 'TEXTAREA' || (el.tagName === 'INPUT' && !['range', 'radio', 'checkbox', 'button'].includes(el.type));
    if (typed && (dir === 'left' || dir === 'right')) return;
    setMode('keys');
    e.preventDefault();
    press(dir, e.repeat);
  });
}

/** A control of a menu that keeps left and right for its value: (step: -1 or 1, again) => void. */
export function useStep(ref, fn, active = true) {
  const latest = useLatest(fn);
  useEffect(() => {
    const el = ref.current;
    if (!el || !active) return undefined;
    const onNav = (e) => {
      const { action, again } = e.detail;
      if (action !== 'left' && action !== 'right') return;
      e.preventDefault();
      latest.current(action === 'left' ? -1 : 1, again);
    };
    el.addEventListener('nav', onNav);
    return () => el.removeEventListener('nav', onNav);
  }, [active]);
}

/** With a controller or a keyboard in hand, a view that comes up has its first control ready. */
export function useFirstFocus(key, scope) {
  useEffect(() => {
    if (mode === 'mouse') return undefined;
    const id = requestAnimationFrame(() => {
      const el = scope && scope.current;
      if (el ? el.contains(document.activeElement) : document.activeElement !== document.body && document.activeElement.isConnected) return;
      focusFirst(el || undefined);
    });
    return () => cancelAnimationFrame(id);
  }, [key]);
}
