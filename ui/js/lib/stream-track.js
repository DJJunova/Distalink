// Facts about the current session that the contract does not carry but that can be
// observed from the phase changes: when the phase began (wake countdown) and how many
// reconnection attempts were seen since the stream last worked.
// If the host ever adds `stream.reconnect = { attempt, max }`, it takes precedence.
import { appStore } from '../store.js';
import { createStore, useStoreValue } from './mini-store.js';
import { resetStats } from './stats.js';

export const trackStore = createStore({
  phase: 'idle',
  since: Date.now(),
  wasStreaming: false,       // the stream worked at least once in this session
  attempts: 0,               // entries into "reconnecting" since it last worked
  resuming: false,           // between a drop and the stream working again
});

appStore.subscribe((state) => {
  const stream = state.stream;
  if (!stream) return;
  const cur = trackStore.get();
  const phase = stream.phase;
  const hostAttempt = stream.reconnect && typeof stream.reconnect.attempt === 'number' ? stream.reconnect.attempt : null;
  if (phase === cur.phase) {
    if (hostAttempt !== null && hostAttempt !== cur.attempts) trackStore.set({ ...cur, attempts: hostAttempt });
    return;
  }
  const next = { ...cur, phase, since: Date.now() };
  if (phase === 'idle') {
    next.wasStreaming = false;
    next.attempts = 0;
    next.resuming = false;
    resetStats();
  } else if (phase === 'streaming') {
    next.wasStreaming = true;
    next.attempts = 0;
    next.resuming = false;
  } else if (phase === 'reconnecting') {
    next.attempts = hostAttempt !== null ? hostAttempt : cur.attempts + 1;
    next.resuming = true;
  } else if (phase === 'error' || phase === 'ending') {
    next.resuming = false;
  }
  trackStore.set(next);
});

export const useTrack = (selector) => useStoreValue(trackStore, selector);

/**
 * Which full-window view the phase calls for.
 *   "shell"   the normal application
 *   "connect" progress / PIN / error
 *   "stream"  the transparent in-game layer (also while reconnecting over the last frame)
 */
export function viewFor(phase, track, restarting) {
  if (phase === 'streaming') return 'stream';
  if (phase === 'reconnecting') return track.wasStreaming || track.resuming ? 'stream' : 'connect';
  if (phase === 'connecting' && track.resuming && !restarting) return 'stream';
  if (phase === 'idle') return restarting ? 'connect' : 'shell';
  return 'connect';
}
