// Captures: the pictures saved by the host, as small ones it makes once (a capture is a file of
// several megabytes: read again for each visit, a page of them takes hundreds). One opens over the
// whole window. Their three settings are here, and nowhere else.
import { html, useState, useEffect, useLayoutEffect, useRef } from '../lib/preact.js';
import { call } from '../bridge.js';
import { useApp, useSession } from '../store.js';
import { t, tn } from '../lib/i18n.js';
import { fmtBytes, fmtWhen } from '../lib/format.js';
import { run, openPath, reportError } from '../lib/actions.js';
import { confirmDialog } from '../lib/dialogs.js';
import { mainConsole } from '../lib/domain.js';
import { showScene } from '../lib/scene.js';
import { CAPTURE_KEYS } from '../lib/settings-map.js';
import { modalOpened, modalClosing } from '../lib/top-layer.js';
import { usePad, useFirstFocus } from '../lib/nav.js';
import { navigate, href } from '../lib/router.js';
import { Button, IconButton, EmptyState, Spinner } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { SettingRows } from '../components/row.js';
import { Hints } from '../components/top.js';

// file -> the address of its small picture, or null when it has none: asked for once, as it comes into view.
const small = new Map();
// Two at a time, the last to come into view first; those that left it before their turn are not asked for.
const queue = [];
let asked = 0;
function next() {
  while (asked < 2 && queue.length) {
    const { file, wants, done } = queue.pop();
    if (!wants()) continue;
    asked += 1;
    call('captures.small', { file }).then((r) => (r && r.url) || null, () => null).then((url) => {
      asked -= 1;
      small.set(file, url);
      done(url);
      next();
    });
  }
}
let watcher = null;
const wanted = new WeakMap();
function watch(el, fn) {
  if (!watcher) {
    watcher = new IntersectionObserver((entries) => {
      for (const e of entries) {
        if (!e.isIntersecting) continue;
        watcher.unobserve(e.target);
        const ask = wanted.get(e.target);
        if (ask) ask();
      }
    }, { rootMargin: '300px' });
  }
  wanted.set(el, fn);
  watcher.observe(el);
  return () => watcher.unobserve(el);
}

function Shot({ capture, onOpen }) {
  const [src, setSrc] = useState(small.get(capture.file));
  const ref = useRef(null);
  const video = capture.kind === 'video';
  useEffect(() => {
    if (src !== undefined || video || !ref.current) return undefined;
    let alive = true;
    const stop = watch(ref.current, () => {
      queue.push({ file: capture.file, wants: () => alive, done: (url) => alive && setSrc(url) });
      next();
    });
    return () => {
      alive = false;
      stop();
    };
  }, []);
  return html`<button type="button" class="shot" ref=${ref} onClick=${onOpen} title=${capture.name}>
    <span class="shot-pic">${src ? html`<img src=${src} alt="" decoding="async" />` : html`<${Icon} name=${video ? 'play' : 'image'} size=${30} />`}</span>
    <span class="shot-name truncate">${fmtWhen(capture.createdAt)}</span>
    <span class="shot-sub">${video ? `${t('captures.video')} · ` : ''}${fmtBytes(capture.sizeBytes)}</span>
  </button>`;
}

/** One capture over the whole window; the ones before and after it a press away. */
function Viewer({ items, at, onMove, onDelete, onClose }) {
  const ref = useRef(null);
  const mounted = useRef(true);
  const capture = items[at];
  useEffect(() => {
    const dialog = ref.current;
    dialog.showModal();
    modalOpened(dialog);
    return () => {
      mounted.current = false;
      modalClosing(dialog);
      if (dialog.open) dialog.close();
    };
  }, []);
  const move = (dir) => items[at + dir] && onMove(at + dir);
  const reveal = () => run('captures.reveal', { file: capture.file });
  usePad('extra', reveal);
  usePad('more', onDelete);
  usePad('previous', () => move(-1));
  usePad('next', () => move(1));
  useLayoutEffect(() => {
    const dialog = ref.current;
    const onNav = (e) => {
      if (e.detail.action !== 'left' && e.detail.action !== 'right') return;
      // (the bar's own buttons keep the direction for themselves)
      if (document.activeElement && document.activeElement.closest('.viewer-bar .row')) return;
      e.preventDefault();
      move(e.detail.action === 'left' ? -1 : 1);
    };
    dialog.addEventListener('nav', onNav);
    return () => dialog.removeEventListener('nav', onNav);
  }, [at, items.length]);
  return html`<dialog ref=${ref} class="viewer" aria-label=${capture.name} onCancel=${(e) => { e.preventDefault(); onClose(); }} onClose=${() => mounted.current && ref.current && !ref.current.open && onClose()}>
    <button type="button" class="viewer-pic quiet-focus" data-first aria-label=${t('common.close')} onClick=${onClose}>
      ${capture.thumbnail ? html`<img key=${capture.file} src=${capture.thumbnail} alt="" />` : html`<${Icon} name="play" size=${60} />`}
    </button>
    <div class="viewer-bar">
      <div class="grow"><strong>${fmtWhen(capture.createdAt)}</strong><p class="muted small truncate">${capture.name} · ${fmtBytes(capture.sizeBytes)}</p></div>
      <div class="row">
        <${IconButton} icon="chevron-left" label=${t('captures.previous')} disabled=${at === 0} onClick=${() => move(-1)} />
        <span class="muted">${at + 1} / ${items.length}</span>
        <${IconButton} icon="chevron-right" label=${t('captures.next')} disabled=${at === items.length - 1} onClick=${() => move(1)} />
        <${Button} size="sm" icon="folder" onClick=${reveal}>${t('captures.reveal')}<//>
        <${Button} size="sm" variant="danger" icon="trash" onClick=${onDelete}>${t('common.delete')}<//>
        <${IconButton} icon="close" label=${t('common.close')} onClick=${onClose} />
      </div>
    </div>
  </dialog>`;
}

