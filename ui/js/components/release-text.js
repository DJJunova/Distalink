// The text of one release, in the language of the interface.
import { html, useMemo } from '../lib/preact.js';
import { getLang } from '../lib/i18n.js';
import { notesIn } from '../lib/release-notes.js';
import { Markdown } from './markdown.js';

export function ReleaseText({ release, top }) {
  const lang = getLang();
  const blocks = useMemo(() => notesIn(release.notes, lang), [release.notes, lang]);
  return html`<${Markdown} blocks=${blocks} top=${top} />`;
}
