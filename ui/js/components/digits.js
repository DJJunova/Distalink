// The digits as buttons, for whoever has a controller in hand and no keyboard: a code of the
// console, a pairing code. Not there otherwise.
import { html } from '../lib/preact.js';
import { t } from '../lib/i18n.js';
import { Icon } from './icon.js';

export function Digits({ length, value, onChange, disabled = false }) {
  // (out of use, a button keeps the focus: "disabled" would lose it, and the way to the rest)
  const full = disabled || value.length >= length;
  const empty = disabled || !value;
  return html`<div class="digits">
    ${['1', '2', '3', '4', '5', '6', '7', '8', '9', '0'].map(
      (d) => html`<button type="button" key=${d} class="btn" aria-disabled=${full ? 'true' : null} onClick=${() => !full && onChange(value + d)}>${d}</button>`,
    )}
    <button type="button" class="btn" aria-disabled=${empty ? 'true' : null} aria-label=${t('code.erase')} onClick=${() => !empty && onChange(value.slice(0, -1))}><${Icon} name="arrow-left" size=${20} /></button>
  </div>`;
}
