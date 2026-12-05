// Captures: the screenshots saved by the host (`captures.list`), and the settings of the
// captures (their only place: the schema gives their section this page).
import { html, useState, useEffect } from '../lib/preact.js';
import { call } from '../bridge.js';
import { useApp } from '../store.js';
import { t, tn } from '../lib/i18n.js';
import { fmtBytes, fmtDateTime } from '../lib/format.js';
import { run, openPath, reportError } from '../lib/actions.js';
import { confirmDialog } from '../lib/dialogs.js';
import { PageHeader, Button, IconButton, EmptyState, Spinner, Badge } from '../components/ui.js';
import { PageSettings } from '../components/setting-item.js';
import { Icon } from '../components/icon.js';

function CaptureCard({ capture, onDelete, onReveal }) {
  const [broken, setBroken] = useState(false);
  const video = capture.kind === 'video';
  return html`<article class="tile tile--flush capture" aria-label=${capture.name}>
    <div class="capture-thumb">
      ${capture.thumbnail && !broken
        ? html`<img src=${capture.thumbnail} alt="" loading="lazy" decoding="async" onError=${() => setBroken(true)} />`
        : html`<span class="capture-placeholder"><${Icon} name=${video ? 'play' : 'image'} size=${30} /></span>`}
      <${Badge}><${Icon} name=${video ? 'play' : 'camera'} size=${12} />${video ? t('captures.video') : t('captures.screenshot')}<//>
    </div>
    <div class="capture-meta">
      <div class="grow">
        <p class="strong truncate" title=${capture.name}>${capture.name}</p>
        <p class="muted small">${fmtDateTime(capture.createdAt)} · ${fmtBytes(capture.sizeBytes)}</p>
      </div>
      <${IconButton} icon="folder" label=${t('captures.reveal')} onClick=${onReveal} />
      <${IconButton} icon="trash" label=${t('captures.delete')} onClick=${onDelete} />
    </div>
  </article>`;
}

export function Captures({ route }) {
  const [state, setState] = useState({ status: 'loading', items: [] });
  // The list is that of one folder: when the setting names another one (on this very page),
  // the files listed are no longer the host's captures, nor what its thumbnails show.
  const folder = useApp((s) => s.settings['capture.folder']);

  const load = async () => {
    setState((s) => ({ ...s, status: 'loading' }));
    try {
      const items = await call('captures.list');
      setState({ status: 'ready', items: Array.isArray(items) ? [...items].sort((a, b) => b.createdAt - a.createdAt) : [] });
    } catch (err) {
      setState({ status: err && err.code === 'not_implemented' ? 'soon' : 'error', items: [] });
      if (!err || err.code !== 'not_implemented') reportError(err);
    }
  };
  useEffect(() => {
    setState({ status: 'loading', items: [] });
    load();
  }, [folder]);

  const remove = async (capture) => {
    const ok = await confirmDialog({
      title: t('captures.deleteDialog.title'),
      text: t('captures.deleteDialog.text', { name: capture.name }),
      confirmLabel: t('common.delete'),
      danger: true,
    });
    if (!ok) return;
    const res = await run('captures.delete', { file: capture.file });
    if (res.ok) setState((s) => ({ ...s, items: s.items.filter((x) => x.file !== capture.file) }));
  };

  const items = state.items;
  const total = state.items.reduce((sum, c) => sum + (c.sizeBytes || 0), 0);

  let body;
  if (state.status === 'loading' && !state.items.length) {
    body = html`<div class="tile center" style="min-height:24rem" role="status"><${Spinner} large /><span class="sr-only">${t('common.loading')}</span></div>`;
  } else if (state.status === 'soon') {
    body = html`<div class="tile"><${EmptyState} icon="clock" title=${t('common.soonTitle')} text=${t('captures.soonText')} /></div>`;
  } else if (state.status === 'error') {
    body = html`<div class="tile"><${EmptyState} icon="alert" title=${t('captures.error.title')} text=${t('captures.error.text')}>
      <${Button} variant="primary" icon="refresh" onClick=${load}>${t('common.retry')}<//>
    <//></div>`;
  } else if (!state.items.length) {
    body = html`<div class="tile"><${EmptyState} icon="camera" title=${t('captures.empty.title')} text=${t('captures.empty.text')} /></div>`;
  } else {
    body = html`<div class="cards cards--media">
      ${items.map(
        (c) => html`<${CaptureCard} key=${c.file} capture=${c} onDelete=${() => remove(c)} onReveal=${() => run('captures.reveal', { file: c.file })} />`,
      )}
    </div>`;
  }

  return html`<div class="page">
    <${PageHeader}
      title=${t('nav.captures')}
      subtitle=${state.items.length ? `${tn('captures.count', state.items.length)} · ${fmtBytes(total)}` : t('captures.subtitle')}
    >
      <${IconButton} icon="refresh" variant="soft" label=${t('captures.refresh')} busy=${state.status === 'loading' && state.items.length > 0} onClick=${load} />
      <${Button} icon="folder" onClick=${() => openPath('captures')}>${t('captures.openFolder')}<//>
    <//>
    <div class="page--narrow-block"><${PageSettings} sectionId="capture" focusKey=${route.query.focus || null} /></div>
    ${body}
  </div>`;
}
