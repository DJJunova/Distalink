// Promise-based confirmation dialogs (rendered by components/dialog-host.js).
import { createStore } from './mini-store.js';
import { t } from './i18n.js';

export const dialogStore = createStore([]);

let seq = 1;

/**
 * Opens a dialog with one button per choice. Resolves with the chosen id,
 * or null when dismissed (Escape, close button, click outside).
 * @param {{title: string, text?: string, bullets?: string[], tone?: 'default'|'danger',
 *          choices: {id: string, label: string, variant?: string}[]}} options
 */
export function askDialog(options) {
  return new Promise((resolve) => {
    const id = seq++;
    dialogStore.set([...dialogStore.get(), { id, ...options, resolve }]);
  });
}

export function closeDialog(id, value) {
  const entry = dialogStore.get().find((d) => d.id === id);
  if (!entry) return;
  dialogStore.set(dialogStore.get().filter((d) => d.id !== id));
  entry.resolve(value === undefined ? null : value);
}

/** Yes / no question. Resolves true when confirmed. */
export async function confirmDialog({ title, text, confirmLabel, cancelLabel, danger = false }) {
  const answer = await askDialog({
    title,
    text,
    tone: danger ? 'danger' : 'default',
    choices: [
      { id: 'cancel', label: cancelLabel || t('common.cancel'), variant: 'soft' },
      { id: 'ok', label: confirmLabel || t('common.confirm'), variant: danger ? 'danger-solid' : 'primary' },
    ],
  });
  return answer === 'ok';
}
