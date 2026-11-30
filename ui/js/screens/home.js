// Home: a bento grid whose order, sizes and visibility belong to the user.
import { html, cx, useState, useRef, useLayoutEffect } from '../lib/preact.js';
import { useApp, useSession } from '../store.js';
import { t } from '../lib/i18n.js';
import { mainConsole } from '../lib/domain.js';
import { href, navigate } from '../lib/router.js';
import { usePref } from '../lib/prefs.js';
import { LAYOUT_KEY, sanitizeLayout, saveLayout, DEFAULT_LAYOUT, TILE_SIZES } from '../lib/appearance.js';
import { Button, ButtonLink, IconButton } from '../components/ui.js';
import { Segmented } from '../components/form.js';
import { Icon } from '../components/icon.js';
import { HeroTile, NetworkTile, ImageTile, ControllerTile, SessionsTile, ConsolesTile, ShortcutsTile, HotkeysTile } from './home-tiles.js';

// Columns (out of 12) per size, for each width class of the grid.
const SPANS = {
  wide: { s: 4, m: 6, l: 8 },
  mid: { s: 6, m: 6, l: 12 },
  narrow: { s: 12, m: 12, l: 12 },
};
const MIN_HEIGHT = { hero: 26, network: 20, image: 20, controller: 20, sessions: 10, consoles: 10, shortcuts: 10, hotkeys: 10 };
const TILE_CLASS = { hero: 'tile--hero', consoles: 'tile--pad-sm', shortcuts: 'tile--pad-sm', sessions: 'tile--pad-sm', hotkeys: 'tile--pad-sm' };

/** Packs tiles into rows of 12 columns and stretches each row so it has no hole. */
function packRows(tiles, mode) {
  const rows = [];
  let row = [];
  let used = 0;
  for (const tile of tiles) {
    const span = tile.id === 'shortcuts' && tile.size === 'l' ? 12 : SPANS[mode][tile.size];
    if (row.length && used + span > 12) {
      rows.push(row);
      row = [];
      used = 0;
    }
    row.push({ ...tile, span });
    used += span;
  }
  if (row.length) rows.push(row);
  for (const r of rows) {
    let total = r.reduce((a, x) => a + x.span, 0);
    for (let i = 0; total < 12; i++, total++) r[i % r.length].span++;
  }
  return rows.flat();
}

function useGridMode(ref) {
  const [mode, setMode] = useState('wide');
  useLayoutEffect(() => {
    const el = ref.current;
    if (!el) return undefined;
    const update = () => {
      const rem = parseFloat(getComputedStyle(document.documentElement).fontSize) || 10;
      const width = el.clientWidth / rem;
      setMode(width >= 84 ? 'wide' : width >= 58 ? 'mid' : 'narrow');
    };
    update();
    const ro = new ResizeObserver(update);
    ro.observe(el);
    return () => ro.disconnect();
  }, []);
  return mode;
}

function TileBody({ id, console: cons }) {
  switch (id) {
    case 'hero': return html`<${HeroTile} console=${cons} />`;
    case 'network': return html`<${NetworkTile} console=${cons} />`;
    case 'image': return html`<${ImageTile} console=${cons} />`;
    case 'controller': return html`<${ControllerTile} />`;
    case 'sessions': return html`<${SessionsTile} />`;
    case 'consoles': return html`<${ConsolesTile} selectedId=${cons ? cons.id : null} />`;
    case 'shortcuts': return html`<${ShortcutsTile} console=${cons} />`;
    case 'hotkeys': return html`<${HotkeysTile} />`;
    default: return null;
  }
}

