// Reads the markdown of a GitHub release into plain objects (drawn by components/markdown.js).
// Only what release notes use: headings, paragraphs, lists, tables, code, quotes, rules, bold,
// italics, links. Anything else, HTML included, stays the text it is.

const FENCE = /^ {0,3}(`{3,}|~{3,})/;
const HEADING = /^ {0,3}(#{1,6})\s+(.*?)\s*#*\s*$/;
const RULE = /^ {0,3}([-*_])(?:\s*\1){2,}\s*$/;
const ITEM = /^( {0,3})([-*+]|\d{1,9}[.)])(\s+)(.*)$/;
const QUOTE = /^ {0,3}> ?(.*)$/;
const TABLE_RULE = /^\s*\|?\s*:?-+:?\s*(\|\s*:?-+:?\s*)*\|?\s*$/;

const isTable = (lines, i) => lines[i].includes('|') && i + 1 < lines.length && lines[i + 1].includes('|') && TABLE_RULE.test(lines[i + 1]);
const startsBlock = (lines, i) =>
  FENCE.test(lines[i]) || HEADING.test(lines[i]) || RULE.test(lines[i]) || ITEM.test(lines[i]) || QUOTE.test(lines[i]) || isTable(lines, i);

function cells(line) {
  const inner = line.trim().replace(/^\|/, '').replace(/(^|[^\\])\|$/, '$1');
  return inner.split(/(?<!\\)\|/).map((c) => parseInline(c.trim().replace(/\\\|/g, '|')));
}

const INLINE = /(`+)(.+?)\1(?!`)|\*\*(?=\S)(.+?\S|\S)\*\*|\*(?=[^\s*])([^*]*[^\s*])\*|!?\[([^\]]*)\]\(([^)\s]+)(?:\s+"[^"]*")?\)|(https?:\/\/[^\s<>()]*[^\s<>().,;:!?'"])/;

/** Text to a list of strings and { type: 'code'|'strong'|'em'|'link', ... }. */
export function parseInline(text) {
  const out = [];
  let rest = text;
  while (rest) {
    const m = INLINE.exec(rest);
    if (!m) break;
    if (m.index > 0) out.push(rest.slice(0, m.index));
    if (m[1]) out.push({ type: 'code', text: m[2] });
    else if (m[3]) out.push({ type: 'strong', children: parseInline(m[3]) });
    else if (m[4]) out.push({ type: 'em', children: parseInline(m[4]) });
    else if (m[6]) out.push({ type: 'link', href: m[6], children: [m[5] || m[6]] });
    else out.push({ type: 'link', href: m[7], children: [m[7]] });
    rest = rest.slice(m.index + m[0].length);
  }
  if (rest) out.push(rest);
  return out;
}

export function parseMarkdown(source) {
  const lines = Array.isArray(source) ? source : String(source || '').replace(/\r\n?/g, '\n').split('\n');
  const blocks = [];
  let i = 0;
  while (i < lines.length) {
    const line = lines[i];
    let m;
    if (!line.trim()) i++;
    else if ((m = FENCE.exec(line))) {
      const code = [];
      for (i++; i < lines.length && !lines[i].trim().startsWith(m[1]); i++) code.push(lines[i]);
      i++;
      blocks.push({ type: 'code', text: code.join('\n') });
    } else if ((m = HEADING.exec(line))) {
      blocks.push({ type: 'heading', level: m[1].length, children: parseInline(m[2]) });
      i++;
    } else if (RULE.test(line)) {
      blocks.push({ type: 'rule' });
      i++;
    } else if (isTable(lines, i)) {
      const head = cells(line);
      const rows = [];
      for (i += 2; i < lines.length && lines[i].trim() && lines[i].includes('|'); i++) rows.push(cells(lines[i]));
      blocks.push({ type: 'table', head, rows });
    } else if ((m = ITEM.exec(line))) {
      const ordered = /\d/.test(m[2]);
      const items = [];
      while (i < lines.length && (m = ITEM.exec(lines[i])) && /\d/.test(m[2]) === ordered) {
        // The item's own lines, then what is indented under it (a nested list, a second paragraph).
        const indent = m[1].length + m[2].length + 1;
        const own = [m[4]];
        for (i++; i < lines.length; i++) {
          const next = lines[i];
          const depth = next.length - next.trimStart().length;
          if (!next.trim()) {
            const after = lines[i + 1];
            if (after === undefined || after.length - after.trimStart().length < indent || !after.trim()) break;
            own.push('');
          } else if (depth >= Math.min(indent, 2)) own.push(next.slice(Math.min(indent, depth)));
          else if (startsBlock(lines, i)) break;
          else own.push(next);
        }
        items.push(parseMarkdown(own));
        while (i + 1 < lines.length && !lines[i].trim() && ITEM.test(lines[i + 1])) i++;
      }
      blocks.push({ type: 'list', ordered, items });
    } else if (QUOTE.test(line)) {
      const inner = [];
      for (; i < lines.length && (m = QUOTE.exec(lines[i])); i++) inner.push(m[1]);
      blocks.push({ type: 'quote', blocks: parseMarkdown(inner) });
    } else {
      const text = [line.trim()];
      for (i++; i < lines.length && lines[i].trim() && !startsBlock(lines, i); i++) text.push(lines[i].trim());
      // (GitHub keeps the line breaks of a release's text)
      blocks.push({ type: 'paragraph', lines: text.map(parseInline) });
    }
  }
  return blocks;
}

/** The parts of a text separated by horizontal rules ("---"). */
export function splitAtRules(blocks) {
  const parts = [[]];
  for (const block of blocks) {
    if (block.type === 'rule') parts.push([]);
    else parts[parts.length - 1].push(block);
  }
  return parts.filter((p) => p.length);
}

/** Everything a block says, as plain text (code left out). */
export function plainText(node) {
  if (typeof node === 'string') return node;
  if (Array.isArray(node)) return node.map(plainText).join(' ');
  if (!node || node.type === 'code') return '';
  return plainText([node.children, node.lines, node.head, node.rows, node.items, node.blocks].filter(Boolean));
}
