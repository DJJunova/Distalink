// Form controls. They are controlled by props (the host is the source of truth):
// a click asks for a change, the visual state follows the store.
import { html, cx, useState, useEffect, useRef, useUid } from '../lib/preact.js';
import { Icon } from './icon.js';
import { t } from '../lib/i18n.js';
import { isHex, normalizeHex, readableOn } from '../lib/color.js';
import { useStep } from '../lib/nav.js';

export function Switch({ checked, onChange, disabled = false, id, label, labelledBy, describedBy }) {
  const ref = useRef(null);
  // (with a controller: right is on, left is off)
  useStep(ref, (dir) => {
    if (!disabled && (dir > 0) !== (checked === true)) onChange(dir > 0);
  });
  return html`<input
    ref=${ref}
    type="checkbox"
    role="switch"
    class="switch"
    id=${id}
    checked=${checked === true}
    disabled=${disabled}
    aria-label=${label || null}
    aria-labelledby=${labelledBy || null}
    aria-describedby=${describedBy || null}
    onClick=${(e) => {
      // Cancel the native toggle: the box shows what the store says. The change is
      // requested once the browser has finished restoring the box, so a synchronous
      // re-render cannot be overwritten by that restore.
      e.preventDefault();
      if (!disabled) setTimeout(() => onChange(!checked), 0);
    }}
  />`;
}

/**
 * Range slider. While the user drags, the thumb follows the pointer (local value);
 * afterwards it falls back to `value`, which comes from the store.
 *   onInput(v)  : every movement (use it for live preview / throttled writes)
 *   onCommit(v) : when the gesture ends
 */
export function Slider({ value, min = 0, max = 100, step = 1, onInput, onCommit, disabled = false, id, label, labelledBy, valueText, class: cls }) {
  const [local, setLocal] = useState(null);
  const timer = useRef(0);
  const lastInput = useRef(0);
  const ref = useRef(null);
  const landing = useRef(0);
  // With a controller or the arrows: one step each time, larger ones when the button stays held.
  const held = useRef(0);
  useStep(ref, (dir, again) => {
    if (disabled) return;
    held.current = again ? held.current + 1 : 0;
    const from = local === null ? value : local;
    const stride = step * (held.current > 14 ? 5 : held.current > 6 ? 2 : 1);
    const v = Number(Math.min(max, Math.max(min, Math.round((from + dir * stride - min) / step) * step + min)).toFixed(6));
    if (v === from) return;
    lastInput.current = Date.now();
    clearTimeout(timer.current);
    setLocal(v);
    if (onInput) onInput(v);
    clearTimeout(landing.current);
    landing.current = setTimeout(() => {
      if (onCommit) onCommit(v);
      timer.current = setTimeout(() => setLocal(null), 1500);
    }, 260);
  });
  useEffect(() => {
    // A value that comes back during the gesture (live settings are written while the thumb
    // moves) must not pull the thumb from under the pointer: it waits for the gesture's end.
    if (Date.now() - lastInput.current < 400) {
      clearTimeout(timer.current);
      timer.current = setTimeout(() => setLocal(null), 1500);
    } else setLocal(null);
  }, [value]);
  useEffect(() => () => clearTimeout(timer.current), []);
  const shown = local === null ? value : local;
  const pct = max > min ? ((shown - min) / (max - min)) * 100 : 0;
  return html`<input
    ref=${ref}
    type="range"
    class=${cx('slider', cls)}
    id=${id}
    min=${min}
    max=${max}
    step=${step}
    value=${shown}
    disabled=${disabled}
    aria-label=${label || null}
    aria-labelledby=${labelledBy || null}
    aria-valuetext=${valueText ? valueText(shown) : null}
    style=${`--pct:${Math.max(0, Math.min(100, pct))}%`}
    onInput=${(e) => {
      const v = Number(e.target.value);
      lastInput.current = Date.now();
      clearTimeout(timer.current);
      setLocal(v);
      if (onInput) onInput(v);
    }}
    onChange=${(e) => {
      const v = Number(e.target.value);
      if (onCommit) onCommit(v);
      clearTimeout(timer.current);
      timer.current = setTimeout(() => setLocal(null), 1500);
    }}
  />`;
}

