// Settings, "Application": its updates, its language, the lookout, the journal, what each
// version brought, and what it is made of.
import { html, cx, useState, useEffect, useRef } from '../lib/preact.js';
import { call, on } from '../bridge.js';
import { useApp } from '../store.js';
import { t, has, typo } from '../lib/i18n.js';
import { fmtTimeSec, fmtAgo, fmtBytes, fmtPct, fmtNumber, fmtDateLong } from '../lib/format.js';
import { openPath, copyText, reportError, resetSetting, run } from '../lib/actions.js';
import { confirmDialog } from '../lib/dialogs.js';
import { fold } from '../lib/schema.js';
import { href } from '../lib/router.js';
import { useStoreValue } from '../lib/mini-store.js';
import { notesStore, loadReleaseNotes, compareVersions, RELEASES_URL } from '../lib/release-notes.js';
import { sectionOf } from '../lib/settings-map.js';
import { dlss5Size, removeDlss5 } from '../lib/smoothness.js';
import { Button, Badge, Notice, EmptyState, Progress, Spinner } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { LogoGlyph } from '../components/logo.js';
import { ReleaseText } from '../components/release-text.js';
import { Sheet } from '../components/sheet.js';
import { SettingRows, useFound } from '../components/row.js';
import { PageRows, PageWays } from './settings.js';

// Where Distalink's own sources are published (shown in the credits, as its licence asks).
const SOURCE_URL = 'https://github.com/DJJunova/Distalink';

// ------------------------------------------------------------------ the journal
// Every log line gets a number as it arrives: what identifies its row, and what tells the
// view that a new line came in once it shows as many lines as it can.
let lineNumber = 0;
const numbered = (line) => {
  if (line && line.n === undefined) line.n = ++lineNumber;
  return line;
};

const LEVELS = ['error', 'warning', 'info', 'debug'];
const MAX_LINES = 1500;

