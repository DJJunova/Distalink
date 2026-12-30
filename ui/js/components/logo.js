// The Distalink mark: a controller with two arcs above it (the remote link). Same geometry as
// the application icon (tools/make_icon.py), on a 256 unit grid, drawn in the text's colour with
// the cross and the two buttons cut out of it.
import { html } from '../lib/preact.js';

export function LogoGlyph() {
  return html`<svg viewBox="0 0 256 256" aria-hidden="true">
    <path d="M84 76 A62 62 0 0 1 172 76" fill="none" stroke="currentColor" stroke-opacity="0.6" stroke-width="16" stroke-linecap="round" />
    <path d="M104 96 A34 34 0 0 1 152 96" fill="none" stroke="currentColor" stroke-width="16" stroke-linecap="round" />
    <path fill="currentColor" fill-rule="evenodd" d="M90 124h76a38 38 0 0 1 0 76H90a38 38 0 0 1 0-76zM89.500 142a6.500 6.500 0 0 1 13 0v13.500H116a6.500 6.500 0 0 1 0 13h-13.500V182a6.500 6.500 0 0 1-13 0v-13.500H76a6.500 6.500 0 0 1 0-13h13.500zM158 162a10 10 0 1 0 0 20a10 10 0 1 0 0-20zM178 142a10 10 0 1 0 0 20a10 10 0 1 0 0-20z" />
  </svg>`;
}