/** A few choices side by side, built on real radio inputs. wide: they share the whole width. */
export function Segmented({ value, options, onChange, label, labelledBy, wide = false, disabled = false, class: cls }) {
  const name = useUid('seg');
  const ref = useRef(null);
  useStep(ref, (dir) => {
    const open = options.filter((o) => o.disabled !== true);
    const at = open.findIndex((o) => o.value === value);
    const next = at < 0 ? open[dir > 0 ? 0 : open.length - 1] : open[at + dir];
    if (disabled || !next) return;
    onChange(next.value);
    // (the focus goes with the choice: it is the chosen one that stands for all)
    requestAnimationFrame(() => {
      const input = ref.current && ref.current.querySelectorAll('input')[options.indexOf(next)];
      if (input) input.focus({ preventScroll: true });
    });
  });
  return html`<div ref=${ref} class=${cx(wide ? 'segs' : 'seg', cls)} role="radiogroup" aria-label=${label || null} aria-labelledby=${labelledBy || null}>
    ${options.map(
      (o) => html`<label key=${String(o.value)} title=${o.title || null}>
        <input
          type="radio"
          name=${name}
          checked=${o.value === value}
          disabled=${disabled || o.disabled === true}
          onClick=${(e) => {
            // Same pattern as Switch: cancel the native change, ask for it afterwards.
            e.preventDefault();
            if (o.value !== value) setTimeout(() => onChange(o.value), 0);
          }}
        />
        ${o.icon ? html`<${Icon} name=${o.icon} size=${16} />` : null}
        <span>${o.label}</span>
      </label>`,
    )}
  </div>`;
}

/**
 * Text input that commits on Enter or when it loses focus (so the host is not written
 * on every key press). `validate(text)` may return an error message.
 */
export function TextField({ value, onCommit, placeholder, id, label, labelledBy, disabled = false, mono = false, maxLength, validate, icon, type = 'text', class: cls }) {
  const [draft, setDraft] = useState(null);
  const [error, setError] = useState('');
  useEffect(() => {
    setDraft(null);
    setError('');
  }, [value]);
  const shown = draft === null ? (value == null ? '' : String(value)) : draft;
  const commit = () => {
    if (draft === null || draft === String(value == null ? '' : value)) {
      setDraft(null);
      return;
    }
    const problem = validate ? validate(draft) : '';
    if (problem) {
      setError(problem);
      return;
    }
    setError('');
    onCommit(draft);
  };
  const input = html`<input
    type=${type}
    class=${cx('input', mono && 'mono', cls)}
    id=${id}
    value=${shown}
    placeholder=${placeholder || null}
    disabled=${disabled}
    maxlength=${maxLength || null}
    spellcheck=${false}
    autocomplete="off"
    aria-label=${label || null}
    aria-labelledby=${labelledBy || null}
    aria-invalid=${error ? 'true' : null}
    onInput=${(e) => {
      setDraft(e.target.value);
      if (error) setError('');
    }}
    onBlur=${commit}
    onKeyDown=${(e) => {
      if (e.key === 'Enter') {
        e.preventDefault();
        commit();
      } else if (e.key === 'Escape' && draft !== null) {
        e.stopPropagation();
        setDraft(null);
        setError('');
      }
    }}
  />`;
  return html`<div class="field">
    ${icon ? html`<div class="input-wrap"><${Icon} name=${icon} size=${18} />${input}</div>` : input}
    ${error ? html`<div class="field-error" role="alert">${error}</div>` : null}
  </div>`;
}

