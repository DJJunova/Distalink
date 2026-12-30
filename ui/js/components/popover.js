// Menus and selects built on the Popover API (top layer, light dismiss, Escape) and CSS
// anchor positioning, so they are never clipped by a tile and need no positioning script.
import { html, cx, useRef, useState, useEffect, useUid } from '../lib/preact.js';
import { Icon } from './icon.js';
import { Badge } from './ui.js';
import { fold } from '../lib/schema.js';

function items(container) {
  return [...container.querySelectorAll('.pop-item:not(:disabled):not([aria-disabled="true"])')];
}

function moveFocus(container, delta, absolute) {
  const list = items(container);
  if (!list.length) return;
  const index = list.indexOf(document.activeElement);
  let next;
  if (absolute === 'first') next = 0;
  else if (absolute === 'last') next = list.length - 1;
  else next = index === -1 ? (delta > 0 ? 0 : list.length - 1) : (index + delta + list.length) % list.length;
  list[next].focus();
}

function useTypeahead() {
  const state = useRef({ buffer: '', timer: 0 });
  return (container, key) => {
    const s = state.current;
    clearTimeout(s.timer);
    s.buffer += fold(key);
    s.timer = setTimeout(() => {
      s.buffer = '';
    }, 700);
    const match = items(container).find((el) => fold(el.dataset.label || el.textContent).trim().startsWith(s.buffer));
    if (match) match.focus();
  };
}

/**
 * While a popover is open, a scroll of what holds its button closes it. Anchored, it would
 * follow its button, and the region of the title bar it keeps (see controls.css) with it:
 * WebView2 rebuilds every title-bar window each time a region moves, so on every frame of the
 * scroll. Its own list scrolling is not such a scroll.
 */
function useCloseOnScroll(open, pop) {
  useEffect(() => {
    if (!open) return undefined;
    const onScroll = (e) => {
      const el = pop.current;
      const scroller = e.target;
      if (!el || !scroller || !scroller.contains || el.contains(scroller) || !scroller.contains(el)) return;
      if (el.matches(':popover-open')) el.hidePopover();
    };
    document.addEventListener('scroll', onScroll, true);
    return () => document.removeEventListener('scroll', onScroll, true);
  }, [open]);
}

function listKeyDown(e, container, typeahead) {
  switch (e.key) {
    case 'ArrowDown':
      e.preventDefault();
      moveFocus(container, 1);
      break;
    case 'ArrowUp':
      e.preventDefault();
      moveFocus(container, -1);
      break;
    case 'Home':
      e.preventDefault();
      moveFocus(container, 0, 'first');
      break;
    case 'End':
      e.preventDefault();
      moveFocus(container, 0, 'last');
      break;
    case 'Tab':
      container.hidePopover();
      break;
    default:
      if (e.key.length === 1 && !e.ctrlKey && !e.altKey && !e.metaKey && e.key !== ' ') typeahead(container, e.key);
  }
}

/**
 * Drop-down menu.
 * items: [{ label, sub?, icon?, onSelect, disabled?, danger?, checked? } | { separator: true } | { title }]
 * The trigger is a button rendered from `trigger` (content) and `buttonClass`.
 */
export function Menu({ items: entries, trigger, label, buttonClass = 'btn btn--icon btn--ghost', place = 'bottom-end', wide = false, disabled = false }) {
  const id = useUid('menu');
  const pop = useRef(null);
  const [open, setOpen] = useState(false);
  const typeahead = useTypeahead();
  // Items render once the popover is open: move the focus in after that render.
  useEffect(() => {
    if (open && pop.current) moveFocus(pop.current, 0, 'first');
  }, [open]);
  useCloseOnScroll(open, pop);
  return html`
    <button
      type="button"
      class=${buttonClass}
      popovertarget=${id}
      aria-haspopup="menu"
      aria-expanded=${open ? 'true' : 'false'}
      aria-label=${label || null}
      title=${label || null}
      disabled=${disabled}
      style=${`anchor-name:--${id}`}
      onKeyDown=${(e) => {
        if (e.key === 'ArrowDown' && pop.current && !open) {
          e.preventDefault();
          pop.current.showPopover();
        }
      }}
    >${trigger}</button>
    <div
      id=${id}
      ref=${pop}
      popover="auto"
      role="menu"
      class=${cx('pop', wide && 'pop--wide')}
      data-place=${place}
      style=${`position-anchor:--${id}`}
      onToggle=${(e) => setOpen(e.newState === 'open')}
      onKeyDown=${(e) => listKeyDown(e, pop.current, typeahead)}
    >
      ${open
        ? entries.map((it, i) => {
            if (!it) return null;
            if (it.separator) return html`<div class="pop-sep" role="separator" key=${`s${i}`} />`;
            if (it.title) return html`<div class="pop-title" key=${`t${i}`}>${it.title}</div>`;
            return html`<button
              key=${`i${i}`}
              type="button"
              role=${it.checked === undefined ? 'menuitem' : 'menuitemradio'}
              aria-checked=${it.checked === undefined ? null : it.checked ? 'true' : 'false'}
              class=${cx('pop-item', it.danger && 'pop-item--danger')}
              disabled=${it.disabled === true}
              tabindex="-1"
              data-label=${it.label}
              onClick=${() => {
                pop.current.hidePopover();
                if (it.onSelect) it.onSelect();
              }}
            >
              ${it.icon ? html`<${Icon} name=${it.icon} size=${18} />` : null}
              <span class="pop-item-main">
                ${it.label}
                ${it.sub ? html`<span class="pop-item-sub">${it.sub}</span>` : null}
              </span>
              ${it.badge ? html`<${Badge} tone=${it.badgeTone}>${it.badge}<//>` : null}
              ${it.checked ? html`<span class="pop-check"><${Icon} name="check" size=${16} /></span>` : null}
            </button>`;
          })
        : null}
    </div>
  `;
}

