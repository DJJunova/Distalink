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
const FOCUSABLE = 'a[href], button:not(:disabled), input:not(:disabled), textarea:not(:disabled), summary, [tabindex="0"]';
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

/** What scrolls up and down around an element (or is that element: itself), or null. */
function scroller(el, itself = false) {
  for (let box = itself ? el : el.parentElement; box && box !== document.body; box = box.parentElement) {
    if (box.scrollHeight > box.clientHeight + 4 && /auto|scroll/.test(getComputedStyle(box).overflowY)) return box;
  }
  return null;
}

function focus(el) {
  if (!el) return false;
  steering = true;
  el.focus({ preventScroll: true });
  steering = false;
  // (its whole row comes into view with it, when that fits)
  const row = el.closest('.r, .cons, .shot, .look, .g') || el;
  const box = scroller(el);
  (box && row.offsetHeight > box.clientHeight * 0.8 ? el : row).scrollIntoView({ block: 'nearest', inline: 'nearest' });
  return document.activeElement === el;
}

// Where the focus was last, in the whole page and in each area.
const places = new Map();
let lastPlace = null;
document.addEventListener('focusin', (e) => {
  lastPlace = new WeakRef(e.target);
  const region = e.target.closest && e.target.closest('[data-region]');
  if (region) places.set(region.dataset.region, lastPlace);
});

function entryOf(region, list) {
  const last = places.get(region.dataset.region);
  const el = last && last.deref();
  if (el && el.isConnected && list.includes(el)) return el;
  const inside = list.filter((x) => region.contains(x));
  if (region.dataset.region === 'sheet') return inside.find((x) => x.closest('.sheet-body')) || null;
  return inside.find((x) => x.hasAttribute('data-first') || x.getAttribute('aria-current') || x.getAttribute('aria-pressed') === 'true') || null;
}

/** Puts the focus where a view begins; a list that opens, on what is chosen in it. */
export function focusFirst(scope = layer()) {
  const list = controls(scope);
  const chosen = scope.matches('[popover]') && list.find((el) => el.matches('[aria-selected="true"], [aria-checked="true"]'));
  return focus(list.find((el) => el.hasAttribute('data-first')) || chosen || list[0]);
}

/** Back to where it was: the control may have gone since, or be out of use for now. */
function resume(scope) {
  const last = lastPlace && lastPlace.deref();
  if (!last || !last.isConnected || !scope.contains(last)) return focusFirst(scope);
  const list = controls(scope);
  if (list.includes(last)) return focus(last);
  const a = last.getBoundingClientRect();
  if (!a.width) return focusFirst(scope);
  const far = (el) => {
    const b = el.getBoundingClientRect();
    return Math.hypot(Math.max(0, b.left - a.right, a.left - b.right), Math.max(0, b.top - a.bottom, a.top - b.bottom) * 2);
  };
  return focus(list.reduce((best, el) => (best && far(best) <= far(el) ? best : el), null));
}

// ---- up and down go from line to line: what is set on one is reached from anywhere on the one before
const lineOf = (el) => el.closest('.r, .ln') || el;
const apart = (a, b) => Math.max(0, b.left - a.right, a.left - b.right);
const offCentre = (a, b) => Math.abs((b.left + b.right) - (a.left + a.right)) / 2;

/** Side by side, two areas are reached from one another with left and right only. */
function beside(region, here) {
  if (!region || !here || region === here) return false;
  const a = here.getBoundingClientRect();
  const b = region.getBoundingClientRect();
  return Math.min(a.bottom, b.bottom) - Math.max(a.top, b.top) > 8 && Math.min(a.right, b.right) - Math.max(a.left, b.left) < 8;
}

