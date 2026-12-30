// A screen that is only loaded when it is wanted: the first one that shows is that much lighter.
import { html, useState, useEffect } from './preact.js';

/**
 * @param load    () => import('...')
 * @param name    the component's name in that module
 * @param styles  stylesheets it needs, by name (css/<name>.css)
 */
export function lazy(load, name, styles = []) {
  let ready = null;
  let coming = null;
  const preload = () => {
    if (!coming) {
      coming = Promise.all([load(), ...styles.map(style)]).then(
        ([module]) => (ready = module[name]),
        (err) => {
          coming = null; // (asked for again the next time)
          throw err;
        },
      );
    }
    return coming;
  };
  function Lazy(props) {
    const [Screen, setScreen] = useState(() => ready);
    useEffect(() => {
      if (Screen) return undefined;
      let alive = true;
      preload().then((C) => alive && setScreen(() => C), (err) => console.error('[distalink] a screen could not be loaded', err));
      return () => {
        alive = false;
      };
    }, []);
    return Screen ? html`<${Screen} ...${props} />` : null;
  }
  Lazy.preload = () => preload().catch(() => {});
  return Lazy;
}

const sheets = new Map();
/** Resolves once this stylesheet is in force. */
export function style(name) {
  if (!sheets.has(name)) {
    sheets.set(name, new Promise((resolve) => {
      const link = document.createElement('link');
      link.rel = 'stylesheet';
      link.href = `css/${name}.css`;
      link.onload = link.onerror = () => resolve();
      document.head.appendChild(link);
    }));
  }
  return sheets.get(name);
}

/** Hook: true once it is. */
export function useStyle(name) {
  const [ready, setReady] = useState(false);
  useEffect(() => {
    let alive = true;
    style(name).then(() => alive && setReady(true));
    return () => {
      alive = false;
    };
  }, []);
  return ready;
}

/** Once the page has nothing better to do. */
export const whenIdle = (fn, afterMs = 0) => setTimeout(() => (window.requestIdleCallback ? requestIdleCallback(fn, { timeout: 3000 }) : fn()), afterMs);
