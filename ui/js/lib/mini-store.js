// A minimal observable store and its Preact hook.
import { useEffect, useRef, useForceUpdate } from './preact.js';

export function createStore(initial) {
  let state = initial;
  const subs = new Set();
  return {
    get: () => state,
    set(next) {
      const value = typeof next === 'function' ? next(state) : next;
      if (Object.is(value, state)) return;
      state = value;
      for (const fn of [...subs]) fn(state);
    },
    patch(partial) {
      this.set({ ...state, ...partial });
    },
    subscribe(fn) {
      subs.add(fn);
      return () => subs.delete(fn);
    },
  };
}

function same(a, b) {
  if (Object.is(a, b)) return true;
  if (Array.isArray(a) && Array.isArray(b) && a.length === b.length) {
    for (let i = 0; i < a.length; i++) if (!Object.is(a[i], b[i])) return false;
    return true;
  }
  return false;
}

/**
 * Reads a slice of a store and re-renders when it changes.
 * A selector may return an array of slices: it is compared item by item.
 */
export function useStoreValue(store, selector) {
  const force = useForceUpdate();
  const value = selector ? selector(store.get()) : store.get();
  const ref = useRef(null);
  ref.current = { selector, value };
  useEffect(() => {
    const check = () => {
      const cur = ref.current;
      const next = cur.selector ? cur.selector(store.get()) : store.get();
      if (!same(next, cur.value)) force();
    };
    const off = store.subscribe(check);
    check();
    return off;
  }, [store]);
  return value;
}
