// The digits as buttons, for whoever has a controller in hand and no keyboard: a code of the
// console, a pairing code. Not there otherwise.
import { html } from '../lib/preact.js';
import { t } from '../lib/i18n.js';
import { Icon } from './icon.js';

export function Digits({ length, value, onChange, disabled = false }) {
  return html`<div class="digits">
    ${['1', '2', '3', '4', '5', '6', '7', '8', '9', '0'].map(
      (d) => html`<button type="button" key=${d} class="btn" disabled=${disabled || value.length >= length} onClick=${() => onChange(value + d)}>${d}</button>`,
    )}
    <button type="button" class="btn" disabled=${disabled || !value} aria-label=${t('code.erase')} onClick=${() => onChange(value.slice(0, -1))}><${Icon} name="arrow-left" size=${20} /></button>
  </div>`;
}
