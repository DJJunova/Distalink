// A plain browser has no program to draw what is behind the page: the same picture and the same
// shades, made of an image and gradients. Never used in the application.
import { html } from '../lib/preact.js';
import { useStoreValue } from '../lib/mini-store.js';
import { useApp } from '../store.js';
import { sceneStore } from '../lib/scene.js';
import { LOOK_FILTERS } from '../lib/look.js';

const ramp = (to, [a, b, near, far], ink) => `linear-gradient(${to}, rgb(${ink} / ${a}) 0, rgb(${ink} / ${b}) ${near * 100}%, rgb(${ink} / 0) ${far * 100}%)`;

export function MockScene({ playing }) {
  const { console: id, look, split } = useStoreValue(sceneStore);
  const [consoles, style] = useApp((s) => [s.consoles, s.settings['image.look']]);
  const cons = consoles.find((c) => c.id === id) || consoles[0];
  const picture = (cons && cons.scene && cons.scene.small ? cons.scene.small : 'assets/scenes/valley-small.jpg').replace('-small', '');
  const ink = getComputedStyle(document.documentElement).getPropertyValue('--ink-rgb').trim() || '11 22 34';
  const shades = playing ? 'none' : [ramp('90deg', look.left, ink), ramp('270deg', look.right, ink), ramp('0deg', look.bottom, ink), ramp('180deg', look.top, ink), `linear-gradient(rgb(${ink} / ${look.veil || 0}) 0 0)`].join(',');
  return html`<div aria-hidden="true" style="position:fixed;inset:0;z-index:-1;overflow:hidden;background:#0b1622">
    <img src=${picture} alt="" style=${`position:absolute;inset:0;width:100%;height:100%;object-fit:cover;${!playing && look.blur ? 'filter:blur(2.4rem);scale:1.1' : ''}`} />
    ${split === null || playing
      ? null
      : html`<img src=${picture} alt="" style=${`position:absolute;inset:0;width:100%;height:100%;object-fit:cover;filter:${LOOK_FILTERS[style] || 'none'}`} />
          <img src=${picture} alt="" style=${`position:absolute;inset:0;width:100%;height:100%;object-fit:cover;filter:blur(1.5px) saturate(0.94);clip-path:inset(0 ${(1 - split) * 100}% 0 0)`} />`}
    <div style=${`position:absolute;inset:0;background:${shades}`}></div>
  </div>`;
}