export function Home({ route }) {
  const consoles = useApp((s) => s.consoles);
  const selectedId = useSession((s) => s.selectedConsoleId);
  const layout = sanitizeLayout(usePref(LAYOUT_KEY, null));
  const editing = route.query.edit === '1';
  const gridRef = useRef(null);
  const mode = useGridMode(gridRef);
  const [drag, setDrag] = useState(null);     // { id, overId, side, axis }
  const [announce, setAnnounce] = useState('');
  const cons = mainConsole(consoles, selectedId);

  const visible = layout.filter((x) => !x.hidden);
  const hidden = layout.filter((x) => x.hidden);
  const placed = packRows(visible, mode);

  const update = (next, message) => {
    saveLayout(next);
    if (message) setAnnounce(message);
  };
  const setSize = (id, size) => update(layout.map((x) => (x.id === id ? { ...x, size } : x)));
  const setHidden = (id, value) =>
    update(
      layout.map((x) => (x.id === id ? { ...x, hidden: value } : x)),
      t(value ? 'home.edit.hiddenAnnounce' : 'home.edit.shownAnnounce', { tile: t(`home.tile.${id}`) }),
    );
  const moveBy = (id, delta) => {
    const order = visible.map((x) => x.id);
    const from = order.indexOf(id);
    const to = Math.max(0, Math.min(order.length - 1, from + delta));
    if (from === to) return;
    order.splice(to, 0, order.splice(from, 1)[0]);
    const byId = Object.fromEntries(layout.map((x) => [x.id, x]));
    update([...order.map((x) => byId[x]), ...hidden], t('home.edit.movedAnnounce', { tile: t(`home.tile.${id}`), pos: to + 1, total: order.length }));
  };
  const dropOn = (id, overId, side) => {
    const order = visible.map((x) => x.id).filter((x) => x !== id);
    let index = order.indexOf(overId);
    if (index === -1) return;
    if (side === 'after') index += 1;
    order.splice(index, 0, id);
    const byId = Object.fromEntries(layout.map((x) => [x.id, x]));
    update([...order.map((x) => byId[x]), ...hidden], t('home.edit.movedAnnounce', { tile: t(`home.tile.${id}`), pos: index + 1, total: order.length }));
  };

  // Pointer drag on the handle: the handle captures the pointer, the tile under it is the target.
  const onHandleDown = (id, e) => {
    if (e.button !== undefined && e.button !== 0) return;
    e.preventDefault();
    try {
      e.currentTarget.setPointerCapture(e.pointerId);
    } catch {
      /* the pointer is already gone: the drag simply will not start */
    }
    setDrag({ id, overId: null, side: null, axis: 'x' });
  };
  const onHandleMove = (e) => {
    if (!drag) return;
    const under = document.elementFromPoint(e.clientX, e.clientY);
    const tile = under && under.closest ? under.closest('[data-tile]') : null;
    if (!tile || tile.dataset.tile === drag.id) {
      if (drag.overId) setDrag({ ...drag, overId: null, side: null });
      return;
    }
    const r = tile.getBoundingClientRect();
    const grid = gridRef.current.getBoundingClientRect();
    const axis = r.width > grid.width * 0.9 ? 'y' : 'x';
    const side = axis === 'x' ? (e.clientX < r.left + r.width / 2 ? 'before' : 'after') : e.clientY < r.top + r.height / 2 ? 'before' : 'after';
    if (drag.overId !== tile.dataset.tile || drag.side !== side) setDrag({ ...drag, overId: tile.dataset.tile, side, axis });
  };
  const onHandleUp = () => {
    if (drag && drag.overId) dropOn(drag.id, drag.overId, drag.side);
    setDrag(null);
  };
  const onHandleKey = (id, e) => {
    if (e.key === 'ArrowLeft' || e.key === 'ArrowUp') {
      e.preventDefault();
      moveBy(id, -1);
    } else if (e.key === 'ArrowRight' || e.key === 'ArrowDown') {
      e.preventDefault();
      moveBy(id, 1);
    }
  };

  const sizeOptions = TILE_SIZES.map((s) => ({ value: s, label: t(`home.edit.size.${s}.short`), title: t(`home.edit.size.${s}`) }));

  return html`<div class="page home-page">
    <header class="home-heading">
      <h1 class="display">${t('home.title')}</h1>
      ${!editing && visible.length ? html`<${ButtonLink} class="home-customize" icon="layout" href=${href('home', { edit: '1' })}>${t('home.editLayout')}<//>` : null}
    </header>
    ${editing
      ? html`<div class="edit-bar" role="region" aria-label=${t('home.editLayout')}>
          <p class="pretty"><strong>${t('home.edit.title')}</strong> ${t('home.edit.help')}</p>
          <${Button} variant="ghost" icon="reset" onClick=${() => update(DEFAULT_LAYOUT.map((x) => ({ ...x })), t('home.edit.resetAnnounce'))}>${t('home.edit.reset')}<//>
          <${Button} variant="primary" icon="check" onClick=${() => navigate(href('home'))}>${t('common.done')}<//>
        </div>`
      : null}

    <div class="bento" ref=${gridRef} data-edit=${editing ? 'true' : null}>
      ${placed.map((tile, index) => {
        const name = t(`home.tile.${tile.id}`);
        return html`<section
          key=${tile.id}
          class=${cx('tile', TILE_CLASS[tile.id])}
          aria-label=${name}
          data-tile=${tile.id}
          data-dragging=${drag && drag.id === tile.id ? 'true' : null}
          data-drop=${drag && drag.overId === tile.id ? drag.side : null}
          data-drop-axis=${drag && drag.overId === tile.id ? drag.axis : null}
          style=${`--span:${tile.span};--min-h:${MIN_HEIGHT[tile.id]}rem`}
        >
          ${editing
            ? html`<div class="tile-edit">
                <button
                  type="button"
                  class="btn btn--icon btn--ghost drag-handle"
                  aria-label=${t('home.edit.move', { tile: name, pos: index + 1, total: placed.length })}
                  title=${t('home.edit.moveHint')}
                  onPointerDown=${(e) => onHandleDown(tile.id, e)}
                  onPointerMove=${onHandleMove}
                  onPointerUp=${onHandleUp}
                  onPointerCancel=${() => setDrag(null)}
                  onKeyDown=${(e) => onHandleKey(tile.id, e)}
                ><${Icon} name="drag" size=${18} /></button>
                <span class="tile-edit-name truncate">${name}</span>
                <${Segmented} label=${t('home.edit.sizeOf', { tile: name })} value=${tile.size} options=${sizeOptions} onChange=${(v) => setSize(tile.id, v)} />
                <${IconButton} icon="eye-off" label=${t('home.edit.hide', { tile: name })} onClick=${() => setHidden(tile.id, true)} />
              </div>`
            : null}
          ${editing
            ? html`<div class="tile-content" inert=${true}><${TileBody} id=${tile.id} console=${cons} /></div>`
            : html`<${TileBody} id=${tile.id} console=${cons} />`}
        </section>`;
      })}
    </div>

    ${editing && hidden.length
      ? html`<div class="hidden-tray">
          <span class="strong">${t('home.edit.hiddenTiles')}</span>
          ${hidden.map(
            (x) => html`<${Button} key=${x.id} icon="eye" onClick=${() => setHidden(x.id, false)}>${t('home.edit.show', { tile: t(`home.tile.${x.id}`) })}<//>`,
          )}
        </div>`
      : null}
    ${!editing && !visible.length
      ? html`<div class="tile"><p class="muted">${t('home.allHidden')}</p><${Button} variant="primary" onClick=${() => navigate(href('home', { edit: '1' }))}>${t('home.editLayout')}<//></div>`
      : null}
    <div class="sr-only" role="status" aria-live="polite">${announce}</div>
  </div>`;
}
