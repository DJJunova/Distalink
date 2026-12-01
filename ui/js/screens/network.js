// Network: adapters, a diagnostic towards a console (progress, latency chart, verdict and
// advice from the host), and a plain explanation of what makes a stream stable.
import { html, cx, useState } from '../lib/preact.js';
import { useApp, useSession, useStreamerMode } from '../store.js';
import { t, typo } from '../lib/i18n.js';
import { fmtMs, fmtPct, fmtLink, fmtAgo, fmtNumber } from '../lib/format.js';
import { primaryAdapter, mainConsole, VERDICT_TONE, adapterLabel, mask, isXbox } from '../lib/domain.js';
import { runDiagnostic } from '../lib/actions.js';
import { href } from '../lib/router.js';
import { usePref } from '../lib/prefs.js';
import { PageHeader, Button, ButtonLink, Chip, Meter, Progress, Stat, Notice } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Select } from '../components/popover.js';
import { LineChart, summarize } from '../components/charts.js';
import { settingHref } from './settings.js';

function AdapterCard({ adapter, primary }) {
  const wifi = adapter.kind === 'wifi';
  const hide = useStreamerMode();
  return html`<article class="tile adapter" aria-label=${adapter.name}>
    <div class="row row--top">
      <span class="pad-card-icon"><${Icon} name=${wifi ? 'wifi' : 'ethernet'} size=${24} /></span>
      <div class="grow">
        <h3 class="adapter-name display">${adapter.name}</h3>
        <p class="muted">${adapterLabel(adapter)}${wifi && adapter.ssid ? ` · ${mask(adapter.ssid, hide)}` : ''}</p>
      </div>
      ${primary ? html`<${Chip} tone="accent" small dot=${false}>${t('network.adapter.primary')}<//>` : null}
    </div>
    <div class="stats stats--2">
      <${Stat} label=${t('network.adapter.link')} value=${fmtLink(adapter.linkMbps)} />
      <${Stat} label=${t('network.adapter.ip')} value=${html`<span class=${cx('mono', !hide && 'selectable')}>${mask(adapter.ipv4, hide) || '–'}</span>`} />
    </div>
    ${wifi && typeof adapter.signalPct === 'number'
      ? html`<div class="battery-row">
          <span class="muted small">${t('network.adapter.signal')}</span>
          <${Meter} value=${adapter.signalPct} tone=${adapter.signalPct < 40 ? 'bad' : adapter.signalPct < 60 ? 'warn' : null} label=${t('network.adapter.signalValue', { pct: fmtPct(adapter.signalPct) })} />
          <span class="strong">${fmtPct(adapter.signalPct)}</span>
        </div>`
      : null}
    ${wifi
      ? html`<p class="muted small pretty">${adapter.band === '2.4' ? t('network.adapter.band24') : t('network.adapter.wifiNote')}</p>`
      : html`<p class="muted small pretty">${t('network.adapter.ethernetNote')}</p>`}
  </article>`;
}

function DiagResult({ result, at }) {
  const reachable = result.reachable !== false;
  const stats = summarize(result.samples || []);
  return html`<div class="stack stack--loose">
    <div class="row row--wrap">
      <${Chip} tone=${reachable ? VERDICT_TONE[result.verdict] : 'bad'}>${reachable ? t(`verdict.${result.verdict}`) : t('verdict.unreachable')}<//>
      <span class="muted small">${at ? t('network.diag.measured', { when: fmtAgo(at) }) : ''}</span>
    </div>
    ${reachable
      ? html`<div class="stats stats--4">
            <${Stat} label=${t('metric.latency')} value=${fmtMs(result.latencyMs, 1)} sub=${stats ? t('network.diag.minMax', { min: fmtMs(stats.min, 1), max: fmtMs(stats.max, 1) }) : null} />
            <${Stat} label=${t('metric.jitter')} value=${fmtMs(result.jitterMs, 1)} />
            <${Stat} label=${t('metric.loss')} value=${fmtPct(result.lossPct, 1)} />
            <${Stat} label=${t('network.diag.link')} value=${typo(result.link || '–')} sub=${result.mtu ? `MTU ${fmtNumber(result.mtu)}` : null} />
          </div>
          ${result.samples && result.samples.length > 1
            ? html`<figure class="stack stack--tight">
                <figcaption class="label">${t('network.diag.chartTitle')}</figcaption>
                <${LineChart} samples=${result.samples} label=${t('network.diag.chartTitle')} />
                <details class="chart-table">
                  <summary>${t('network.diag.showValues')}</summary>
                  <p class="mono selectable">${result.samples.map((v) => fmtNumber(v, 1)).join(' · ')}</p>
                </details>
              </figure>`
            : null}`
      : null}
    ${result.advice && result.advice.length
      ? html`<div>
          <h3 class="label" style="margin-bottom:0.8rem">${t('network.diag.advice')}</h3>
          <ol class="advice">${result.advice.map((line, i) => html`<li key=${i}><span class="advice-num">${i + 1}</span><span class="pretty">${typo(line)}</span></li>`)}</ol>
        </div>`
      : null}
  </div>`;
}

export function Network() {
  const [system, allConsoles] = useApp((s) => [s.system, s.consoles]);
  const consoles = allConsoles.filter((c) => !isXbox(c));
  const hide = useStreamerMode();
  const [diag, diagTarget, selectedId] = useSession((s) => [s.diag, s.diagTarget, s.selectedConsoleId]);
  const last = usePref('lastDiag', null);
  const initialId = diag?.phase === 'running' ? diagTarget?.consoleId : last?.consoleId;
  const [target, setTarget] = useState(() => mainConsole(consoles, initialId || selectedId)?.id || '');
  const adapters = (system && system.network) || [];
  const primary = primaryAdapter(system);
  const running = diag && diag.phase === 'running';
  // "failed" with a result: the console did not answer, and the result says what to check.
  // Without one, the measurement itself could not be made.
  const finished = diag && (diag.phase === 'done' || diag.phase === 'failed') && diag.result;
  const failed = diag && diag.phase === 'failed' && !diag.result;
  const result = finished ? diag.result : last;
  const resultAt = last ? last.at : finished ? Date.now() : 0;
  const options = consoles.map((c) => ({ value: c.id, label: c.name, sub: mask(c.host, hide) || t('consoles.noAddress') }));

  return html`<div class="page page--narrow">
    <${PageHeader} title=${t('nav.network')} subtitle=${t('network.subtitle')}>
      <${ButtonLink} href=${href('settings', 'network')} icon="settings">${t('network.settingsLink')}<//>
    <//>

    <section class="stack" aria-label=${t('network.adapters')}>
      <h2 class="label">${t('network.adapters')}</h2>
      ${adapters.length
        ? html`<div class="cards cards--wide">${adapters.map((a) => html`<${AdapterCard} key=${a.name} adapter=${a} primary=${a === primary && adapters.length > 1} />`)}</div>`
        : html`<${Notice} tone="warn" title=${t('network.noAdapterTitle')}>${t('network.noAdapterText')}<//>`}
    </section>

    <section class="tile" aria-label=${t('network.diag.title')}>
      <div class="tile-head">
        <h2 class="label">${t('network.diag.title')}</h2>
      </div>
      <p class="muted pretty">${t('network.diag.text')}</p>
      ${allConsoles.some(isXbox) ? html`<p class="muted small pretty">${t('network.diag.xbox')}</p>` : null}
      <div class=${cx('row', 'row--wrap', 'diag-run')}>
        ${options.length
          ? html`<${Select} value=${target} options=${options} onChange=${setTarget} label=${t('network.diag.target')} disabled=${running} />`
          : null}
        <${Button} variant="primary" icon="activity" busy=${running} onClick=${() => runDiagnostic(target ? { consoleId: target } : {})}>
          ${running ? t('network.measuring') : result ? t('network.diag.again') : t('network.runDiag')}
        <//>
      </div>
      ${running
        ? html`<div class="stack stack--tight" role="status">
            <span class="strong">${diag.step ? typo(diag.step) : t('network.measuring')}</span>
            <${Progress} value=${diag.progress} label=${t('network.measuring')} />
          </div>`
        : null}
      ${failed ? html`<${Notice} tone="bad" title=${t('network.diag.failedTitle')}>${t('network.diag.failedText')}<//>` : null}
      ${!running && !failed && result ? html`<${DiagResult} result=${result} at=${resultAt} />` : null}
      ${!running && !result && !failed ? html`<p class="muted small">${t('network.diag.never')}</p>` : null}
    </section>

    <section class="tile" aria-label=${t('network.explain.title')}>
      <h2 class="label">${t('network.explain.title')}</h2>
      <div class="explain">
        ${['wired', 'wifi', 'traffic', 'console', 'away'].map(
          (id) => html`<div class="explain-item" key=${id}>
            <h3>${t(`network.explain.${id}.title`)}</h3>
            <p class="muted pretty">${t(`network.explain.${id}.text`)}</p>
          </div>`,
        )}
      </div>
      <div class="row row--wrap" style="margin-top:0.8rem">
        <${ButtonLink} href=${settingHref('net.wifiStreamingMode')} iconEnd="arrow-right">${t('network.explain.gameMode')}<//>
        <${ButtonLink} href=${href('profiles')} iconEnd="arrow-right">${t('network.explain.profiles')}<//>
      </div>
    </section>
  </div>`;
}
