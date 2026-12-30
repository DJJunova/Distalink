// Hash router: "#/settings/image?focus=image.sharpen".
import { useEffect, useForceUpdate } from './preact.js';

const subs = new Set();
const again = new Set();

export function parseHash(hash = window.location.hash) {
  const raw = hash.replace(/^#\/?/, '');
  const cut = raw.indexOf('?');
  const path = cut === -1 ? raw : raw.slice(0, cut);
  const qs = cut === -1 ? '' : raw.slice(cut + 1);
  const parts = path.split('/').filter(Boolean).map((p) => {
    try { return decodeURIComponent(p); } catch { return p; }
  });
  const query = {};
  for (const [k, v] of new URLSearchParams(qs)) query[k] = v;
  return { name: parts[0] || 'home', parts, query, path: parts.join('/') };
}

let current = parseHash();

function notify() {
  current = parseHash();
  for (const fn of [...subs]) fn(current);
}

window.addEventListener('hashchange', notify);

/** Builds a hash: href('settings', 'image', { focus: 'image.sharpen' }) */
export function href(...segments) {
  let query = null;
  if (segments.length && typeof segments[segments.length - 1] === 'object') query = segments.pop();
  let out = `#/${segments.filter((s) => s !== undefined && s !== null && s !== '').map(encodeURIComponent).join('/')}`;
  if (query) {
    const qs = new URLSearchParams();
    for (const k of Object.keys(query)) if (query[k] !== undefined && query[k] !== null) qs.set(k, query[k]);
    const s = qs.toString();
    if (s) out += `?${s}`;
  }
  return out;
}

export function navigate(target, { replace = false } = {}) {
  const hash = target.startsWith('#') ? target : `#/${target.replace(/^\//, '')}`;
  if (hash === window.location.hash) {
    // (nothing changes, but what it leads to is wanted in view once more)
    for (const fn of [...again]) fn();
    return;
  }
  if (replace) {
    window.history.replaceState(null, '', hash);
    notify();
  } else {
    window.location.hash = hash;
  }
}

export function onRouteChange(fn) {
  subs.add(fn);
  return () => subs.delete(fn);
}

/** The address that is there already was asked for again. */
export function onAskedAgain(fn) {
  again.add(fn);
  return () => again.delete(fn);
}

export function useRoute() {
  const force = useForceUpdate();
  useEffect(() => onRouteChange(force), []);
  return current;
}
