// Frame generation ("image.frameGen"): pictures computed between the console's, x2 to x6.
// The host never shows more pictures than the display can: the factor in use is the one
// chosen, limited to (display refresh rate / pictures per second of the stream). Its cost is
// a delay of (k - 1) / k of a stream picture, plus the time to compute.
// The figures the host measures arrive in "stream.stats" (displayFps, frameGen,
// frameGenDelayMs); what is here predicts them for the settings pages.
// "image.frameGenCadence": a game slower than the stream (30 pictures per second in a stream
// at 60) arrives with each picture sent several times. The host recognises it and spreads the
// computed pictures between two pictures of the game: as many shown, a longer delay
// (gameFps in "stream.stats" says so: the game's own rate, 0 when the stream's is followed).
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

/**
 * The same delay when the game shows one new picture in `ratio` of the stream's: the pictures
 * are computed between two pictures of the game, `ratio` times further apart.
 */
export const cadenceDelayMs = (factor, fps, ratio) => {
  const steps = factor * ratio;
  return factor > 1 && fps > 0 && ratio > 1 ? ((steps - 1) / steps) * ((1000 * ratio) / fps) : delayMs(factor, fps);
};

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

/**
 * What the settings say under "follow the game's own frame rate": the figures for a game at
 * half the stream's rate (30 pictures per second in a stream at 60, the usual case). Nothing
 * when the generation is not in use, or for a stream at 30 (no game runs at half of that).
 * @returns {{ text: string, tone: 'info' } | null}
 */
export function cadenceInfo({ value, refreshHz, fps }) {
  const hz = Math.round(refreshHz || 0);
  const used = usedFactor(factorOf(value), hz, fps);
  if (!hz || used < 2 || !(fps >= 50)) return null;
  const vars = { game: Math.round(fps / 2), used, shown: used * fps, delay: fmtDelay(cadenceDelayMs(used, fps, 2)) };
  return { text: t('framegen.info.cadence', vars), tone: 'info' };
}

/** The figures of a "stream.stats" sample, with what an older host leaves out. */
export function frameGenStats(sample) {
  const fps = Number(sample && sample.fps) || 0;
  const factor = Math.max(1, Math.round(Number(sample && sample.frameGen) || 1));
  const displayFps = Number(sample && sample.displayFps) > 0 ? Number(sample.displayFps) : fps;
  const delay = Math.max(0, Number(sample && sample.frameGenDelayMs) || 0);
  // (the game's own rate: only while the generation follows it)
  const gameFps = factor > 1 ? Math.max(0, Number(sample && sample.gameFps) || 0) : 0;
  return { fps, factor, displayFps: factor > 1 ? displayFps : fps, delayMs: factor > 1 ? delay : 0, gameFps, active: factor > 1 };
}
