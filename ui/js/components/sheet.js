// The panel the settings are read in, and what leads from one to the next.
import { html, useRef, useLayoutEffect } from '../lib/preact.js';
import { t } from '../lib/i18n.js';
import { navigate } from '../lib/router.js';
import { useFirstFocus } from '../lib/nav.js';
import { Icon } from './icon.js';

/**
 * @param id     what it shows: another one begins at its top, with its first control ready
 * @param back   the address of what it was opened from
 * @param end    at the end of the title's line
 * @param foot   what stays in view under it
 */
export function Sheet({ id, title, back = null, end = null, foot = null, children }) {
  const body = useRef(null);
  useLayoutEffect(() => {
    if (body.current) body.current.scrollTop = 0;
  }, [id]);
  useFirstFocus(back ? id : null, body);
  return html`<section class="sheet" aria-label=${title} data-region="sheet">
    <header class="sheet-head">
      ${back ? html`<button type="button" class="btn btn--icon btn--ghost" data-skip aria-label=${t('common.back')} title=${t('common.back')} onClick=${() => navigate(back)}><${Icon} name="chevron-left" size=${26} strokeWidth=${2.4} /></button>` : null}
      <h1 class="display truncate">${title}</h1>
      ${end}
    </header>
    <div class="sheet-body" ref=${body}><div class="sheet-in" key=${id}>${children}</div></div>
    ${foot ? html`<footer class="sheet-foot">${foot}</footer>` : null}
  </section>`;
}

/** Further in: list of { href, label }. */
export function Ways({ list }) {
  const shown = list.filter(Boolean);
  return shown.length
    ? html`<nav class="ways">${shown.map((w) => html`<a key=${w.href} class="way" href=${w.href}>${w.label}<${Icon} name="chevron-right" size=${19} strokeWidth=${2.4} /></a>`)}</nav>`
    : null;
}
