// What to check on a PlayStation that does not answer.
import { html } from '../lib/preact.js';
import { t } from '../lib/i18n.js';

export const FindTips = () => html`<ul class="bullets">${['enable', 'rest', 'network'].map((id) => html`<li key=${id}>${t(`consoles.tips.${id}`)}</li>`)}</ul>`;
