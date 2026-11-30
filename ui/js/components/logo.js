// The Distalink mark: a controller with two arcs above it (the remote link).
// Same geometry as the application icon (tools/make_icon.py), on a 256 unit grid.
// It is drawn in the current text colour; the cross and the two buttons take the
// colour of the tile behind them (.brand-mark paints that tile with --accent), so
// the mark follows the accent chosen in Appearance.
import { html } from '../lib/preact.js';

/** small: heavier details, for sizes around 30 px where thin shapes would vanish. */
export function LogoGlyph({ small = false }) {
  const stroke = small ? 22 : 14;
  const bar = small ? 18 : 12;
  const len = small ? 44 : 36;
  const dot = small ? 13 : 9;
  return html`<svg class="brand-glyph" viewBox="0 0 256 256" aria-hidden="true">
    <path d="M84 76 A62 62 0 0 1 172 76" fill="none" stroke="currentColor" stroke-opacity="0.55" stroke-width=${stroke} stroke-linecap="round" />
    <path d="M104 96 A34 34 0 0 1 152 96" fill="none" stroke="currentColor" stroke-width=${stroke} stroke-linecap="round" />
    <rect x="52" y="124" width="152" height="76" rx="38" fill="currentColor" />
    <rect x=${96 - len / 2} y=${162 - bar / 2} width=${len} height=${bar} rx=${bar / 2} fill="var(--accent)" />
    <rect x=${96 - bar / 2} y=${162 - len / 2} width=${bar} height=${len} rx=${bar / 2} fill="var(--accent)" />
    <circle cx="158" cy="172" r=${dot} fill="var(--accent)" />
    <circle cx="178" cy="152" r=${dot} fill="var(--accent)" />
  </svg>`;
}
