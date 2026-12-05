// Toast stack. A manual popover, so it is drawn above dialogs. A modal dialog also makes
// everything outside it inert, though: toasts shown above one could be seen and not clicked.
// So the stack has a root of its own, which lives inside the modal dialog on top for as long
// as one is open (lib/top-layer.js), and in the page otherwise.
import { html, render, useEffect, useRef } from '../lib/preact.js';
import { useStoreValue } from '../lib/mini-store.js';
import { toastStore, dismissToast, pauseToasts } from '../lib/toasts.js';
import { topModal, onTopModalChange } from '../lib/top-layer.js';
import { Icon } from './icon.js';
import { t, useLang } from '../lib/i18n.js';

const ICONS = { info: 'info', success: 'success', warning: 'alert', error: 'error' };

let host = null;            // the element that holds the stack's own root
let reshow = () => {};      // shows the stack again after it changed place

function place() {
  if (!host) return;
  const target = topModal() || document.body;
  if (host.parentNode !== target) target.appendChild(host);
  // A popover that changes place is closed by the browser; and one opened before a dialog
  // is drawn under it.
  reshow();
}

function ToastStack() {
  // (a root of its own: the application's re-mount on a change of language does not reach it)
  useLang();
  const toasts = useStoreValue(toastStore);
  const ref = useRef(null);
  const lastId = toasts.length ? toasts[toasts.length - 1].id : 0;

  const show = (again) => {
    const el = ref.current;
    if (!el) return;
    const open = el.matches(':popover-open');
    if (!toastStore.get().length) {
      if (open) el.hidePopover();
      return;
    }
    if (open && again) el.hidePopover();
    if (!el.matches(':popover-open')) el.showPopover();
  };

  useEffect(() => {
    reshow = () => show(true);
    return () => {
      reshow = () => {};
    };
  }, []);

  useEffect(() => {
    show(false);
  }, [lastId, toasts.length === 0]);

  useEffect(() => () => pauseToasts(false), []);

  return html`<div
    ref=${ref}
    class="toaster"
    popover="manual"
    role="region"
    aria-label=${t('toast.region')}
    onPointerEnter=${() => pauseToasts(true)}
    onPointerLeave=${() => pauseToasts(false)}
    onfocusin=${() => pauseToasts(true)}
    onfocusout=${() => pauseToasts(false)}
  >
    ${toasts.map(
      (toast) => html`<div key=${toast.id} class=${`toast toast--${toast.level}`} role=${toast.level === 'error' ? 'alert' : 'status'}>
        <${Icon} name=${ICONS[toast.level] || 'info'} size=${18} />
        <div class="toast-body">
          ${toast.message}
          ${toast.detail ? html`<span class="toast-detail">${toast.detail}</span>` : null}
        </div>
        ${toast.action
          ? html`<button
              type="button"
              class="btn btn--sm"
              onClick=${() => {
                dismissToast(toast.id);
                toast.action.run();
              }}
            >${toast.action.label}</button>`
          : null}
        <button type="button" class="btn btn--icon" aria-label=${t('common.dismiss')} title=${t('common.dismiss')} onClick=${() => dismissToast(toast.id)}>
          <${Icon} name="close" size=${15} />
        </button>
      </div>`,
    )}
  </div>`;
}

/** Mounted once by the application: gives the stack its root and keeps it in the right place. */
export function Toaster() {
  useEffect(() => {
    let alive = true;
    // Not from inside this effect: a root rendered while effects are being run never gets
    // its own run (they are dropped with the list being gone through), and the stack would
    // never hear of a toast.
    queueMicrotask(() => {
      if (!alive) return;
      if (!host) {
        host = document.createElement('div');
        host.className = 'toaster-host';
        host.style.display = 'contents';
        document.body.appendChild(host);
        render(html`<${ToastStack} />`, host);
      }
      place();
    });
    const off = onTopModalChange(place);
    return () => {
      alive = false;
      off();
    };
  }, []);
  return null;
}