/** N separate digit boxes with auto-advance, backspace and paste support. */
export function CodeInput({ length, value, onChange, onComplete, label, invalid = false, autoFocus = false, focusToken = 0, group = 0, large = false, disabled = false }) {
  const refs = useRef([]);
  const digits = String(value || '').replace(/\D/g, '').slice(0, length);

  // Focus the first box on mount (autoFocus) and whenever `focusToken` changes.
  useEffect(() => {
    if ((autoFocus || focusToken) && refs.current[0] && !disabled) refs.current[0].focus();
  }, [focusToken]);

  const focusAt = (i) => {
    const el = refs.current[Math.max(0, Math.min(length - 1, i))];
    if (el) {
      el.focus();
      el.select();
    }
  };

  const update = (next, focusIndex) => {
    const clean = next.replace(/\D/g, '').slice(0, length);
    onChange(clean);
    if (focusIndex !== undefined) focusAt(focusIndex);
    if (clean.length === length && onComplete) onComplete(clean);
  };

  const onInput = (i, e) => {
    const typed = e.target.value.replace(/\D/g, '');
    if (!typed) {
      // Something that is not a digit: the box goes back to what it held. (Nothing may
      // re-render to do it: the value kept by the page has not changed.)
      if (e.target.value !== '') {
        e.target.value = digits[i] || '';
        return;
      }
      update(digits.slice(0, i) + digits.slice(i + 1), i);
      return;
    }
    // One digit replaces the box; several (paste, autofill) fill from here.
    const next = (digits.slice(0, i) + typed + digits.slice(i + typed.length)).slice(0, length);
    e.target.value = next[i] || '';
    update(next, Math.min(length - 1, i + typed.length));
  };

  const onKeyDown = (i, e) => {
    if (e.key === 'Backspace') {
      e.preventDefault();
      if (digits[i]) update(digits.slice(0, i) + digits.slice(i + 1), i);
      else if (i > 0) update(digits.slice(0, i - 1) + digits.slice(i), i - 1);
    } else if (e.key === 'Delete') {
      e.preventDefault();
      update(digits.slice(0, i) + digits.slice(i + 1), i);
    } else if (e.key === 'ArrowLeft') {
      e.preventDefault();
      focusAt(i - 1);
    } else if (e.key === 'ArrowRight') {
      e.preventDefault();
      focusAt(i + 1);
    } else if (e.key === 'Home') {
      e.preventDefault();
      focusAt(0);
    } else if (e.key === 'End') {
      e.preventDefault();
      focusAt(digits.length);
    }
  };

  const onPaste = (e) => {
    const text = (e.clipboardData && e.clipboardData.getData('text')) || '';
    const pasted = text.replace(/\D/g, '');
    if (!pasted) return;
    e.preventDefault();
    update(pasted.slice(0, length), Math.min(length - 1, pasted.length));
  };

  const boxes = [];
  for (let i = 0; i < length; i++) {
    if (group && i > 0 && i % group === 0) boxes.push(html`<span class="code-gap" key=${`g${i}`} aria-hidden="true" />`);
    boxes.push(html`<input
      key=${i}
      ref=${(el) => { refs.current[i] = el; }}
      type="text"
      inputmode="numeric"
      autocomplete="off"
      maxlength=${length}
      value=${digits[i] || ''}
      disabled=${disabled}
      aria-label=${t('code.digit', { i: i + 1, n: length })}
      onInput=${(e) => onInput(i, e)}
      onKeyDown=${(e) => onKeyDown(i, e)}
      onFocus=${(e) => e.target.select()}
      onPaste=${onPaste}
    />`);
  }
  return html`<div class=${cx('code', large && 'code--lg')} role="group" aria-label=${label} aria-invalid=${invalid ? 'true' : null}>${boxes}</div>`;
}

/** Curated swatches: single choice. `colors` are hex strings; '' means "none/default". */
export function Swatches({ value, colors, onChange, label, labelFor }) {
  return html`<div class="swatches" role="radiogroup" aria-label=${label}>
    ${colors.map((c) => {
      const selected = (value || '').toUpperCase() === c.toUpperCase();
      const name = labelFor ? labelFor(c) : c || t('common.default');
      return html`<button
        key=${c || 'none'}
        type="button"
        class=${cx('swatch', !c && 'swatch--none')}
        role="radio"
        aria-checked=${selected ? 'true' : 'false'}
        aria-label=${name}
        title=${name}
        style=${c ? `--swatch:${c};--swatch-on:${readableOn(c)}` : null}
        onClick=${() => onChange(c)}
      ><${Icon} name=${c ? 'check' : 'close'} size=${18} /></button>`;
    })}
  </div>`;
}

/** Free colour: native picker plus a hex field. `onInput` fires while picking. */
export function ColorField({ value, onInput, onCommit, label }) {
  const [draft, setDraft] = useState(null);
  useEffect(() => setDraft(null), [value]);
  const hex = normalizeHex(value, '#000000');
  const commitText = () => {
    if (draft === null) return;
    const text = draft.trim().startsWith('#') ? draft.trim() : `#${draft.trim()}`;
    if (isHex(text)) onCommit(normalizeHex(text));
    setDraft(null);
  };
  return html`<div class="color-field">
    <label class="color-well" style=${`--swatch:${hex}`} title=${label}>
      <span class="sr-only">${label}</span>
      <input
        type="color"
        value=${hex}
        onInput=${(e) => (onInput || onCommit)(normalizeHex(e.target.value))}
        onChange=${(e) => onCommit(normalizeHex(e.target.value))}
      />
    </label>
    <input
      type="text"
      class="input"
      value=${draft === null ? hex : draft}
      maxlength="7"
      spellcheck=${false}
      autocomplete="off"
      aria-label=${t('appearance.hex', { label })}
      onInput=${(e) => setDraft(e.target.value)}
      onBlur=${commitText}
      onKeyDown=${(e) => {
        if (e.key === 'Enter') {
          e.preventDefault();
          commitText();
        }
      }}
    />
  </div>`;
}