function LogViewer() {
  const [lines, setLines] = useState([]);
  const [status, setStatus] = useState('loading');
  const [levels, setLevels] = useState({ error: true, warning: true, info: true, debug: false });
  const [query, setQuery] = useState('');
  const [follow, setFollow] = useState(true);
  const boxRef = useRef(null);
  const buffer = useRef([]);

  useEffect(() => {
    let alive = true;
    let timer = 0;
    call('logs.tail', { lines: 500 }).then(
      (result) => {
        if (!alive) return;
        buffer.current = [...(Array.isArray(result) ? result : []).map(numbered), ...buffer.current].slice(-MAX_LINES);
        setLines(buffer.current);
        setStatus('ready');
      },
      (err) => {
        if (!alive) return;
        setStatus(err && err.code === 'not_implemented' ? 'soon' : 'error');
        if (!err || err.code !== 'not_implemented') reportError(err);
      },
    );
    // New lines are batched so a burst of logs costs one render.
    const off = on('log', (line) => {
      if (!line) return;
      buffer.current.push(numbered(line));
      if (buffer.current.length > MAX_LINES) buffer.current.splice(0, buffer.current.length - MAX_LINES);
      if (!timer) {
        timer = setTimeout(() => {
          timer = 0;
          if (alive) setLines([...buffer.current]);
        }, 250);
      }
    });
    return () => {
      alive = false;
      clearTimeout(timer);
      off();
    };
  }, []);

  const needle = fold(query);
  const shown = lines.filter((l) => levels[l.level] !== false && (!needle || fold(`${l.source} ${l.message}`).includes(needle)));
  const visible = shown.slice(-600);

  // (by the last line shown: once the view is full its length no longer changes)
  const lastShown = visible.length ? visible[visible.length - 1].n : 0;
  useEffect(() => {
    const box = boxRef.current;
    if (follow && box) box.scrollTop = box.scrollHeight;
  }, [lastShown, visible.length, follow, status]);

  const asText = () => shown.map((l) => `${new Date(l.time).toISOString()} [${l.level}] ${l.source}: ${l.message}`).join('\n');

  return html`<section class="g" aria-label=${t('about.logs.title')}>
    <div class="g-head"><h2>${t('about.logs.title')}</h2><em>
      <${Button} size="sm" icon="copy" disabled=${!shown.length} onClick=${() => copyText(asText())}>${t('about.logs.copy')}<//>
      <${Button} size="sm" icon="folder" onClick=${() => openPath('logs')}>${t('about.openLogs')}<//>
    </em></div>
    <div class="row row--wrap log-tools">
      <div class="row row--tight row--wrap" role="group" aria-label=${t('about.logs.levels')}>
        ${LEVELS.map(
          (level) => html`<button
            key=${level}
            type="button"
            class=${cx('btn', 'btn--sm', `log-level log-level--${level}`)}
            aria-pressed=${levels[level] ? 'true' : 'false'}
            onClick=${() => setLevels({ ...levels, [level]: !levels[level] })}
          >${t(`about.logs.level.${level}`)}</button>`,
        )}
      </div>
      <div class="input-wrap grow" style="min-width:18rem">
        <${Icon} name="search" size=${18} />
        <input type="search" class="input" value=${query} placeholder=${t('about.logs.filter')} aria-label=${t('about.logs.filter')} spellcheck=${false} onInput=${(e) => setQuery(e.target.value)} />
      </div>
      <button type="button" class="btn btn--sm" aria-pressed=${follow ? 'true' : 'false'} onClick=${() => setFollow(!follow)}>${t('about.logs.follow')}</button>
    </div>
    ${status === 'soon'
      ? html`<${EmptyState} icon="clock" title=${t('common.soonTitle')} text=${t('about.logs.soon')} />`
      : html`<div
          class="log-box selectable"
          ref=${boxRef}
          role="log"
          aria-label=${t('about.logs.title')}
          tabindex="0"
          onScroll=${(e) => {
            const el = e.currentTarget;
            const atEnd = el.scrollHeight - el.scrollTop - el.clientHeight < 24;
            if (atEnd !== follow) setFollow(atEnd);
          }}
        >
          ${visible.length
            ? visible.map(
                (l) => html`<div class=${`log-line log-line--${l.level}`} key=${l.n}>
                  <span class="log-time">${fmtTimeSec(l.time)}</span>
                  <span class="log-tag">${t(`about.logs.short.${l.level}`)}</span>
                  <span class="log-src">${l.source}</span>
                  <span class="log-msg">${l.message}</span>
                </div>`,
              )
            : html`<p class="muted" >${status === 'loading' ? t('common.loading') : t('about.logs.empty')}</p>`}
        </div>`}
    <p class="muted small">${t('about.logs.shown', { shown: visible.length, total: lines.length })}</p>
  </section>`;
}

