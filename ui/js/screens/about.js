// About: version and updates, protocol library, credits and licences, and the log viewer.
import { html, cx, useState, useEffect, useRef } from '../lib/preact.js';
import { call, on } from '../bridge.js';
import { useApp } from '../store.js';
import { t, has, typo } from '../lib/i18n.js';
import { fmtTimeSec, fmtAgo, fmtBytes, fmtPct } from '../lib/format.js';
import { openPath, copyText, reportError, run } from '../lib/actions.js';
import { fold } from '../lib/schema.js';
import { PageHeader, Button, Stat, Notice, EmptyState, Progress } from '../components/ui.js';
import { PageSettings } from '../components/setting-item.js';
import { Icon } from '../components/icon.js';
import { LogoGlyph } from '../components/logo.js';

// Where Distalink's own sources are published (shown in the credits, as its licence asks).
const SOURCE_URL = 'https://github.com/DJJunova/Distalink';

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

  return html`<section class="tile" aria-label=${t('about.logs.title')}>
    <div class="tile-head">
      <h2 class="label">${t('about.logs.title')}</h2>
      <${Button} icon="copy" disabled=${!shown.length} onClick=${() => copyText(asText())}>${t('about.logs.copy')}<//>
      <${Button} icon="folder" onClick=${() => openPath('logs')}>${t('about.openLogs')}<//>
    </div>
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
            : html`<p class="muted" style="padding:1.6rem">${status === 'loading' ? t('common.loading') : t('about.logs.empty')}</p>`}
        </div>`}
    <p class="muted small">${t('about.logs.shown', { shown: visible.length, total: lines.length })}</p>
  </section>`;
}

/**
 * Where the application stands with its updates, and what can be done about it: look for a
 * new version, install the one found. The host does the work (`app.update` in its state).
 */
function UpdateStatus({ app, streaming }) {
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

  return html`<div class="set-row set-row--stacked update-status" role="status">
    <div class="set-text">
      <span class="set-label">${title}</span>
      ${text ? html`<span class="set-help pretty">${text}</span>` : null}
      ${streaming && found ? html`<span class="set-help pretty">${t('about.update.afterStream')}</span>` : null}
    </div>
    ${downloading ? html`<${Progress} value=${u.progress || 0} label=${title} />` : null}
    <div class="row row--wrap">
      ${found && u.canInstall !== false
        ? html`<${Button} variant="primary" icon="download" busy=${downloading || installing} disabled=${downloading || installing || streaming} onClick=${() => run('app.update.install')}>${t('about.update.install')}<//>`
        : null}
      ${found && u.canInstall === false && u.url
        ? html`<${Button} variant="primary" iconEnd="external" onClick=${() => run('app.openExternal', { url: u.url })}>${t('about.update.download')}<//>`
        : null}
      <${Button} icon="refresh" busy=${checking} disabled=${checking || downloading || installing} onClick=${() => run('app.update.check')}>${t('about.update.check')}<//>
      ${u.url && found && u.canInstall !== false ? html`<${Button} variant="ghost" iconEnd="external" onClick=${() => run('app.openExternal', { url: u.url })}>${t('about.update.notes')}<//>` : null}
    </div>
  </div>`;
}

export function About({ route }) {
  const app = useApp((s) => s.app);
  const streaming = useApp((s) => !!s.stream && s.stream.phase !== 'idle');
  return html`<div class="page page--narrow">
    <${PageHeader} title=${t('about.title')} subtitle=${t('about.subtitle')} />

    <section class="tile" aria-label=${t('about.app')}>
      <div class="row row--wrap">
        <span class="brand-mark" style="width:4.4rem;height:4.4rem"><${LogoGlyph} /></span>
        <div class="grow">
          <h2 class="display" style="font-size:2.6rem">${app.name}</h2>
          <p class="muted">${t('about.tagline')}</p>
        </div>
        <${Button} icon="folder" onClick=${() => openPath('data')}>${t('about.openData')}<//>
      </div>
      <div class="stats stats--2">
        <${Stat} label=${t('about.version')} value=${app.version} />
        <${Stat} label=${t('about.protocol')} value=${app.protocol} />
      </div>
      ${app.mock ? html`<${Notice} icon="info">${t('about.mock')}<//>` : null}
    </section>

    <${PageSettings}
      sectionId="about"
      focusKey=${route.query.focus || null}
      intros=${{ updates: html`<${UpdateStatus} app=${app} streaming=${streaming} />` }}
    />

    <section class="tile" aria-label=${t('about.credits.title')}>
      <h2 class="label">${t('about.credits.title')}</h2>
      <div class="explain">
        <div class="explain-item">
          <h3>${t('about.credits.app.title')}</h3>
          <p class="muted pretty">${t('about.credits.app.text')}</p>
          <div class="row row--wrap row--tight" style="margin-top:0.8rem">
            <${Button} iconEnd="external" onClick=${() => run('app.openExternal', { url: SOURCE_URL })}>${t('about.credits.app.source')}<//>
            <${Button} iconEnd="external" onClick=${() => run('app.openExternal', { url: `${SOURCE_URL}/issues` })}>${t('about.credits.app.issues')}<//>
          </div>
        </div>
        <div class="explain-item">
          <h3>${t('about.credits.protocol.title')}</h3>
          <p class="muted pretty">${t('about.credits.protocol.text', { protocol: app.protocol })}</p>
          <div class="row row--wrap row--tight" style="margin-top:0.8rem">
            <${Button} iconEnd="external" onClick=${() => run('app.openExternal', { url: 'https://github.com/chiaki-ng/chiaki-ng' })}>${t('about.credits.protocol.project')}<//>
            <${Button} iconEnd="external" onClick=${() => run('app.openExternal', { url: 'https://www.gnu.org/licenses/agpl-3.0.html' })}>${t('about.credits.protocol.licence')}<//>
          </div>
        </div>
        <div class="explain-item">
          <h3>${t('about.credits.xbox.title')}</h3>
          <p class="muted pretty">${t('about.credits.xbox.text')}</p>
          <div class="row row--wrap row--tight" style="margin-top:0.8rem">
            <${Button} iconEnd="external" onClick=${() => run('app.openExternal', { url: 'https://github.com/unknownskl/greenlight' })}>${t('about.credits.xbox.project')}<//>
            <${Button} iconEnd="external" onClick=${() => run('app.openExternal', { url: 'https://github.com/paullouisageneau/libdatachannel' })}>${t('about.credits.xbox.webrtc')}<//>
          </div>
        </div>
        <div class="explain-item">
          <h3>${t('about.credits.tech.title')}</h3>
          <p class="muted pretty">${t('about.credits.tech.text')}</p>
        </div>
        <div class="explain-item">
          <h3>${t('about.credits.sony.title')}</h3>
          <p class="muted pretty">${t('about.credits.sony.text')}</p>
        </div>
        <div class="explain-item">
          <h3>${t('about.credits.fonts.title')}</h3>
          <p class="muted pretty">${t('about.credits.fonts.text')}</p>
        </div>
        <div class="explain-item">
          <h3>${t('about.credits.ui.title')}</h3>
          <p class="muted pretty">${t('about.credits.ui.text')}</p>
        </div>
      </div>
    </section>

    <${LogViewer} />
  </div>`;
}
