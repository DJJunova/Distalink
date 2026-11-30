// Single import point for the vendored Preact + htm bundle, plus a few tiny helpers.
import {
  h, html, render, Component, createContext,
  useState, useReducer, useEffect, useLayoutEffect, useRef,
  useMemo, useCallback, useContext, useErrorBoundary,
} from '../../vendor/htm-preact-standalone.module.js';

export {
  h, html, render, Component, createContext,
  useState, useReducer, useEffect, useLayoutEffect, useRef,
  useMemo, useCallback, useContext, useErrorBoundary,
};

let uidCounter = 0;

/** Stable unique id for the lifetime of a component (labels, anchors, radio names). */
export function useUid(prefix = 'u') {
  const ref = useRef(null);
  if (ref.current === null) ref.current = `${prefix}${++uidCounter}`;
  return ref.current;
}

/** Joins class names, skipping falsy values. */
export function cx(...parts) {
  let out = '';
  for (const p of parts) {
    if (!p) continue;
    if (typeof p === 'string') out += (out ? ' ' : '') + p;
    else if (typeof p === 'object') {
      for (const k in p) if (p[k]) out += (out ? ' ' : '') + k;
    }
  }
  return out;
}

/** Forces a re-render. */
export function useForceUpdate() {
  const [, force] = useReducer((n) => n + 1, 0);
  return force;
}

/** Keeps the latest value of a callback without re-subscribing effects. */
export function useLatest(value) {
  const ref = useRef(value);
  ref.current = value;
  return ref;
}

/** Runs `fn` on an interval while `active`; the callback always sees fresh props. */
export function useInterval(fn, ms, active = true) {
  const latest = useLatest(fn);
  useEffect(() => {
    if (!active || ms == null) return undefined;
    const id = setInterval(() => latest.current(), ms);
    return () => clearInterval(id);
  }, [ms, active]);
}

/** Subscribes to a DOM event on a target (window by default). */
export function useEvent(type, handler, target, options) {
  const latest = useLatest(handler);
  useEffect(() => {
    const el = target === undefined ? window : target;
    if (!el) return undefined;
    const fn = (e) => latest.current(e);
    el.addEventListener(type, fn, options);
    return () => el.removeEventListener(type, fn, options);
  }, [type, target]);
}
