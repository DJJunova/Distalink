// The HUD: the statistics over the picture. The structure renders once per mode; the numbers are patched
// straight into the DOM from "stream.stats" events, so playing never re-renders anything.
import { html, useEffect, useRef } from '../lib/preact.js';
import { t } from '../lib/i18n.js';
import { fmtNumber, fmtFps, fmtMs, fmtMbps, fmtPct, fmtKbpsAsMbps } from '../lib/format.js';
import { onStats, latestStats, series, troubleDuration } from '../lib/stats.js';
import { upscalerShort, upscalerInactive, hostNamed } from '../lib/domain.js';
import { frameGenStats, fmtDelay, fmtFactor } from '../lib/framegen.js';
import { useStyle } from '../lib/lazy.js';
import { keepShown } from '../lib/overlay.js';

const HEALTH_KEYS = { excellent: 'health.excellent', good: 'health.good', unstable: 'health.unstable', poor: 'health.poor' };

function drawSeries(canvas, values, ceilingHint) {
  if (!canvas) return;
  const dpr = window.devicePixelRatio || 1;
  const w = canvas.clientWidth;
  const h = canvas.clientHeight;
  if (!w || !h) return;
  if (canvas.width !== Math.round(w * dpr) || canvas.height !== Math.round(h * dpr)) {
    canvas.width = Math.round(w * dpr);
    canvas.height = Math.round(h * dpr);
  }
  const ctx = canvas.getContext('2d');
  ctx.setTransform(dpr, 0, 0, dpr, 0, 0);
  ctx.clearRect(0, 0, w, h);
  const color = getComputedStyle(canvas).color;
  // baseline (hairline, recessive)
  ctx.globalAlpha = 0.3;
  ctx.strokeStyle = color;
  ctx.lineWidth = 1;
  ctx.beginPath();
  ctx.moveTo(0, h - 0.5);
  ctx.lineTo(w, h - 0.5);
  ctx.stroke();
  ctx.globalAlpha = 1;
  if (values.length < 2) return;
  const top = Math.max(ceilingHint, ...values) * 1.15;
  const capacity = 240;
  const step = w / (capacity - 1);
  const x0 = w - (values.length - 1) * step;
  ctx.lineWidth = 2;
  ctx.lineJoin = 'round';
  ctx.lineCap = 'round';
  ctx.beginPath();
  for (let i = 0; i < values.length; i++) {
    const x = x0 + i * step;
    const y = h - 2 - (values[i] / top) * (h - 5);
    if (i === 0) ctx.moveTo(x, y);
    else ctx.lineTo(x, y);
  }
  ctx.stroke();
}

/** How the link is, as a dot and a word (in the menu over the game, whatever the HUD shows). */
export function HealthChip() {
  const ref = useRef(null);
  useEffect(() => {
    const el = ref.current;
    if (!el) return undefined;
    const apply = (s) => {
      if (!s || el.dataset.health === s.healthLabel) return;
      el.dataset.health = s.healthLabel;
      el.lastChild.textContent = t(HEALTH_KEYS[s.healthLabel] || 'health.good');
    };
    apply(latestStats());
    return onStats(apply);
  }, []);
  return html`<span class="hud-health" ref=${ref} data-health=""><i class="hud-dot" /><span /></span>`;
}

/**
 * @param mode      "compact" | "detailed" | "graph"   (the caller does not render it for "off")
 * @param position  "top-left" | "top-right" | "bottom-left" | "bottom-right"
 * @param warnOnly  only visible while the link struggles
 */
