// Small charts: one series each, thin marks, a hover/focus read-out, a text summary for
// assistive tech. Marks use ink; only anomalies take the reserved warning colour.
import { html, cx, useState, useRef, useLayoutEffect } from '../lib/preact.js';
import { fmtMs, fmtNumber } from '../lib/format.js';
import { t } from '../lib/i18n.js';

export function summarize(samples) {
  if (!samples || !samples.length) return null;
  const sum = samples.reduce((a, b) => a + b, 0);
  return { min: Math.min(...samples), max: Math.max(...samples), avg: sum / samples.length, count: samples.length };
}

function useWidth(ref) {
  const [width, setWidth] = useState(0);
  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return undefined;
    const update = () => setWidth(el.clientWidth);
    update();
    const ro = new ResizeObserver(update);
    ro.observe(el);
    return () => ro.disconnect();
  }, []);
  return width;
}

function niceMax(value) {
  if (value <= 0) return 1;
  const pow = 10 ** Math.floor(Math.log10(value));
  const n = value / pow;
  const step = n <= 1 ? 1 : n <= 2 ? 2 : n <= 5 ? 5 : 10;
  return step * pow;
}

/**
 * Line chart for one series over evenly spaced samples (latency in ms).
 * A crosshair snaps to the nearest sample; the read-out shows its value.
 */
export function LineChart({ samples, height = 180, label, unit = 'ms' }) {
  const ref = useRef(null);
  const width = useWidth(ref);
  const [hover, setHover] = useState(null);
  const data = samples || [];
  const stats = summarize(data);
  const padL = 44;
  const padR = 14;
  const padT = 12;
  const padB = 24;
  const w = Math.max(120, width);
  const plotW = w - padL - padR;
  const plotH = height - padT - padB;
  const top = niceMax(Math.max(...data, 1) * 1.1);
  const x = (i) => padL + (data.length > 1 ? (i / (data.length - 1)) * plotW : plotW / 2);
  const y = (v) => padT + plotH - (v / top) * plotH;
  const points = data.map((v, i) => `${x(i).toFixed(1)},${y(v).toFixed(1)}`).join(' ');
  const ticks = [0, top / 2, top];
  const fmt = (v) => `${fmtNumber(v, v % 1 === 0 ? 0 : 1)} ${unit}`;
  const summary = stats
    ? t('chart.latencySummary', { count: stats.count, avg: fmtMs(stats.avg, 1), max: fmtMs(stats.max, 1) })
    : t('chart.noData');

  const onMove = (e) => {
    if (data.length < 2) return;
    const rect = ref.current.getBoundingClientRect();
    const px = e.clientX - rect.left;
    const i = Math.max(0, Math.min(data.length - 1, Math.round(((px - padL) / plotW) * (data.length - 1))));
    setHover(i);
  };

  return html`<div
    class="chart"
    ref=${ref}
    role="img"
    aria-label=${label ? `${label}. ${summary}` : summary}
    onPointerMove=${onMove}
    onPointerLeave=${() => setHover(null)}
  >
    ${width > 0
      ? html`<svg viewBox=${`0 0 ${w} ${height}`} style=${`height:${height}px`} aria-hidden="true">
          ${ticks.map(
            (v) => html`<g key=${v}>
              <line class="chart-grid" x1=${padL} x2=${w - padR} y1=${y(v)} y2=${y(v)} />
              <text class="chart-axis" x=${padL - 8} y=${y(v) + 4} text-anchor="end">${fmtNumber(v, v % 1 === 0 ? 0 : 1)}</text>
            </g>`,
          )}
          <text class="chart-axis" x=${padL} y=${height - 4}>${t('chart.axis.start')}</text>
          <text class="chart-axis" x=${w - padR} y=${height - 4} text-anchor="end">${t('chart.axis.end', { unit })}</text>
          ${data.length > 1
            ? html`<polygon class="chart-area" points=${`${padL},${padT + plotH} ${points} ${x(data.length - 1)},${padT + plotH}`} />
                <polyline class="chart-line" points=${points} />`
            : null}
          ${hover !== null
            ? html`<line class="chart-cross" x1=${x(hover)} x2=${x(hover)} y1=${padT} y2=${padT + plotH} />
                <circle class="chart-dot" cx=${x(hover)} cy=${y(data[hover])} r="5" />`
            : data.length
              ? html`<circle class="chart-dot" cx=${x(data.length - 1)} cy=${y(data[data.length - 1])} r="4" />`
              : null}
        </svg>`
      : null}
    ${hover !== null
      ? html`<div class="chart-tip" style=${`left:${x(hover)}px;top:${y(data[hover])}px`}>
          <strong>${fmt(data[hover])}</strong> · ${t('chart.sample', { i: hover + 1, n: data.length })}
        </div>`
      : null}
  </div>`;
}
