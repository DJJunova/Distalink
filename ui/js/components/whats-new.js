// The first time a new version runs: its patch notes, once.
import { html, useState, useEffect } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t } from '../lib/i18n.js';
import { fmtDateLong } from '../lib/format.js';
import { getPref, setPref } from '../lib/prefs.js';
import { href, navigate } from '../lib/router.js';
import { loadReleaseNotes, newSince, compareVersions } from '../lib/release-notes.js';
import { Modal } from './modal.js';
import { Button } from './ui.js';
import { ReleaseText } from './release-text.js';

/** The last version whose patch notes the user has seen (a UI-owned value). */
const SEEN = 'notes.seen';

export function WhatsNew() {
  const [version, firstRun] = useApp((s) => [s.app.version, s.app.firstRun === true]);
  const [news, setNews] = useState([]);

  useEffect(() => {
    const seen = getPref(SEEN, null);
    if (!version || seen === version) return undefined;
    // Nothing is new to somebody who just arrived, nor after going back to an older version.
    if (firstRun || (seen && compareVersions(version, seen) < 0)) {
      setPref(SEEN, version);
      return undefined;
    }
    let alive = true;
    const show = (releases) => {
      const list = newSince(releases, version, seen);
      if (alive && list.length) setNews(list);
      return list.length > 0;
    };
    // The host kept them when it found this version; otherwise GitHub is asked. No answer:
    // the next start tries again.
    loadReleaseNotes('no').then((releases) => show(releases) || !alive || loadReleaseNotes('auto').then(show));
    return () => {
      alive = false;
    };
  }, [version, firstRun]);

  if (!news.length) return null;
  const close = () => {
    setPref(SEEN, version);
    setNews([]);
  };
  const several = news.length > 1;
  return html`<${Modal}
    title=${t('notes.whatsNew', { version })}
    subtitle=${several ? null : fmtDateLong(Date.parse(news[0].publishedAt))}
    icon="sparkles"
    size="lg"
    onClose=${close}
    footer=${html`<${Button} onClick=${() => { close(); navigate(href('settings', 'app', 'notes')); }}>${t('notes.all')}<//>
      <${Button} variant="primary" autofocus onClick=${close}>${t('notes.continue')}<//>`}
  >
    ${news.map((r) => html`<section key=${r.version} class="note-part">
      ${several ? html`<h3 class="display note-version">${r.name || r.version}</h3>` : null}
      <${ReleaseText} release=${r} top=${several ? 3 : 2} />
    </section>`)}
  <//>`;
}