export function Hud({ mode, position, warnOnly, stream }) {
  const root = useRef(null);
  const latCanvas = useRef(null);
  const bitCanvas = useRef(null);

  useEffect(() => {
    const el = root.current;
    if (!el) return undefined;
    const nodes = {};
    for (const node of el.querySelectorAll('[data-k]')) nodes[node.dataset.k] = node;
    const set = (key, text) => {
      const node = nodes[key];
      if (node && node.textContent !== text) node.textContent = text;
    };
    let lastHealth = '';
    let visibleUntil = 0;
    // (nothing to say yet: not there)
    let filled = false;
    const apply = (s) => {
      if (!s) return;
      if (!filled) {
        filled = true;
        el.hidden = false;
      }
      if (s.healthLabel !== lastHealth) {
        lastHealth = s.healthLabel;
        el.dataset.health = s.healthLabel;
        set('health', t(HEALTH_KEYS[s.healthLabel] || 'health.good'));
      }
      if (warnOnly) {
        const now = Date.now();
        if (troubleDuration() > 0) visibleUntil = now + 3000;
        const show = now < visibleUntil;
        if (el.hidden === show) el.hidden = !show;
        keepShown('hud', show);
        if (!show) return;
      }
      // Frame generation: the pictures of the stream, then the ones shown ("60 → 240 i/s").
      const gen = frameGenStats(s);
      set('fps', !(s.fps > 0) ? '–' : gen.active && gen.displayFps > 0 ? t('hud.fpsGenerated', { fps: fmtNumber(gen.fps), shown: fmtFps(gen.displayFps) }) : fmtFps(s.fps));
      set('latency', fmtMs(s.latencyMs, s.latencyMs < 10 ? 1 : 0));
      set('bitrate', fmtMbps(s.bitrateMbps));
      // (nothing lost: nothing to say)
      if (nodes.loss.hidden === s.lossPct > 0) nodes.loss.hidden = !(s.lossPct > 0);
      if (s.lossPct > 0) set('loss', t('hud.loss', { v: fmtPct(s.lossPct, 1) }));
      if (mode !== 'compact') {
        set('bitrateFull', fmtMbps(s.bitrateMbps));
        set('jitter', fmtMs(s.jitterMs, 1));
        set('decode', fmtMs(s.decodeMs, 1));
        set('upscale', s.upscaleMs > 0 ? fmtMs(s.upscaleMs, 1) : '–');
        set('render', fmtMs(s.renderMs, 1));
        set('lost', fmtNumber(s.framesLost));
        set('dropped', fmtNumber(s.framesDropped));
        const row = nodes.frameGenRow;
        if (row && row.hidden === gen.active) row.hidden = !gen.active;
        if (gen.active) {
          // (with the game's own rate when the generation follows it: "jeu à 30 i/s")
          const vars = { k: fmtFactor(gen.factor), shown: fmtFps(gen.displayFps), delay: fmtDelay(gen.delayMs), game: fmtFps(gen.gameFps) };
          set('frameGen', `${t(gen.gameFps > 0 ? 'hud.frameGen.game' : 'hud.frameGen.value', vars)}${gen.engine === 'nvidia' ? ' · NVIDIA VFG' : ''}`);
        }
        // Measured by the host: from a picture's arrival to the refresh that shows it, and how
        // even the motion is ("99,8 %": the share of pictures shown exactly in time).
        set('display', s.displayDelayMs > 0 ? fmtMs(s.displayDelayMs, 1) : '–');
        set('even', s.evenness >= 0 ? fmtPct(s.evenness * 100, 1) : '–');
      }
      if (mode === 'graph' && latCanvas.current) {
        set('latNow', fmtMs(s.latencyMs, s.latencyMs < 10 ? 1 : 0));
        set('bitNow', fmtMbps(s.bitrateMbps));
        drawSeries(latCanvas.current, series('latencyMs'), 10);
        drawSeries(bitCanvas.current, series('bitrateMbps'), 5);
      }
    };
    el.hidden = true;
    keepShown('hud', !warnOnly);
    apply(latestStats());
    const off = onStats(apply);
    return () => {
      off();
      keepShown('hud', false);
    };
  }, [mode, warnOnly]);

  const video = stream.video;
  const up = stream.upscaler;
  // A stream in 10 bits says so ("HEVC 10 bits"), an HDR one says HDR.
  const depth = video && video.hdr ? ' HDR' : video && video.bits === 10 ? ` ${t('hud.out.bits10')}` : '';
  const source = video ? `${video.width} × ${video.height} · ${video.fps} ${t('unit.fps')} · ${{ hevc: 'HEVC', h264: 'H.264' }[video.codec] || video.codec}${depth}` : '–';
  const upSize = up && up.outWidth > 0 && up.outHeight > 0 ? `${up.outWidth} × ${up.outHeight}` : '';
  // DLSS, DLSS 5, FSR, XeSS: the host's label says what runs and what enlarged the picture before it.
  const upName = up && (hostNamed(up.id) && up.label ? up.label : up.id ? upscalerShort(up.id, up.label) : up.label);
  // What the display receives, when it is more than the usual 8-bit SDR picture.
  const out = stream.output || {};
  const outMode = out.hdr ? (out.rtxHdr ? t('hud.out.rtxHdr') : t('hud.out.hdr10')) : out.bits === 10 ? t('hud.out.bits10') : '';
  const output =
    [upSize, upName ? `${upName}${upscalerInactive(up) ? ` (${t('hud.inactive')})` : ''}` : '', outMode, out.reflex ? t('hud.out.reflex') : '']
      .filter(Boolean)
      .join(' · ') || '–';
  // The console is free to send less than what was asked for: both are shown.
  const askedKbps = stream.requested ? stream.requested.bitrateKbps : 0;
  // (a capture card has no network: neither its delay nor its rate means anything)
  const card = stream.via === 'card';
  const asked = askedKbps > 0 ? ` · ${t('hud.bitrateAsked', { v: fmtKbpsAsMbps(askedKbps) })}` : '';

  return html`<div class="hud" ref=${root} data-mode=${mode} data-pos=${position} data-health="good" role="group" aria-label=${t('hud.label')}>
    <div class="hud-line">
      <span class="hud-health"><i class="hud-dot" /><span data-k="health" /></span>
      <span class="hud-v" data-k="fps" />
      <span class="hud-v" data-k="latency" hidden=${card} />
      <span class="hud-v" data-k="bitrate" hidden=${card} />
      <span class="hud-v" data-k="loss" hidden />
    </div>
    ${mode !== 'compact'
      ? html`<div class="hud-more"><dl class="hud-grid">
          <div><dt>${t('metric.jitter')}</dt><dd data-k="jitter" /></div>
          <div><dt>${t(card ? 'hud.read' : 'hud.decode')}</dt><dd data-k="decode" /></div>
          <div><dt>${t('hud.upscale')}</dt><dd data-k="upscale" /></div>
          <div><dt>${t('hud.render')}</dt><dd data-k="render" /></div>
          <div><dt>${t('hud.displayDelay')}</dt><dd data-k="display" /></div>
          <div><dt>${t('hud.evenness')}</dt><dd data-k="even" /></div>
          <div><dt>${t('hud.framesLost')}</dt><dd data-k="lost" /></div>
          <div><dt>${t('hud.framesDropped')}</dt><dd data-k="dropped" /></div>
          <div class="hud-wide"><dt>${t('hud.source')}</dt><dd>${source}</dd></div>
          <div class="hud-wide" hidden=${card}><dt>${t('hud.bitrate')}</dt><dd><span data-k="bitrateFull" />${asked}</dd></div>
          <div class="hud-wide"><dt>${t('hud.output')}</dt><dd>${output}</dd></div>
          <div class="hud-wide" data-k="frameGenRow" hidden><dt>${t('hud.frameGen')}</dt><dd data-k="frameGen" /></div>
          <div class="hud-wide"><dt>${t('hud.route')}</dt><dd>${t(`hud.via.${stream.via}`)}</dd></div>
        </dl>
        ${mode === 'graph' && !card
          ? html`<div class="hud-charts">
              <figure><figcaption><span>${t('hud.chart.latency')}</span><span data-k="latNow" /></figcaption><canvas ref=${latCanvas} aria-hidden="true" /></figure>
              <figure><figcaption><span>${t('hud.chart.bitrate')}</span><span data-k="bitNow" /></figcaption><canvas ref=${bitCanvas} aria-hidden="true" /></figure>
            </div>`
          : null}
      </div>`
      : null}
  </div>`;
}

/** What it looks like, in the settings. */
export function HudSample() {
  const ready = useStyle('game');
  return html`<div class="hud" data-health="good" aria-hidden="true" style=${ready ? 'position:static' : 'display:none'}>
    <div class="hud-line">
      <span class="hud-health"><i class="hud-dot" /><span>${t('health.good')}</span></span>
      <span class="hud-v">60 → ${fmtFps(240)}</span>
      <span class="hud-v">${fmtMs(4.1, 1)}</span>
      <span class="hud-v">${fmtMbps(28.4)}</span>
    </div>
  </div>`;
}