// ------------------------------------------------------------------ the updates
/** Where the application stands with its updates, and what can be done about it ("app.update"). */
function UpdateStatus() {
  const [app, streaming] = useApp((s) => [s.app, !!s.stream && s.stream.phase !== 'idle']);
  const u = app.update || { state: 'idle' };
  const checking = u.state === 'checking';
  const downloading = u.state === 'downloading';
  const installing = u.state === 'installing';
  const found = u.state === 'available' || u.state === 'ready' || downloading;
  let title;
  let text = '';
  if (checking) title = t('about.update.checking');
  else if (u.state === 'upToDate') {
    title = t('about.update.upToDate');
    text = u.checkedAt ? t('about.update.checkedAt', { when: fmtAgo(u.checkedAt) }) : '';
  } else if (u.state === 'available') {
    title = t('about.update.available', { version: u.latest });
    text = u.sizeBytes ? t('about.update.size', { size: fmtBytes(u.sizeBytes) }) : '';
  } else if (downloading) title = t('about.update.downloading', { version: u.latest, pct: fmtPct((u.progress || 0) * 100) });
  else if (u.state === 'ready') {
    title = t('about.update.ready', { version: u.latest });
    text = u.installAtExit ? t('about.update.readyAtExit') : '';
  } else if (installing) title = t('about.update.installing', { version: u.latest });
  else if (u.state === 'error') {
    title = t('about.update.failed');
    text = has(`about.update.error.${u.error}`) ? t(`about.update.error.${u.error}`) : typo(u.message || '');
  } else title = t('about.update.never');
  if (found && u.canInstall === false) text = [text, t('about.update.manual')].filter(Boolean).join(' ');

  return html`<div class="r" role="status">
    <span class="r-icon"><${LogoGlyph} /></span>
    <div class="r-text">
      <span class="r-name">Distalink ${app.version}</span>
      <span class="r-help">${title}${text ? html`<br />${text}` : null}${streaming && found ? html`<br />${t('about.update.afterStream')}` : null}</span>
      ${downloading ? html`<span class="r-acts"><${Progress} value=${u.progress || 0} label=${title} /></span>` : null}
    </div>
    <div class="r-ctl">
      ${found && u.canInstall !== false ? html`<${Button} size="sm" variant="primary" icon="download" busy=${downloading || installing} disabled=${downloading || installing || streaming} onClick=${() => run('app.update.install')}>${t('about.update.install')}<//>` : null}
      ${found && u.canInstall === false && u.url ? html`<${Button} size="sm" variant="primary" iconEnd="external" onClick=${() => run('app.openExternal', { url: u.url })}>${t('about.update.download')}<//>` : null}
      ${found ? null : html`<${Button} size="sm" icon="refresh" busy=${checking} disabled=${checking || installing} onClick=${() => run('app.update.check')}>${t('about.update.check')}<//>`}
    </div>
  </div>`;
}

// ------------------------------------------------------------------ what each version brought
function Release({ release, current, startOpen }) {
  const [open, setOpen] = useState(startOpen);
  const order = compareVersions(release.version, current);
  return html`<details class="note" open=${open} onToggle=${(e) => setOpen(e.currentTarget.open)}>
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

function NotesPage() {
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
    body = html`<${EmptyState} icon="globe" title=${t('notes.failedTitle')} text=${t('notes.failedText')}>${actions}<//>`;
  } else body = html`<div class="row" role="status"><${Spinner} /><span class="muted">${t('common.loading')}</span></div>`;
  return body;
}

// ------------------------------------------------------------------ what it is made of
const open = (url) => () => run('app.openExternal', { url });
const CREDITS = [
  { id: 'app', links: [['app.source', SOURCE_URL], ['app.issues', `${SOURCE_URL}/issues`]] },
  { id: 'protocol', links: [['protocol.project', 'https://github.com/chiaki-ng/chiaki-ng'], ['protocol.licence', 'https://www.gnu.org/licenses/agpl-3.0.html']] },
  { id: 'xbox', links: [['xbox.project', 'https://github.com/unknownskl/greenlight'], ['xbox.webrtc', 'https://github.com/paullouisageneau/libdatachannel']] },
  { id: 'tech' }, { id: 'sony' }, { id: 'fonts' }, { id: 'ui' },
];

