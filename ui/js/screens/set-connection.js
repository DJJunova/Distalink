// Settings, "Connexion": the network of this PC, a measure of the way to a console, what happens
// when it weakens, and the accounts.
import { html, useState } from '../lib/preact.js';
import { useApp, useSession, useStreamerMode } from '../store.js';
import { t, typo } from '../lib/i18n.js';
import { fmtMs, fmtPct, fmtLink, fmtAgo, fmtNumber } from '../lib/format.js';
import { primaryAdapter, mainConsole, VERDICT_TONE, adapterLabel, mask, isPlayStation } from '../lib/domain.js';
import { runDiagnostic } from '../lib/actions.js';
import { href } from '../lib/router.js';
import { usePref } from '../lib/prefs.js';
import { sectionOf } from '../lib/settings-map.js';
import { Button, Badge, Progress, Stat, Notice } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Sheet } from '../components/sheet.js';
import { SettingRows, Pick } from '../components/row.js';
import { Accounts } from '../components/accounts.js';
import { LineChart, summarize } from '../components/charts.js';
import { PageRows, PageWays } from './settings.js';

function Adapter({ adapter, primary }) {
  const wifi = adapter.kind === 'wifi';
  const hide = useStreamerMode();
  const facts = [adapterLabel(adapter), wifi && adapter.ssid ? mask(adapter.ssid, hide) : null, fmtLink(adapter.linkMbps), wifi && typeof adapter.signalPct === 'number' ? t('network.adapter.signalValue', { pct: fmtPct(adapter.signalPct) }) : null];
  return html`<div class="r">
    <span class="r-icon"><${Icon} name=${wifi ? 'wifi' : 'ethernet'} size=${24} /></span>
    <div class="r-text">
      <span class="r-name">${adapter.name}${primary ? html` <${Badge}>${t('network.adapter.primary')}<//>` : null}</span>
      <span class="r-help">${facts.filter(Boolean).join(' · ')}</span>
      ${wifi ? html`<span class="r-help">${adapter.band === '2.4' ? t('network.adapter.band24') : t('network.adapter.wifiNote')}</span>` : null}
    </div>
    <div class="r-ctl"><span class="mono muted">${mask(adapter.ipv4, hide) || '–'}</span></div>
  </div>`;
}

/** The last measure, or the one under way. */
function useDiagnostic() {
  const [diag, target] = useSession((s) => [s.diag, s.diagTarget]);
  const last = usePref('lastDiag', null);
  const running = !!diag && diag.phase === 'running';
  // "failed" with a result: the console did not answer, and the result says what to check.
  // Without one, the measurement itself could not be made.
  const finished = !!diag && (diag.phase === 'done' || diag.phase === 'failed') && diag.result;
  return { diag, target, running, last, failed: !!diag && diag.phase === 'failed' && !diag.result, result: finished ? diag.result : last, at: last ? last.at : finished ? Date.now() : 0 };
}

const verdictOf = (result) => (result.reachable === false ? { tone: 'bad', label: t('verdict.unreachable') } : { tone: VERDICT_TONE[result.verdict], label: t(`verdict.${result.verdict}`) });

function Result({ result, at }) {
  const reachable = result.reachable !== false;
  const stats = summarize(result.samples || []);
  const verdict = verdictOf(result);
  return html`<div class="row"><${Badge} tone=${verdict.tone}>${verdict.label}<//><span class="muted small">${at ? t('network.diag.measured', { when: fmtAgo(at) }) : ''}</span></div>
    ${reachable
      ? html`<div class="stats">
          <${Stat} label=${t('metric.latency')} value=${fmtMs(result.latencyMs, 1)} sub=${stats ? t('network.diag.minMax', { min: fmtMs(stats.min, 1), max: fmtMs(stats.max, 1) }) : null} />
          <${Stat} label=${t('metric.jitter')} value=${fmtMs(result.jitterMs, 1)} />
          <${Stat} label=${t('metric.loss')} value=${fmtPct(result.lossPct, 1)} />
          <${Stat} label=${t('network.diag.link')} value=${typo(result.link || '–')} sub=${result.mtu ? `MTU ${fmtNumber(result.mtu)}` : null} />
        </div>
        ${result.samples && result.samples.length > 1 ? html`<${LineChart} samples=${result.samples} label=${t('network.diag.chartTitle')} />` : null}`
      : null}
    ${result.advice && result.advice.length
      ? html`<ol class="advice" aria-label=${t('network.diag.advice')}>${result.advice.map((line, i) => html`<li key=${i}><span class="advice-num">${i + 1}</span><span class="pretty">${typo(line)}</span></li>`)}</ol>`
      : null}`;
}

function Diagnostic() {
  const allConsoles = useApp((s) => s.consoles);
  const consoles = allConsoles.filter(isPlayStation);
  const selectedId = useSession((s) => s.selectedConsoleId);
  const hide = useStreamerMode();
  const { diag, target: measured, running, last, failed, result, at } = useDiagnostic();
  const [target, setTarget] = useState(() => mainConsole(consoles, (running && measured && measured.consoleId) || (last && last.consoleId) || selectedId)?.id || '');
  const options = consoles.map((c) => ({ value: c.id, label: c.name, sub: mask(c.host, hide) || t('consoles.noAddress') }));
  return html`<section class="g">
    <h2 class="g-head">${t('network.diag.title')}</h2>
    <p class="g-text">${t(allConsoles.length && !consoles.length ? 'network.diag.xbox' : 'network.diag.text')}</p>
    <div class="row diag-run">
      ${options.length > 1 ? html`<div class="grow"><${Pick} value=${target} options=${options} onChange=${setTarget} label=${t('network.diag.target')} disabled=${running} /></div>` : null}
      <${Button} size="lg" variant="primary" icon="activity" busy=${running} disabled=${running || !consoles.length} onClick=${() => runDiagnostic(target ? { consoleId: target } : {})}>${running ? t('network.measuring') : result ? t('network.diag.again') : t('network.runDiag')}<//>
    </div>
    ${running ? html`<div class="stack" role="status"><span>${diag.step ? typo(diag.step) : t('network.measuring')}</span><${Progress} value=${diag.progress} label=${t('network.measuring')} /></div>` : null}
    ${failed ? html`<${Notice} tone="bad" title=${t('network.diag.failedTitle')}>${t('network.diag.failedText')}<//>` : null}
    ${!running && !failed && result ? html`<${Result} result=${result} at=${at} />` : null}
  </section>`;
}

function NetworkPage() {
  const system = useApp((s) => s.system);
  const adapters = system.network || [];
  const primary = primaryAdapter(system);
  return html`${adapters.length
      ? html`<div class="rows">${adapters.map((a) => html`<${Adapter} key=${a.name} adapter=${a} primary=${a === primary && adapters.length > 1} />`)}</div>`
      : html`<${Notice} tone="warn" title=${t('network.noAdapterTitle')}>${t('network.noAdapterText')}<//>`}
    <${Diagnostic} />
    <section class="g">
      <h2 class="g-head">${t('network.explain.title')}</h2>
      <div class="rows">${['wired', 'wifi', 'traffic', 'console', 'away'].map(
        (id) => html`<div class="r" key=${id}><div class="r-text"><span class="r-name">${t(`network.explain.${id}.title`)}</span><span class="r-help">${t(`network.explain.${id}.text`)}</span></div></div>`,
      )}</div>
    </section>`;
}

/** The network in one line, and the way to its page. */
function Summary() {
  const system = useApp((s) => s.system);
  const { running, result } = useDiagnostic();
  const adapter = primaryAdapter(system);
  const verdict = result && !running ? verdictOf(result) : null;
  const measured = verdict && result.reachable !== false ? t('network.summary', { latency: fmtMs(result.latencyMs, 1), jitter: fmtMs(result.jitterMs, 1), loss: fmtPct(result.lossPct, 1) }) : t('network.diag.never');
  return html`<div class="rows"><a class="r r--way" href=${href('settings', 'connection', 'network')}>
    <span class="r-icon"><${Icon} name=${adapter && adapter.kind === 'wifi' ? 'wifi' : 'ethernet'} size=${24} /></span>
    <span class="r-text"><span class="r-name">${[adapterLabel(adapter), adapter && adapter.linkMbps > 0 ? fmtLink(adapter.linkMbps) : null].filter(Boolean).join(' · ')}${verdict ? html` <${Badge} tone=${verdict.tone}>${verdict.label}<//>` : null}</span><span class="r-help">${running ? t('network.measuring') : measured}</span></span>
    <${Icon} name="chevron-right" size=${19} strokeWidth=${2.4} />
  </a></div>`;
}

export function Connection({ page, focus }) {
  const section = sectionOf('connection');
  if (page) {
    return html`<${Sheet} id=${`connection/${page.id}`} title=${t(`set.connection.${page.id}`)} back=${href('settings', 'connection')}>
      ${page.own ? html`<${NetworkPage} />` : html`<${PageRows} section="connection" page=${page} focus=${focus} />`}
    <//>`;
  }
  return html`<${Sheet} id="connection" title=${t('set.connection')}>
    <${Summary} />
    <${SettingRows} keys=${section.main} focus=${focus} />
    <${Accounts} focus=${focus} />
    <${PageWays} section="connection" pages=${section.pages.filter((p) => !p.own).map((p) => p.id)} />
  <//>`;
}