/**
 * Select: a button showing the current option and a listbox popover.
 * options: [{ value, label, sub?, disabled?, badge?, badgeTone?, note? }]
 */
export function Select({ value, options, onChange, label, labelledBy, disabled = false, placeholder, place, id: givenId, class: cls, bare = false }) {
  const auto = useUid('sel');
  const id = givenId || auto;
  const popId = `${id}-list`;
  const pop = useRef(null);
  const [open, setOpen] = useState(false);
  const typeahead = useTypeahead();
  const current = options.find((o) => o.value === value);
  // Options render once the popover is open: focus the selected one after that render.
  useEffect(() => {
    if (!open || !pop.current) return;
    const selected = pop.current.querySelector('[aria-selected="true"]:not(:disabled)');
    if (selected) selected.focus();
    else moveFocus(pop.current, 0, 'first');
  }, [open]);
  useCloseOnScroll(open, pop);
  return html`
    <button
      type="button"
      id=${id}
      class=${cx(bare ? 'pick-value' : 'select', cls)}
      popovertarget=${popId}
      role="combobox"
      aria-haspopup="listbox"
      aria-expanded=${open ? 'true' : 'false'}
      aria-controls=${popId}
      aria-label=${label || null}
      aria-labelledby=${labelledBy ? `${labelledBy} ${id}` : null}
      disabled=${disabled}
      style=${`anchor-name:--${id}`}
      onKeyDown=${(e) => {
        // (alone, the arrows go on from control to control and from value to value: lib/nav.js)
        if (e.altKey && (e.key === 'ArrowDown' || e.key === 'ArrowUp') && pop.current && !open) {
          e.preventDefault();
          pop.current.showPopover();
        }
      }}
    >
      ${bare ? (current ? current.label : placeholder || '–') : html`<span class="select-value">${current ? current.label : placeholder || '–'}</span><${Icon} name="chevron-down" size=${16} />`}
    </button>
    <div
      id=${popId}
      ref=${pop}
      popover="auto"
      role="listbox"
      class="pop"
      data-place=${place || null}
      aria-label=${label || null}
      aria-labelledby=${labelledBy || null}
      style=${`position-anchor:--${id}`}
      onToggle=${(e) => setOpen(e.newState === 'open')}
      onKeyDown=${(e) => listKeyDown(e, pop.current, typeahead)}
    >
      ${open
        ? options.map(
            (o) => html`<button
              key=${String(o.value)}
              type="button"
              role="option"
              aria-selected=${o.value === value ? 'true' : 'false'}
              class="pop-item"
              disabled=${o.disabled === true}
              tabindex="-1"
              data-label=${o.label}
              onClick=${() => {
                pop.current.hidePopover();
                if (o.value !== value) onChange(o.value);
              }}
            >
              <span class="pop-check">${o.value === value ? html`<${Icon} name="check" size=${16} />` : null}</span>
              <span class="pop-item-main">
                ${o.label}
                ${o.sub ? html`<span class="pop-item-sub">${o.sub}</span>` : null}
              </span>
              ${o.badge ? html`<${Badge} tone=${o.badgeTone}>${o.badge}<//>` : null}
            </button>`,
          )
        : null}
    </div>
  `;
}
