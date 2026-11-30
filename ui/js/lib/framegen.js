// Frame generation ("image.frameGen"): pictures computed between the console's, x2 to x6.
// The host never shows more pictures than the display can: the factor in use is the one
// chosen, limited to (display refresh rate / pictures per second of the stream). Its cost is
// a delay of (k - 1) / k of a stream picture, plus the time to compute.
// The figures the host measures arrive in "stream.stats" (displayFps, frameGen,
// frameGenDelayMs); what is here predicts them for the settings pages.
import { t } from './i18n.js';
import { fmtNumber } from './format.js';

export const FRAMEGEN_MAX = 6;

/** "x4" -> 4; "off" (or anything else) -> 1. */
export function factorOf(value) {
  const n = typeof value === 'string' && value.startsWith('x') ? Number(value.slice(1)) : 1;
  return Number.isInteger(n) && n >= 2 && n <= FRAMEGEN_MAX ? n : 1;
}

/** The largest factor a display shows for a stream at `fps` pictures per second (1: none). */
export function maxFactor(refreshHz, fps) {
  if (!(refreshHz > 0) || !(fps > 0)) return 1;
  // (a "119 Hz" mode is a 120 Hz one: a little tolerance, as the host has)
  return Math.max(1, Math.min(FRAMEGEN_MAX, Math.floor(refreshHz / fps + 0.05)));
}

export const usedFactor = (chosen, refreshHz, fps) => Math.max(1, Math.min(chosen, maxFactor(refreshHz, fps)));

/** Delay the generation adds, in ms, before the time to compute: (k - 1) / k of a stream picture. */
export const delayMs = (factor, fps) => (factor > 1 && fps > 0 ? ((factor - 1) / factor) * (1000 / fps) : 0);

/** "8,3", "12,5", "25": one decimal unless the value is whole. */
export const fmtDelay = (v) => fmtNumber(v, Math.abs(v - Math.round(v)) < 0.05 ? 0 : 1);

/**
 * What the settings say under the choice of the factor, for this display and this stream.
 * @returns {{ text: string, tone: 'info' | 'warn' }}
 */
export function frameGenInfo({ value, refreshHz, fps }) {
  const hz = Math.round(refreshHz || 0);
  const chosen = factorOf(value);
  const max = maxFactor(hz, fps);
  if (!hz || !fps) return { text: '', tone: 'info' };
  if (max < 2) {
    return { text: t('framegen.info.none', { hz, fps }), tone: chosen > 1 ? 'warn' : 'info' };
  }
  if (chosen === 1) return { text: t('framegen.info.upTo', { hz, max, fps }), tone: 'info' };
  const used = Math.min(chosen, max);
  const vars = { hz, k: chosen, used, shown: used * fps, fps, delay: fmtDelay(delayMs(used, fps)) };
  return used < chosen ? { text: t('framegen.info.capped', vars), tone: 'warn' } : { text: t('framegen.info.used', vars), tone: 'info' };
}

/** The three figures of a "stream.stats" sample, with what an older host leaves out. */
export function frameGenStats(sample) {
  const fps = Number(sample && sample.fps) || 0;
  const factor = Math.max(1, Math.round(Number(sample && sample.frameGen) || 1));
  const displayFps = Number(sample && sample.displayFps) > 0 ? Number(sample.displayFps) : fps;
  const delay = Math.max(0, Number(sample && sample.frameGenDelayMs) || 0);
  return { fps, factor, displayFps: factor > 1 ? displayFps : fps, delayMs: factor > 1 ? delay : 0, active: factor > 1 };
}
