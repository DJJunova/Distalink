// Coloured badge of a console: an icon or an initial chosen by the user (Appearance).
import { html, cx } from '../lib/preact.js';
import { Icon } from './icon.js';
import { usePref } from '../lib/prefs.js';
import { CONSOLE_STYLES_KEY, sanitizeConsoleStyles } from '../lib/appearance.js';
import { consoleInitial } from '../lib/domain.js';
import { readableOn } from '../lib/color.js';

export function useConsoleStyle(id) {
  const all = sanitizeConsoleStyles(usePref(CONSOLE_STYLES_KEY, null));
  return all[id] || { color: '', glyph: 'letter', letter: '' };
}

export function ConsoleAvatar({ console: cons, large = false, style: forced }) {
  const stored = useConsoleStyle(cons.id);
  const style = forced || stored;
  const colored = !!style.color;
  const css = colored ? `--avatar-bg:${style.color};--avatar-fg:${readableOn(style.color)}` : null;
  return html`<span class=${cx('avatar', large && 'avatar--lg')} data-colored=${colored ? 'true' : null} style=${css} aria-hidden="true">
    ${style.glyph && style.glyph !== 'letter'
      ? html`<${Icon} name=${style.glyph} size=${large ? 22 : 18} />`
      : style.letter || consoleInitial(cons.name)}
  </span>`;
}