export function Captures({ route }) {
  const [state, setState] = useState({ status: 'loading', items: [] });
  const [at, setAt] = useState(-1);
  const focus = route.query.focus || null;
  const [setting, setSetting] = useState(!!focus);
  const consoles = useApp((s) => s.consoles);
  const selected = useSession((s) => s.selectedConsoleId);
  const cons = mainConsole(consoles, selected);
  // The list is that of one folder: when the setting names another one (on this very page),
  // the files listed are no longer the host's captures.
  const folder = useApp((s) => s.settings['capture.folder']);
  const root = useRef(null);
  useFirstFocus(state.status, root);

  useEffect(() => {
    showScene(cons ? cons.id : '', 'page');
  }, [cons && cons.id]);
  useEffect(() => {
    if (focus) setSetting(true);
  }, [focus]);

  const load = async () => {
    setState((s) => ({ ...s, status: 'loading' }));
    try {
      const items = await call('captures.list');
      setState({ status: 'ready', items: Array.isArray(items) ? [...items].sort((a, b) => b.createdAt - a.createdAt) : [] });
    } catch (err) {
      setState({ status: 'error', items: [] });
      reportError(err);
    }
  };
  useEffect(() => {
    setState({ status: 'loading', items: [] });
    load();
  }, [folder]);

  usePad('back', () => {
    if (at >= 0) setAt(-1);
    else if (setting) setSetting(false);
    else navigate(href('home'));
  });

  const { items, status } = state;
  const remove = async (capture) => {
    const ok = await confirmDialog({
      title: t('captures.deleteDialog.title'),
      text: t('captures.deleteDialog.text', { name: capture.name }),
      confirmLabel: t('common.delete'),
      danger: true,
    });
    if (!ok || !(await run('captures.delete', { file: capture.file })).ok) return;
    const left = items.filter((x) => x.file !== capture.file);
    setState((s) => ({ ...s, items: left }));
    setAt((n) => Math.min(n, left.length - 1));
  };
  const close = () => {
    const was = at;
    setAt(-1);
    // (back to the one that was looked at, wherever the arrows led)
    requestAnimationFrame(() => {
      const shot = root.current && root.current.querySelectorAll('.shot')[was];
      if (shot) {
        shot.focus({ preventScroll: true });
        shot.scrollIntoView({ block: 'nearest' });
      }
    });
  };

  let body;
  if (status === 'loading' && !items.length) body = html`<div class="empty" role="status"><${Spinner} large /></div>`;
  else if (status === 'error') body = html`<${EmptyState} icon="alert" title=${t('captures.error.title')} text=${t('captures.error.text')}><${Button} variant="primary" icon="refresh" onClick=${load}>${t('common.retry')}<//><//>`;
  else if (!items.length) body = html`<${EmptyState} icon="camera" title=${t('captures.empty.title')} text=${t('captures.empty.text')} />`;
  else body = html`<div class="cap-grid">${items.map((c, i) => html`<${Shot} key=${c.file} capture=${c} onOpen=${() => setAt(i)} />`)}</div>`;

  const total = items.reduce((sum, c) => sum + (c.sizeBytes || 0), 0);
  return html`<main class="cap" ref=${root}>
      <header class="sheet-head">
        <h1 class="display">${t('nav.captures')}</h1>
        <span class="muted">${items.length ? `${tn('captures.count', items.length)} · ${fmtBytes(total)}` : ''}</span>
        <span class="grow" />
        <${IconButton} icon="refresh" variant="soft" label=${t('captures.refresh')} busy=${status === 'loading' && items.length > 0} onClick=${load} />
        <${Button} icon="folder" onClick=${() => openPath('captures')}>${t('captures.openFolder')}<//>
        <${Button} icon="sliders" aria-pressed=${setting ? 'true' : 'false'} onClick=${() => setSetting(!setting)}>${t('captures.settings')}<//>
      </header>
      <div class="cap-body">
        ${setting ? html`<div class="cap-set"><${SettingRows} keys=${CAPTURE_KEYS} focus=${focus} /></div>` : null}
        ${body}
      </div>
    </main>
    <${Hints} list=${[items.length ? ['pad-bottom', t('captures.open')] : null, ['dpad', t('play.hint.choose')], ['pad-right', t('common.back')]]} />
    ${at >= 0 && items[at] ? html`<${Viewer} items=${items} at=${at} onMove=${setAt} onDelete=${() => remove(items[at])} onClose=${close} />` : null}`;
}
