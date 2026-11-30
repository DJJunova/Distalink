// Keyboard shortcut helpers. Format shared with the host: "Ctrl+Shift+M", "F11", "Home".

const NAMED = {
  ' ': 'Space', Spacebar: 'Space',
  ArrowLeft: 'Left', ArrowRight: 'Right', ArrowUp: 'Up', ArrowDown: 'Down',
  Escape: 'Esc', Enter: 'Enter', Backspace: 'Backspace', Delete: 'Delete', Insert: 'Insert',
  Home: 'Home', End: 'End', PageUp: 'PageUp', PageDown: 'PageDown', Tab: 'Tab',
  Pause: 'Pause', PrintScreen: 'PrintScreen', ScrollLock: 'ScrollLock',
};

const MODIFIERS = new Set(['Control', 'Shift', 'Alt', 'Meta', 'AltGraph', 'OS']);

/** Name of the main key of an event, or null for a modifier alone. */
export function keyName(e) {
  if (MODIFIERS.has(e.key)) return null;
  if (/^F\d{1,2}$/.test(e.key)) return e.key;
  if (/^Digit\d$/.test(e.code)) return e.code.slice(5);
  if (/^Numpad\d$/.test(e.code)) return `Num${e.code.slice(6)}`;
  if (/^[a-z]$/i.test(e.key)) return e.key.toUpperCase();
  if (NAMED[e.key]) return NAMED[e.key];
  if (/^Key[A-Z]$/.test(e.code)) return e.code.slice(3);
  if (e.key && e.key.length === 1 && e.key.trim()) return e.key.toUpperCase();
  return null;
}

/** "Ctrl+Shift+M" for a keydown event, or null when only modifiers are down. */
export function comboFromEvent(e) {
  const key = keyName(e);
  if (!key) return null;
  const parts = [];
  if (e.ctrlKey) parts.push('Ctrl');
  if (e.altKey) parts.push('Alt');
  if (e.shiftKey) parts.push('Shift');
  if (e.metaKey) parts.push('Win');
  parts.push(key);
  return parts.join('+');
}

export function splitCombo(combo) {
  if (typeof combo !== 'string' || !combo) return [];
  // A "+" at the end is the plus key itself ("Ctrl++"), as the host reads it.
  const plus = combo === '+' || combo.endsWith('++');
  const parts = (plus ? combo.slice(0, -1) : combo).split('+').map((p) => p.trim()).filter(Boolean);
  if (plus) parts.push('+');
  return parts;
}

export function sameCombo(a, b) {
  const norm = (c) => splitCombo(c).map((p) => p.toLowerCase()).sort().join('+');
  return !!a && !!b && norm(a) === norm(b);
}

/** A shortcut needs a modifier unless it is a function or navigation key. */
export function isUsableCombo(combo) {
  const parts = splitCombo(combo);
  if (!parts.length) return false;
  const key = parts[parts.length - 1];
  if (parts.length > 1) return true;
  return /^F\d{1,2}$/.test(key) || ['Home', 'End', 'Insert', 'Pause', 'PageUp', 'PageDown', 'ScrollLock', 'PrintScreen'].includes(key);
}

export function isEditableTarget(target) {
  if (!target || !target.tagName) return false;
  const tag = target.tagName;
  if (tag === 'TEXTAREA' || target.isContentEditable) return true;
  if (tag !== 'INPUT') return false;
  return !['checkbox', 'radio', 'range', 'button', 'color', 'file'].includes(target.type);
}