function AboutPage() {
  const app = useApp((s) => s.app);
  return html`<div class="row">
      <span class="about-mark"><${LogoGlyph} /></span>
      <div class="grow"><p class="strong" style="font-size:2.2rem">${app.name} ${app.version}</p><p class="muted">${t('about.tagline')}</p></div>
      <${Button} size="sm" icon="folder" onClick=${() => openPath('data')}>${t('about.openData')}<//>
    </div>
    ${app.mock ? html`<${Notice}>${t('about.mock')}<//>` : null}
    <div class="rows">${CREDITS.map(
      ({ id, links }) => html`<div class="r" key=${id}><div class="r-text"><span class="r-name">${t(`about.credits.${id}.title`)}</span><span class="r-help">${t(`about.credits.${id}.text`, { protocol: app.protocol })}</span>
        ${links ? html`<span class="r-acts row row--wrap row--tight">${links.map(([label, url]) => html`<${Button} key=${label} size="sm" iconEnd="external" onClick=${open(url)}>${t(`about.credits.${label}`)}<//>`)}</span>` : null}</div></div>`,
    )}</div>`;
}

const OWN = { notes: NotesPage, about: AboutPage };

// ------------------------------------------------------------------ the lookout, and this PC
function WatchWhat() {
  const key = useApp((s) => s.settings['hotkey.watch']);
  return html`<p class="sheet-note">${key ? t('watch.what', { key: key.replace(/\+/g, '\u00a0+\u00a0') }) : t('watch.what.menu')}</p>`;
}

// What the graphics card can do, by the name it has there when it has one.
const DOES = [['vsrSdk'], ['vsrDriver'], ['rtxHdr'], ['dlss'], ['dlss5'], ['fsr', 'fsrName'], ['xess', 'xessName'], ['vfg'], ['reflex'], ['hevc'], ['hevc10']];

function ThisPc({ focus }) {
  const [{ gpu, display }, app] = useApp((s) => [s.system, s.app]);
  const file = useRef(null);
  const found = focus === 'dlss5.file';
  useFound(file, found);
  const size = dlss5Size(app);
  const pending = gpu.rtxPending || gpu.upscalersPending;
  useEffect(() => {
    if (pending) run('system.probeGraphics');
  }, [pending]);
  const list = DOES.filter(([key]) => gpu[key]).map(([key, name]) => (name && gpu[name]) || t(key === 'dlss5' ? 'upscaler.dlss5.short' : `cap.gpu.${key}`)).join(', ');
  const line = (icon, name, help) => html`<div class="r"><span class="r-icon"><${Icon} name=${icon} size=${24} /></span><div class="r-text"><span class="r-name selectable">${name}</span><span class="r-help">${help}</span></div></div>`;
  return html`<section class="g"><h2 class="g-head">${t('pc.title')}</h2><div class="rows">
    ${line('frames', gpu.name, pending ? t('settings.graphicsDetecting') : t('pc.gpu.does', { list }))}
    ${line('monitor', t('pc.display', { w: display.width, h: display.height, hz: fmtNumber(display.refreshHz) }), t('pc.display.more', { scale: Math.round(display.scale * 100), bits: display.bits, hdr: display.hdr ? t('pc.display.hdr') : '' }))}
    ${size ? html`<div class=${cx('r', found && 'r--found')} ref=${file}><span class="r-icon"><${Icon} name="download" size=${24} /></span><div class="r-text"><span class="r-name">${t('dlss5.file')}</span><span class="r-help">${t('dlss5.file.help', { size })}</span></div><div class="r-ctl"><${Button} size="sm" icon="trash" onClick=${() => removeDlss5(size)}>${t('common.delete')}<//></div></div>` : null}
  </div></section>`;
}

function ResetAll({ focus }) {
  const ref = useRef(null);
  const found = focus === 'settings.resetAll.title';
  useFound(ref, found);
  const ask = async () => {
    if (await confirmDialog({ title: t('settings.resetAll.title'), text: t('settings.resetAll.text'), confirmLabel: t('settings.resetAll.confirm'), danger: true })) resetSetting();
  };
  return html`<div class=${cx('r', found && 'r--found')} ref=${ref}><div class="r-text"><span class="r-name">${t('settings.resetAll.title')}</span><span class="r-help">${t('settings.resetAll.help')}</span></div><div class="r-ctl"><${Button} size="sm" variant="danger" icon="reset" onClick=${ask}>${t('settings.resetAll.button')}<//></div></div>`;
}

export function Application({ page, focus }) {
  const section = sectionOf('app');
  if (page) {
    const Own = OWN[page.id];
    return html`<${Sheet} id=${`app/${page.id}`} title=${t(`set.app.${page.id}`)} back=${href('settings', 'app')} end=${page.id === 'notes' ? html`<${Button} size="sm" iconEnd="external" onClick=${open(RELEASES_URL)}>${t('notes.onGithub')}<//>` : null}>
      ${page.id === 'watch' ? html`<${WatchWhat} />` : page.id === 'journal' ? html`<${ThisPc} focus=${focus} />` : null}
      ${Own ? html`<${Own} />` : html`<${PageRows} section="app" page=${page} focus=${focus} />`}
      ${page.id === 'journal' ? html`<${LogViewer} />` : null}
    <//>`;
  }
  return html`<${Sheet} id="app" title=${t('set.app')}>
    <${SettingRows} keys=${section.main} focus=${focus} before=${html`<${UpdateStatus} />`} after=${html`<${ResetAll} focus=${focus} />`} />
    <${PageWays} section="app" pages=${section.pages.map((p) => p.id)} />
  <//>`;
}
