// Modal dialogs on the native <dialog> element: focus trap, Escape and inert background
// come from the platform.
import { html, cx, useEffect, useRef, useUid } from '../lib/preact.js';
import { IconButton, Button } from './ui.js';
import { Icon } from './icon.js';
import { t } from '../lib/i18n.js';
import { dialogStore, closeDialog } from '../lib/dialogs.js';
import { useStoreValue } from '../lib/mini-store.js';
import { modalOpened, modalClosing } from '../lib/top-layer.js';

/**
 * Render it only while it should be open: `${open && html`<${Modal} .../>`}`.
 * onClose is called for Escape, the close button and a click outside the box.
 */
export function Modal({ title, subtitle, icon, tone, onClose, children, footer, size = 'md', dismissible = true, class: cls, bare = false }) {
  const ref = useRef(null);
  const titleId = useUid('dlg');
  const down = useRef(false);
  const mounted = useRef(true);

  useEffect(() => {
    const dialog = ref.current;
    if (dialog && !dialog.open) dialog.showModal();
    if (dialog) modalOpened(dialog);
    return () => {
      mounted.current = false;
      if (dialog) modalClosing(dialog);
      if (dialog && dialog.open) dialog.close();
    };
  }, []);

  const requestClose = () => {
    if (dismissible && onClose) onClose();
  };
  // The browser can close a dialog by itself (Escape a second time gets past a refused
  // first one): what is on screen and what the page believes must stay the same thing.
  const closedByBrowser = () => {
    const dialog = ref.current;
    if (!mounted.current || !dialog || dialog.open) return;
    if (dismissible && onClose) {
      modalClosing(dialog);
      onClose();
    } else {
      dialog.showModal();
      modalOpened(dialog);
    }
  };

  return html`<dialog
    ref=${ref}
    class=${cx('modal', `modal--${size}`, tone && `modal--${tone}`, cls)}
    aria-labelledby=${titleId}
    onCancel=${(e) => {
      e.preventDefault();
      requestClose();
    }}
    onClose=${closedByBrowser}
    onPointerDown=${(e) => {
      down.current = e.target === ref.current;
    }}
    onClick=${(e) => {
      if (e.target === ref.current && down.current) requestClose();
      down.current = false;
    }}
  >
    <div class="modal-box">
      ${bare
        ? html`<h2 id=${titleId} class="sr-only">${title}</h2>`
        : html`<header class="modal-head">
            ${icon ? html`<span class=${cx('modal-icon', tone && `modal-icon--${tone}`)}><${Icon} name=${icon} size=${20} /></span>` : null}
            <div class="grow">
              <h2 id=${titleId} class="modal-title display">${title}</h2>
              ${subtitle ? html`<p class="muted">${subtitle}</p>` : null}
            </div>
            ${dismissible && onClose ? html`<${IconButton} icon="close" label=${t('common.close')} onClick=${requestClose} />` : null}
          </header>`}
      <div class="modal-body">${children}</div>
      ${footer ? html`<footer class="modal-foot">${footer}</footer>` : null}
    </div>
  </dialog>`;
}

/** Renders the dialogs opened with askDialog() / confirmDialog(). */
export function DialogHost() {
  const dialogs = useStoreValue(dialogStore);
  return dialogs.map(
    (d) => html`<${Modal}
      key=${d.id}
      title=${d.title}
      size="sm"
      tone=${d.tone === 'danger' ? 'danger' : null}
      icon=${d.icon || (d.tone === 'danger' ? 'alert' : null)}
      onClose=${() => closeDialog(d.id, null)}
      footer=${d.choices.map(
        (c, i) => html`<${Button}
          key=${c.id}
          variant=${c.variant || 'soft'}
          autofocus=${i === (d.focus === undefined ? 0 : d.focus)}
          onClick=${() => closeDialog(d.id, c.id)}
        >${c.label}<//>`,
      )}
    >
      ${d.text ? html`<p class="pretty">${d.text}</p>` : null}
      ${d.bullets ? html`<ul class="bullets">${d.bullets.map((b, i) => html`<li key=${i}>${b}</li>`)}</ul>` : null}
    <//>`,
  );
}
