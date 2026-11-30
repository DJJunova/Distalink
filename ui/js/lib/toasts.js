// Toast notifications: host "toast" events and messages raised by the interface itself.
import { createStore } from './mini-store.js';
import { t } from './i18n.js';

export const toastStore = createStore([]);

let seq = 1;
const timers = new Map();
let paused = false;

function arm(toast) {
  clearTimeout(timers.get(toast.id));
  if (paused || !toast.duration) return;
  timers.set(toast.id, setTimeout(() => dismissToast(toast.id), toast.duration));
}

/**
 * @param {{level?: 'info'|'success'|'warning'|'error', message: string, detail?: string,
 *          action?: {label: string, run: () => void}, duration?: number, key?: string}} toast
 */
export function pushToast(toast) {
  const level = toast.level || 'info';
  const key = toast.key || `${level}|${toast.message}`;
  const duration = toast.duration !== undefined ? toast.duration : toast.action ? 9000 : level === 'error' ? 8000 : 5000;
  const list = toastStore.get();
  const existing = list.find((x) => x.key === key);
  if (existing) {
    const next = { ...existing, ...toast, level, key, duration, bump: (existing.bump || 0) + 1 };
    toastStore.set(list.map((x) => (x === existing ? next : x)));
    arm(next);
    return next.id;
  }
  const entry = { id: seq++, level, key, duration, message: toast.message, detail: toast.detail, action: toast.action };
  toastStore.set([...list, entry].slice(-4));
  arm(entry);
  return entry.id;
}

export function dismissToast(id) {
  clearTimeout(timers.get(id));
  timers.delete(id);
  toastStore.set(toastStore.get().filter((x) => x.id !== id));
}

/** Hovering or focusing the toasts keeps them on screen. */
export function pauseToasts(value) {
  paused = value;
  for (const toast of toastStore.get()) {
    if (paused) clearTimeout(timers.get(toast.id));
    else arm(toast);
  }
}

/** Calm notice for a command the host does not implement yet. */
export function notifySoon() {
  pushToast({ level: 'info', key: 'soon', message: t('common.soonNotice') });
}
