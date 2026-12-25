// Frame generation ("image.frameGen"): pictures computed between the console's.
// The host gives every refresh of the display the picture of its own instant. It works in
// whole refreshes: "auto" shows a new picture at each of them, "x2" to "x8" as near to that
// many pictures for each of the stream's as whole refreshes allow (on a 144 Hz display, x2 of
// a stream at 60 is a new picture at every refresh, and so is x3).
// What it adds to the delay depends on "image.frameGenPriority": how far the motion of the last
// picture received is carried on while the next is on its way. The figures the host measures
// arrive in "stream.stats"; what is here predicts them for the settings pages, with the same
// arithmetic as the host (MotionTimeline::CostUs).
import { t } from './i18n.js';
import { fmtNumber } from './format.js';

/** Share of the time between two pictures of the game the motion is carried on for. */
const CARRY = { quality: 0, balanced: 0.25, reactive: 0.5, latency: 1 };
const CARRY_MOST_MS = 16.7;

export const isOn = (value) => value === 'auto' || /^x[2-8]$/.test(String(value));

/** "x4" -> 4; "off", "auto" (or anything else) -> 1. */
export function factorOf(value) {
  return isOn(value) && value !== 'auto' ? Number(value.slice(1)) : 1;
}

/** Refreshes of the display from one new picture to the next. */
export function stepOf(value, refreshHz, fps) {
  if (value === 'auto' || !(refreshHz > 0) || !(fps > 0)) return 1;
  return Math.max(1, Math.round(refreshHz / (fps * factorOf(value))));
}

/** Pictures shown per second. */
export function shownFps(value, refreshHz, fps) {
  if (!isOn(value) || !(refreshHz > fps * 1.2)) return fps;
  return Math.round(refreshHz / stepOf(value, refreshHz, fps));
}

/** Delay the generation adds, in ms, before the time to compute, for a game at `gameFps`. */
export function delayMs({ value, refreshHz, fps, priority, gameFps = fps }) {
  if (!isOn(value) || !(refreshHz > 0) || !(gameFps > 0)) return 0;
  const refresh = 1000 / refreshHz;
  const shown = stepOf(value, refreshHz, fps) * refresh;
  const gap = 1000 / gameFps;
  const carry = Math.min((CARRY[priority] === undefined ? CARRY.balanced : CARRY[priority]) * gap, CARRY_MOST_MS);
  const perPicture = refreshHz / fps;
  // (wider than the host's own measure: Windows gives whole figures, 119 for 119.88)
  const inStep = Math.abs(perPicture - Math.round(perPicture)) < 0.02;
  return Math.max(0, inStep ? gap - (Math.floor(carry / shown + 0.05) + 1) * shown : gap - carry - 0.5 * (shown + refresh));
}

/** "8,3", "12,5", "25": one decimal unless the value is whole. */
export const fmtDelay = (v) => fmtNumber(v, Math.abs(v - Math.round(v)) < 0.05 ? 0 : 1);
/** "4", "2,4" */
export const fmtFactor = (v) => fmtNumber(v, Math.abs(v - Math.round(v)) < 0.05 ? 0 : 1);

/**
 * What the settings say under the choice, for this display and this stream.
 * @returns {{ text: string, tone: 'info' | 'warn' }}
 */
export function frameGenInfo({ value, refreshHz, fps, cadence = true }) {
  const hz = Math.round(refreshHz || 0);
  if (!hz || !fps) return { text: '', tone: 'info' };
  if (!(hz > fps * 1.2)) return { text: t(cadence ? 'framegen.info.none' : 'framegen.info.never', { hz, fps }), tone: isOn(value) ? 'warn' : 'info' };
  if (!isOn(value)) return { text: t('framegen.info.upTo', { hz, fps }), tone: 'info' };
  const shown = shownFps(value, hz, fps);
  const asked = value === 'auto' ? hz : fps * factorOf(value);
  const near = Math.abs(asked - shown) > shown * 0.05;
  return { text: t(near ? 'framegen.info.nearest' : 'framegen.info.used', { hz, k: factorOf(value), shown }), tone: 'info' };
}

/** What the chosen priority costs here: a game at the stream's rate, then one at half of it. */
export function priorityInfo({ value, refreshHz, fps, priority, cadence = true }) {
  const hz = Math.round(refreshHz || 0);
  if (!hz || !isOn(value) || !(fps >= 50)) return null;
  const faster = hz > fps * 1.2;
  if (!cadence) {
    // (a slower game is then taken for one at the stream's rate)
    return faster ? { text: t('framegen.info.delayOnly', { delay: fmtDelay(delayMs({ value, refreshHz: hz, fps, priority })) }), tone: 'info' } : null;
  }
  const game = Math.round(fps / 2);
  const full = delayMs({ value, refreshHz: hz, fps, priority });
  const half = delayMs({ value, refreshHz: hz, fps, priority, gameFps: game });
  const vars = { fps, game, delay: fmtDelay(full), delayHalf: fmtDelay(half) };
  return { text: t(faster ? 'framegen.info.delay' : 'framegen.info.delayHalf', vars), tone: 'info' };
}

/** The figures of a "stream.stats" sample, with what an older host leaves out. */
export function frameGenStats(sample) {
  const fps = Number(sample && sample.fps) || 0;
  let factor = Math.max(1, Number(sample && sample.frameGen) || 1);
  // (a game at 30 on a display at 60: as many pictures as the stream sends, half of them made)
  const active = factor > 1.05 || !!(sample && sample.frameGenEngine);
  const displayFps = Number(sample && sample.displayFps) > 0 ? Number(sample.displayFps) : fps;
  const delay = Math.max(0, Number(sample && sample.frameGenDelayMs) || 0);
  // (the game's own rate: only while the generation follows it)
  const gameFps = active ? Math.max(0, Number(sample && sample.gameFps) || 0) : 0;
  if (active && factor <= 1.05 && gameFps > 0) factor = displayFps / gameFps;
  const engine = active && sample.frameGenEngine === 'nvidia' ? 'nvidia' : active ? 'distalink' : '';
  return { fps, factor: active ? factor : 1, displayFps: active ? displayFps : fps, delayMs: active ? delay : 0, gameFps, engine, active };
}

const MB = 1000000;

/**
 * What is under the choice of the engine: the files of NVIDIA VFG, which are fetched on demand.
 * able: this graphics card can run it. Files that are there can be deleted whatever is chosen.
 */
export function vfgInfo({ engine, able, vfg, install, cancel, remove }) {
  if (!vfg) return null;
  const chosen = engine === 'nvidia' && able;
  if (!chosen && !['downloading', 'ready'].includes(vfg.state)) return null;
  const total = fmtNumber(Math.round((vfg.totalBytes || 0) / MB));
  if (vfg.state === 'downloading') {
    return { text: t('vfg.downloading', { done: fmtNumber(Math.round((vfg.receivedBytes || 0) / MB)), total }), tone: 'info', actions: [{ label: t('common.cancel'), run: cancel }] };
  }
  if (vfg.state === 'ready') return { text: t(chosen ? 'vfg.ready' : 'vfg.unused', { size: fmtNumber(Math.round((vfg.diskBytes || 0) / MB)) }), tone: 'info', actions: [{ label: t('vfg.remove'), run: remove }] };
  const failed = vfg.state === 'error';
  const why = failed && ['network', 'disk', 'verify'].includes(vfg.error) ? ` ${t(`vfg.error.${vfg.error}`)}` : '';
  return { text: `${t(failed ? 'vfg.failed' : 'vfg.absent', { total })}${why}`, tone: 'warn', actions: [{ label: t('vfg.install'), run: install }] };
}
