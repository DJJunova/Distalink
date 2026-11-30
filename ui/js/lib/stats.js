// Stream statistics ("stream.stats" events, about 4 per second).
// Kept out of the main store on purpose: the HUD reads them directly and patches a few
// text nodes, so nothing re-renders while playing.

const CAPACITY = 240;                // 60 s at 4 samples per second
const KEYS = ['latencyMs', 'bitrateMbps', 'lossPct', 'fps', 'jitterMs'];

const rings = {};
for (const k of KEYS) rings[k] = new Float32Array(CAPACITY);
let count = 0;
let head = 0;
let latest = null;
let troubleSince = 0;                // when the link became unstable/poor, 0 when fine
let fineSince = 0;
const subs = new Set();

export function resetStats() {
  count = 0;
  head = 0;
  latest = null;
  troubleSince = 0;
  fineSince = 0;
}

export function pushStats(sample) {
  if (!sample || typeof sample !== 'object') return;
  latest = sample;
  for (const k of KEYS) rings[k][head] = Number(sample[k]) || 0;
  head = (head + 1) % CAPACITY;
  if (count < CAPACITY) count++;
  const now = Date.now();
  const trouble = sample.healthLabel === 'unstable' || sample.healthLabel === 'poor';
  if (trouble) {
    if (!troubleSince) troubleSince = now;
    fineSince = 0;
  } else {
    if (!fineSince) fineSince = now;
    if (now - fineSince > 4000) troubleSince = 0;
  }
  for (const fn of [...subs]) fn(sample);
}

export const latestStats = () => latest;

/** Values of one metric, oldest first. */
export function series(key) {
  const ring = rings[key];
  const out = new Array(count);
  const start = (head - count + CAPACITY) % CAPACITY;
  for (let i = 0; i < count; i++) out[i] = ring[(start + i) % CAPACITY];
  return out;
}

/** Milliseconds the link has been struggling without a 4 s calm period; 0 when fine. */
export function troubleDuration() {
  return troubleSince ? Date.now() - troubleSince : 0;
}

export function onStats(fn) {
  subs.add(fn);
  return () => subs.delete(fn);
}
