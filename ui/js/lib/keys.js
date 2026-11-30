// Names of keyboard keys for the game bindings ("keyboard.bindings").
// A binding stores KeyboardEvent.code: the position of the key on the keyboard, the same
// whatever the layout. What is printed on that key depends on the layout, so the label
// asks the browser for it when it can tell (the W position reads "Z" on an AZERTY keyboard).
import { t } from './i18n.js';

let layout = null;
let pending = null;
const subs = new Set();

/** Asks once for the layout of the keyboard in use; resolves with a Map code -> character, or null. */
export function loadKeyboardLayout() {
  if (layout) return Promise.resolve(layout);
  if (pending) return pending;
  const api = typeof navigator !== 'undefined' ? navigator.keyboard : null;
  if (!api || typeof api.getLayoutMap !== 'function') return Promise.resolve(null);
  pending = api.getLayoutMap().then(
    (map) => {
      layout = map;
      for (const fn of [...subs]) fn();
      return map;
    },
    () => null,
  );
  return pending;
}

/** Calls `fn` when the layout becomes known (labels may then change). */
export function onKeyboardLayout(fn) {
  subs.add(fn);
  return () => subs.delete(fn);
}

// What the key carries on a US keyboard: used when the layout is not known.
const FALLBACK = {
  Backquote: '`', Minus: '-', Equal: '=', BracketLeft: '[', BracketRight: ']', Semicolon: ';', Quote: "'",
  Backslash: '\\', Comma: ',', Period: '.', Slash: '/', IntlBackslash: '<',
};

/** Short label of a key, "" for no key. */
export function keyLabel(code) {
  if (!code) return '';
  const named = `key.${code}`;
  const name = t(named);
  if (name !== named) return name;
  if (/^F\d{1,2}$/.test(code)) return code;
  let m = /^Numpad(\d)$/.exec(code);
  if (m) return t('key.numpad', { key: m[1] });
  if (layout && typeof layout.get === 'function') {
    const printed = layout.get(code);
    if (printed && printed.trim()) return printed.length === 1 ? printed.toUpperCase() : printed;
  }
  m = /^Key([A-Z])$/.exec(code);
  if (m) return m[1];
  m = /^Digit(\d)$/.exec(code);
  if (m) return m[1];
  return FALLBACK[code] || code;
}