function lineAhead(from, list, down) {
  const line = lineOf(from);
  const box = scroller(from);
  const here = from.closest('[data-region]');
  const a = from.getBoundingClientRect();
  const la = line.getBoundingClientRect();
  // Nearest kin first: the same line (a grid of keys), then what scrolls with it, its area, the rest.
  const kin = [[], [], [], []];
  for (const el of list) {
    if (el === from) continue;
    const own = lineOf(el) === line;
    const b = (own ? el : lineOf(el)).getBoundingClientRect();
    const c = own ? a : la;
    const gap = down ? b.top - c.bottom : c.top - b.bottom;
    const past = down ? (b.top + b.bottom) - (c.top + c.bottom) : (c.top + c.bottom) - (b.top + b.bottom);
    if (past <= 2 || gap < -0.4 * Math.min(b.height, c.height)) continue;
    const region = el.closest('[data-region]');
    const rank = own ? 0 : box && scroller(el) === box ? 1 : region === here ? 2 : 3;
    if (rank === 3 && beside(region, here)) continue;
    kin[rank].push({ el, gap, height: b.height, box: el.getBoundingClientRect() });
  }
  const ahead = kin.find((k) => k.length);
  if (!ahead) return null;
  const next = ahead.reduce((best, x) => (x.gap < best.gap ? x : best));
  const near = ahead.filter((x) => x.gap <= next.gap + Math.max(4, next.height * 0.5));
  return near.reduce((best, x) => (apart(a, x.box) - apart(a, best.box) || offCentre(a, x.box) - offCentre(a, best.box)) < 0 ? x : best).el;
}

/** Left and right: straight ahead first; what is off to the side counts for four times its distance. */
function sideways(from, list, right) {
  const a = from.getBoundingClientRect();
  let best = null;
  let bestScore = Infinity;
  for (const el of list) {
    if (el === from) continue;
    const b = el.getBoundingClientRect();
    const ahead = right ? b.left - a.right : a.left - b.right;
    // (its middle must be past ours: what overlaps a little still counts as being on that side)
    const past = right ? (b.left + b.right) - (a.left + a.right) : (a.left + a.right) - (b.left + b.right);
    if (past <= 2 || ahead < -Math.min(a.width, b.width) * 0.6) continue;
    const off = Math.max(b.top - a.bottom, a.top - b.bottom);
    const score = Math.max(0, ahead) + (off > 0 ? 40 + off * 4 : 0) + Math.abs((b.top + b.bottom) - (a.top + a.bottom)) * 0.15;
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
  if (!from || from === document.body || !scope.contains(from) || !seen(from)) return resume(scope);
  const list = controls(scope);
  let next = dir === 'up' || dir === 'down' ? lineAhead(from, list, dir === 'down') : sideways(from, list, dir === 'right');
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
  const el = document.activeElement;
  const box = el && scroller(el, true);
  if (box) return box;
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
    if (!el || el === document.body || !scope.contains(el) || !seen(el)) resume(scope); // (nothing is shown as chosen yet: first, what would be)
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
    const el = e.target;
    const typed = el.tagName === 'TEXTAREA' || (el.tagName === 'INPUT' && !['range', 'radio', 'checkbox', 'button'].includes(el.type));
    const dir = { ArrowUp: 'up', ArrowDown: 'down', ArrowLeft: 'left', ArrowRight: 'right' }[e.key];
    if (!dir) {
      if (e.key === 'Enter' || e.key === ' ') setMode('keys');
      // (a menu and a dialog close by themselves)
      if (e.key !== 'Escape' || e.repeat || layer().id !== 'root') return;
      // (a text being typed: the key leaves it, the page stays; a search is emptied first)
      if (typed) {
        if (el.type !== 'search' || !el.value) el.blur();
      } else if (ask('back', false)) e.preventDefault();
      return;
    }
    // (a text keeps its caret, a list that is open its own keys)
    if (el.closest('[popover], input[role="combobox"]')) return;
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
      // (from inside its own list, open over it: nothing changes behind)
      const list = e.target.closest('[popover]');
      if (list && el.contains(list)) return;
      e.preventDefault();
      latest.current(action === 'left' ? -1 : 1, again);
    };
    el.addEventListener('nav', onNav);
    return () => el.removeEventListener('nav', onNav);
  }, [active]);
}

/** With a controller or a keyboard in hand, a view that comes up has its first control ready (key null: not this one). */
export function useFirstFocus(key, scope) {
  useEffect(() => {
    if (key === null || mode === 'mouse') return undefined;
    const id = requestAnimationFrame(() => {
      const el = scope && scope.current;
      if (el ? el.contains(document.activeElement) : document.activeElement !== document.body && document.activeElement.isConnected) return;
      focusFirst(el || undefined);
    });
    return () => cancelAnimationFrame(id);
  }, [key]);
}
