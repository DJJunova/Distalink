// Editors for the two "map" settings:
//   keyboard.bindings  { part of the controller: key }      which key plays what
//   input.remap        { button: what it sends }           only the buttons that were changed
import { html, cx, useState, useEffect, useForceUpdate } from '../lib/preact.js';
import { t } from '../lib/i18n.js';
import { keyLabel, loadKeyboardLayout, onKeyboardLayout } from '../lib/keys.js';
import { Select } from './popover.js';
import { Icon } from './icon.js';

// Order and grouping on screen (the values themselves have no order).
const KEY_GROUPS = [
  { id: 'leftStick', actions: ['lsUp', 'lsLeft', 'lsDown', 'lsRight'] },
  { id: 'rightStick', actions: ['rsUp', 'rsLeft', 'rsDown', 'rsRight'] },
  { id: 'dpad', actions: ['dpadUp', 'dpadLeft', 'dpadDown', 'dpadRight'] },
  { id: 'face', actions: ['cross', 'circle', 'square', 'triangle'] },
  { id: 'shoulders', actions: ['l1', 'r1', 'l2', 'r2'] },
  { id: 'other', actions: ['l3', 'r3', 'options', 'share', 'touchpad', 'ps'] },
];

/**
 * @param item      schema item (default: the built-in layout, codes: the keys the host knows)
 * @param value     { action: KeyboardEvent.code | "" }
 * @param hotkeyOf  (code) => label of the shortcut already using that key alone, or null
 */
export function KeymapEditor({ item, value, onChange, disabled, hotkeyOf, labelledBy }) {
  const force = useForceUpdate();
  const [recording, setRecording] = useState(null);
  const [note, setNote] = useState('');
  const map = { ...item.default, ...(value && typeof value === 'object' ? value : {}) };
  const allowed = item.codes || [];

  useEffect(() => {
    loadKeyboardLayout();
    return onKeyboardLayout(force);
  }, []);

  useEffect(() => {
    if (!recording) return undefined;
    const onKey = (e) => {
      e.preventDefault();
      e.stopPropagation();
      if (e.code === 'Escape') {
        setRecording(null);
        setNote('');
        return;
      }
      if (!allowed.includes(e.code)) {
        setNote(t('keymap.unsupported'));
        return;
      }
      const clash = hotkeyOf ? hotkeyOf(e.code) : null;
      if (clash) {
        setNote(t('keymap.hotkey', { other: clash }));
        return;
      }
      // One key, one role: whatever had this key loses it.
      const next = { ...map };
      let taken = '';
      for (const other of Object.keys(next)) {
        if (other !== recording && next[other] === e.code) {
          next[other] = '';
          taken = other;
        }
      }
      next[recording] = e.code;
      setNote(taken ? t('keymap.taken', { key: keyLabel(e.code), from: t(`bind.${taken}`) }) : '');
      setRecording(null);
      onChange(next);
    };
    const cancel = () => setRecording(null);
    const onPointer = (e) => {
      if (!e.target || !e.target.closest || !e.target.closest('.keymap-key[aria-pressed="true"]')) cancel();
    };
    window.addEventListener('keydown', onKey, true);
    window.addEventListener('blur', cancel);
    window.addEventListener('pointerdown', onPointer, true);
    return () => {
      window.removeEventListener('keydown', onKey, true);
      window.removeEventListener('blur', cancel);
      window.removeEventListener('pointerdown', onPointer, true);
    };
  }, [recording, value]);

  const clear = (action) => {
    if (!map[action]) return;
    setNote('');
    onChange({ ...map, [action]: '' });
  };

  return html`<div class="keymap" role="group" aria-labelledby=${labelledBy}>
    ${KEY_GROUPS.map(
      (group) => html`<div class="keymap-group" key=${group.id}>
        <span class="keymap-title label">${t(`keymap.group.${group.id}`)}</span>
        ${group.actions.map((action) => {
          const code = map[action] || '';
          const active = recording === action;
          const changed = code !== (item.default[action] || '');
          return html`<div class=${cx('keymap-cell', changed && 'is-changed')} key=${action}>
            <span class="keymap-name">${t(`bind.${action}`)}</span>
            <button
              type="button"
              class=${cx('btn', active ? 'btn--solid' : 'btn--soft', 'keymap-key')}
              disabled=${disabled}
              aria-pressed=${active ? 'true' : 'false'}
              aria-label=${t('keymap.cell', { part: t(`bind.${action}`), key: code ? keyLabel(code) : t('keymap.none') })}
              title=${t('keymap.cellTitle')}
              onClick=${() => {
                setNote('');
                setRecording(active ? null : action);
              }}
              onContextMenu=${(e) => {
                e.preventDefault();
                if (!disabled) clear(action);
              }}
              onKeyDown=${(e) => {
                if (!active && (e.key === 'Delete' || e.key === 'Backspace')) {
                  e.preventDefault();
                  clear(action);
                }
              }}
            >
              ${active ? t('keymap.press') : code ? html`<kbd class="kbd">${keyLabel(code)}</kbd>` : html`<span class="muted">${t('keymap.none')}</span>`}
            </button>
          </div>`;
        })}
      </div>`,
    )}
    <p class="keymap-hint small muted">${t('keymap.hint')}</p>
    ${note ? html`<p class="set-note" role="status">${note}</p>` : null}
  </div>`;
}

/** What a button sends when it is not remapped: itself, or nothing for the extra buttons. */
function ownTarget(item, source) {
  return item.targets.includes(source) ? source : 'none';
}

/**
 * @param item   schema item (sources: the buttons, targets: what they may send)
 * @param value  { source: target } for the buttons that were changed
 */
export function PadmapEditor({ item, value, onChange, disabled, labelledBy }) {
  const map = value && typeof value === 'object' ? value : {};
  const set = (source, target) => {
    const next = { ...map };
    if (target === ownTarget(item, source)) delete next[source];
    else next[source] = target;
    onChange(next);
  };
  return html`<div class="padmap" role="group" aria-labelledby=${labelledBy}>
    ${item.sources.map((source) => {
      const own = ownTarget(item, source);
      const current = map[source] || own;
      const options = item.targets.map((target) => ({
        value: target,
        label: t(`btn.${target}`),
        badge: target === own ? t('common.default') : null,
      }));
      return html`<div class=${cx('padmap-cell', current !== own && 'is-changed')} key=${source}>
        <span class="padmap-name">${t(`btn.${source}`)}</span>
        <${Icon} name="arrow-right" size=${14} />
        <${Select}
          value=${current}
          options=${options}
          disabled=${disabled}
          label=${t('padmap.cell', { button: t(`btn.${source}`) })}
          onChange=${(target) => set(source, target)}
        />
      </div>`;
    })}
  </div>`;
}
