// Draws the markdown read by lib/markdown.js. Nothing is ever inserted as HTML: the text comes
// from the network.
import { html } from '../lib/preact.js';
import { typo } from '../lib/i18n.js';
import { run } from '../lib/actions.js';

const isWeb = (url) => /^https:\/\//.test(url);

function inline(nodes) {
  return nodes.map((n, i) => {
    if (typeof n === 'string') return typo(n);
    if (n.type === 'code') return html`<code key=${i}>${n.text}</code>`;
    if (n.type === 'strong') return html`<strong key=${i}>${inline(n.children)}</strong>`;
    if (n.type === 'em') return html`<em key=${i}>${inline(n.children)}</em>`;
    if (!isWeb(n.href)) return inline(n.children);
    // (in the user's browser: this window only ever shows the interface)
    const open = (e) => {
      e.preventDefault();
      run('app.openExternal', { url: n.href });
    };
    return html`<a key=${i} href=${n.href} title=${n.href} onClick=${open} onAuxClick=${open}>${inline(n.children)}</a>`;
  });
}

const withBreaks = (lines) => lines.map((line, i) => [i > 0 ? html`<br />` : null, inline(line)]);

function blockOf(b, key, top) {
  if (b.type === 'heading') {
    // The page's own titles come first: a text's highest heading goes under them.
    const Tag = `h${Math.min(6, Math.max(1, b.level - 1) + top)}`;
    return html`<${Tag} key=${key}>${inline(b.children)}<//>`;
  }
  if (b.type === 'paragraph') return html`<p key=${key}>${withBreaks(b.lines)}</p>`;
  if (b.type === 'code') return html`<pre key=${key} tabindex="0"><code>${b.text}</code></pre>`;
  if (b.type === 'rule') return html`<hr key=${key} />`;
  if (b.type === 'quote') return html`<blockquote key=${key}>${b.blocks.map((x, i) => blockOf(x, i, top))}</blockquote>`;
  if (b.type === 'list') {
    const Tag = b.ordered ? 'ol' : 'ul';
    const item = (blocks) => (blocks.length === 1 && blocks[0].type === 'paragraph' ? withBreaks(blocks[0].lines) : blocks.map((x, i) => blockOf(x, i, top)));
    return html`<${Tag} key=${key}>${b.items.map((blocks, i) => html`<li key=${i}>${item(blocks)}</li>`)}<//>`;
  }
  return html`<div class="md-table" key=${key} tabindex="0"><table>
    <thead><tr>${b.head.map((c, i) => html`<th key=${i} scope="col">${inline(c)}</th>`)}</tr></thead>
    <tbody>${b.rows.map((row, r) => html`<tr key=${r}>${row.map((c, i) => html`<td key=${i}>${inline(c)}</td>`)}</tr>`)}</tbody>
  </table></div>`;
}

/** blocks: from parseMarkdown. top: the level of the heading the text stands under. */
export const Markdown = ({ blocks, top = 2 }) => html`<div class="md selectable">${blocks.map((b, i) => blockOf(b, i, top))}</div>`;
