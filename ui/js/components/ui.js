// Small presentational building blocks.
import { html, cx, useEffect, useRef } from '../lib/preact.js';
import { Icon } from './icon.js';

export function Button({ variant = 'soft', size, icon, iconEnd, busy = false, block = false, class: cls, children, type = 'button', autofocus = false, disabled = false, onClick, ...rest }) {
  const ref = useRef(null);
  // The attribute alone only works for the first element of the page that carries it, and
  // inside a dialog being opened (which takes care of it): elsewhere the focus is given here.
  useEffect(() => {
    const el = ref.current;
    if (autofocus && el && !el.closest('dialog')) el.focus({ preventScroll: true });
  }, []);
  return html`<button
    ref=${ref}
    autofocus=${autofocus ? true : null}
    type=${type}
    class=${cx('btn', variant !== 'soft' && `btn--${variant}`, size && `btn--${size}`, block && 'btn--block', cls)}
    aria-busy=${busy ? 'true' : null}
    disabled=${disabled && !busy /* (disabled while it works, it would lose the focus of the controller) */}
    aria-disabled=${busy ? 'true' : null}
    onClick=${busy ? (e) => e.preventDefault() : onClick}
    ...${rest}
  >
    ${busy ? html`<span class="spinner" />` : icon ? html`<${Icon} name=${icon} size=${19} />` : null}
    ${children}
    ${iconEnd ? html`<${Icon} name=${iconEnd} size=${17} />` : null}
  </button>`;
}

/** Anchor styled as a button (navigation). */
export function ButtonLink({ variant = 'soft', size, icon, iconEnd, class: cls, children, href, ...rest }) {
  return html`<a href=${href} class=${cx('btn', variant !== 'soft' && `btn--${variant}`, size && `btn--${size}`, cls)} ...${rest}>
    ${icon ? html`<${Icon} name=${icon} size=${19} />` : null}
    ${children}
    ${iconEnd ? html`<${Icon} name=${iconEnd} size=${17} />` : null}
  </a>`;
}

/** Round icon-only button; `label` is its accessible name and tooltip. */
export function IconButton({ icon, label, variant = 'ghost', size = 19, class: cls, busy = false, ...rest }) {
  return html`<button type="button" class=${cx('btn', 'btn--icon', variant !== 'soft' && `btn--${variant}`, cls)} aria-label=${label} title=${label} ...${rest}>
    ${busy ? html`<span class="spinner" />` : html`<${Icon} name=${icon} size=${size} />`}
  </button>`;
}

export function Badge({ tone, children, title }) {
  return html`<span class=${cx('badge', tone && `badge--${tone}`)} title=${title || null}>${children}</span>`;
}

export const Spinner = ({ large = false }) => html`<span class=${cx('spinner', large && 'spinner--lg')} role="presentation" />`;

/** value: 0..1, or null for an indeterminate bar. */
export function Progress({ value, label }) {
  const indeterminate = value === null || value === undefined;
  const pct = indeterminate ? 0 : Math.round(Math.max(0, Math.min(1, value)) * 100);
  return html`<div
    class=${cx('progress', indeterminate && 'progress--indeterminate')}
    role="progressbar"
    aria-label=${label}
    aria-valuemin="0"
    aria-valuemax="100"
    aria-valuenow=${indeterminate ? null : pct}
    style=${`--value:${pct}`}
  ><i /></div>`;
}

/** Battery / signal style meter. value: 0..100. */
export function Meter({ value, label, tone }) {
  const v = Math.max(0, Math.min(100, Math.round(value)));
  return html`<div class=${cx('meter', tone && `meter--${tone}`)} role="img" aria-label=${label} style=${`--value:${v}%`}><i /></div>`;
}

export const Kbd = ({ combo }) => (combo ? html`<kbd class="key">${combo.replace(/\+/g, ' + ')}</kbd>` : null);

export function EmptyState({ icon = 'info', title, text, children }) {
  return html`<div class="empty">
    <${Icon} name=${icon} size=${40} />
    <h2 class="empty-title">${title}</h2>
    ${text ? html`<p class="empty-text pretty">${text}</p>` : null}
    ${children ? html`<div class="row row--wrap empty-actions">${children}</div>` : null}
  </div>`;
}

/** Inline notice: info, warning or error, always with an icon and text. */
export function Notice({ tone = 'info', title, children, icon }) {
  const name = icon || (tone === 'warn' ? 'alert' : tone === 'bad' ? 'error' : tone === 'ok' ? 'success' : 'info');
  return html`<div class=${`notice notice--${tone}`} role=${tone === 'bad' ? 'alert' : 'note'}>
    <${Icon} name=${name} size=${20} />
    <div class="notice-body">
      ${title ? html`<strong class="notice-title">${title}</strong>` : null}
      <div class="pretty">${children}</div>
    </div>
  </div>`;
}

/** Label / value pair ("Gigue 0,4 ms"). */
export function Stat({ label, value, sub }) {
  return html`<div class="stat">
    <div class="stat-label">${label}</div>
    <div class="stat-value">${value}</div>
    ${sub ? html`<div class="stat-sub">${sub}</div>` : null}
  </div>`;
}
