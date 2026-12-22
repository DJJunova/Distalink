// Patch notes: the releases published on GitHub, newest first.
import { html, useState, useEffect, useMemo } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t, getLang } from '../lib/i18n.js';
import { fmtDateLong } from '../lib/format.js';
import { href } from '../lib/router.js';
import { run } from '../lib/actions.js';
import { useStoreValue } from '../lib/mini-store.js';
import { notesStore, loadReleaseNotes, notesIn, compareVersions, RELEASES_URL } from '../lib/release-notes.js';
import { PageHeader, Button, Badge, EmptyState, Notice, Spinner } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Markdown } from '../components/markdown.js';

export function ReleaseText({ release, top }) {
  const lang = getLang();
  const blocks = useMemo(() => notesIn(release.notes, lang), [release.notes, lang]);
  return html`<${Markdown} blocks=${blocks} top=${top} />`;
}

function Release({ release, current, startOpen }) {
  const [open, setOpen] = useState(startOpen);
  const order = compareVersions(release.version, current);
  return html`<details class="tile note" open=${open} onToggle=${(e) => setOpen(e.currentTarget.open)}>
    <summary class="note-head">
      <h2 class="display note-version">${release.name || release.version}</h2>
      ${order === 0 ? html`<${Badge} tone="accent">${t('notes.installed')}<//>` : order > 0 ? html`<${Badge} tone="ok">${t('notes.available')}<//>` : null}
      <span class="muted note-date">${fmtDateLong(Date.parse(release.publishedAt))}</span>
      <${Icon} name="chevron-down" size=${18} class="note-chevron" />
    </summary>
    ${open
      ? html`<${ReleaseText} release=${release} top=${2} />
          ${release.url
            ? html`<div class="row"><${Button} variant="ghost" iconEnd="external" onClick=${() => run('app.openExternal', { url: release.url })}>${t('notes.onGithub')}<//></div>`
            : null}`
      : null}
  </details>`;
}

export function Notes() {
  const current = useApp((s) => s.app.version);
  const { status, releases } = useStoreValue(notesStore);
  useEffect(() => {
    loadReleaseNotes('no').then(() => loadReleaseNotes('yes'));
  }, []);
  // Unfolded: the installed version and what is newer; at least the first.
  const unfolded = (r, i) => i === 0 || compareVersions(r.version, current) >= 0;
  const failed = status === 'failed';
  const actions = html`<${Button} icon="refresh" onClick=${() => loadReleaseNotes('yes')}>${t('common.retry')}<//>
    <${Button} iconEnd="external" onClick=${() => run('app.openExternal', { url: RELEASES_URL })}>${t('notes.onGithub')}<//>`;
  let body;
  if (releases.length) {
    body = html`${failed ? html`<${Notice} tone="warn"><p>${t('notes.oldCopy')}</p><div class="row row--wrap" style="margin-top:0.8rem">${actions}</div><//>` : null}
      ${releases.map((r, i) => html`<${Release} key=${r.version} release=${r} current=${current} startOpen=${unfolded(r, i)} />`)}`;
  } else if (failed || status === 'ready') {
    body = html`<div class="tile"><${EmptyState} icon="globe" title=${t('notes.failedTitle')} text=${t('notes.failedText')}>${actions}<//></div>`;
  } else body = html`<div class="tile"><div class="row" role="status"><${Spinner} /><span class="muted">${t('common.loading')}</span></div></div>`;
  return html`<div class="page page--form">
    <${PageHeader} title=${t('notes.title')} subtitle=${t('notes.subtitle')} back=${href('about')} />
    ${body}
  </div>`;
}
