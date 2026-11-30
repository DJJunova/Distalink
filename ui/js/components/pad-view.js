// Live drawing of a controller. The SVG renders once; "controllers.state" snapshots are
// applied straight to the DOM (once per frame at most), so a 60 Hz input never re-renders.
import { html, useEffect, useRef } from '../lib/preact.js';
import { on } from '../bridge.js';
import { t } from '../lib/i18n.js';
import { fmtNumber } from '../lib/format.js';

const BITS = {
  cross: 1, circle: 2, square: 4, triangle: 8, left: 16, right: 32, up: 64, down: 128,
  l1: 256, r1: 512, l3: 1024, r3: 2048, options: 4096, share: 8192, touchpad: 16384, ps: 32768,
};
const NAMES = Object.keys(BITS);
const STICK_TRAVEL = 11;

export function PadView({ padId }) {
  const root = useRef(null);

  useEffect(() => {
    const el = root.current;
    if (!el) return undefined;
    const q = (sel) => el.querySelector(sel);
    const buttons = {};
    for (const name of NAMES) buttons[name] = q(`[data-b="${name}"]`);
    const nodes = {
      ls: q('[data-s="l"]'), rs: q('[data-s="r"]'),
      l2: q('[data-t="l2"]'), r2: q('[data-t="r2"]'),
      touches: [q('[data-touch="0"]'), q('[data-touch="1"]')],
      pressed: q('[data-out="pressed"]'),
    };
    const outs = {};
    for (const node of el.querySelectorAll('[data-out]')) outs[node.dataset.out] = node;
    const bars = {};
    for (const node of el.querySelectorAll('[data-bar]')) bars[node.dataset.bar] = node;

    let pending = null;
    let frame = 0;
    let lastButtons = -1;
    const text = (key, value) => {
      const node = outs[key];
      if (node && node.textContent !== value) node.textContent = value;
    };
    const paint = () => {
      frame = 0;
      const s = pending;
      if (!s) return;
      if (s.buttons !== lastButtons) {
        lastButtons = s.buttons;
        const down = [];
        for (const name of NAMES) {
          const isDown = (s.buttons & BITS[name]) !== 0;
          if (buttons[name]) buttons[name].classList.toggle('on', isDown);
          if (isDown) down.push(t(`pad.${name}`));
        }
        text('pressed', down.length ? down.join(', ') : t('controllers.test.none'));
      }
      nodes.ls.setAttribute('transform', `translate(${(s.lx * STICK_TRAVEL).toFixed(1)} ${(s.ly * STICK_TRAVEL).toFixed(1)})`);
      nodes.rs.setAttribute('transform', `translate(${(s.rx * STICK_TRAVEL).toFixed(1)} ${(s.ry * STICK_TRAVEL).toFixed(1)})`);
      nodes.l2.setAttribute('width', ((s.l2 / 255) * 80).toFixed(1));
      nodes.r2.setAttribute('width', ((s.r2 / 255) * 80).toFixed(1));
      for (let i = 0; i < 2; i++) {
        const touch = s.touches && s.touches[i];
        const node = nodes.touches[i];
        if (touch) {
          node.setAttribute('cx', (205 + touch.x * 150).toFixed(1));
          node.setAttribute('cy', (72 + touch.y * 78).toFixed(1));
          node.style.display = '';
        } else {
          node.style.display = 'none';
        }
      }
      text('lx', fmtNumber(s.lx, 2));
      text('ly', fmtNumber(s.ly, 2));
      text('rx', fmtNumber(s.rx, 2));
      text('ry', fmtNumber(s.ry, 2));
      text('l2', fmtNumber((s.l2 / 255) * 100) + ' %');
      text('r2', fmtNumber((s.r2 / 255) * 100) + ' %');
      const axes = ['x', 'y', 'z'];
      for (let i = 0; i < 3; i++) {
        const g = (s.gyro && s.gyro[i]) || 0;
        const a = (s.accel && s.accel[i]) || 0;
        text(`g${axes[i]}`, fmtNumber(g, 2));
        text(`a${axes[i]}`, fmtNumber(a, 2));
        if (bars[`g${axes[i]}`]) bars[`g${axes[i]}`].style.setProperty('--v', String(Math.max(-1, Math.min(1, g / 2))));
        if (bars[`a${axes[i]}`]) bars[`a${axes[i]}`].style.setProperty('--v', String(Math.max(-1, Math.min(1, a))));
      }
    };
    const off = on('controllers.state', (snapshot) => {
      if (!snapshot || (padId !== undefined && snapshot.id !== padId)) return;
      pending = snapshot;
      if (!frame) frame = requestAnimationFrame(paint);
    });
    return () => {
      off();
      if (frame) cancelAnimationFrame(frame);
    };
  }, [padId]);

  const axis = (kind, a) => html`<div class="pad-axis">
    <span class="pad-axis-name">${a.toUpperCase()}</span>
    <span class="pad-bar" data-bar=${`${kind}${a}`}><i /></span>
    <span class="tnum pad-axis-value" data-out=${`${kind}${a}`}>0</span>
  </div>`;

  return html`<div class="pad" ref=${root}>
    <svg class="pad-svg" viewBox="0 0 560 330" role="img" aria-label=${t('controllers.test.drawing')}>
      <path class="pad-body" d="M150 60 Q280 34 410 60 C470 60 500 122 520 232 C532 302 470 322 440 272 L400 216 Q280 202 160 216 L120 272 C90 322 28 302 40 232 C60 122 90 60 150 60 Z" />
      <rect class="pad-track" x="110" y="12" width="80" height="12" rx="4" />
      <rect class="pad-fill" data-t="l2" x="110" y="12" width="0" height="12" rx="4" />
      <rect class="pad-track" x="370" y="12" width="80" height="12" rx="4" />
      <rect class="pad-fill" data-t="r2" x="370" y="12" width="0" height="12" rx="4" />
      <rect class="pad-btn" data-b="l1" x="110" y="32" width="80" height="14" rx="6" />
      <rect class="pad-btn" data-b="r1" x="370" y="32" width="80" height="14" rx="6" />
      <rect class="pad-btn pad-touchpad" data-b="touchpad" x="205" y="72" width="150" height="78" rx="14" />
      <circle class="pad-touch" data-touch="0" cx="280" cy="111" r="8" style="display:none" />
      <circle class="pad-touch" data-touch="1" cx="280" cy="111" r="8" style="display:none" />
      <rect class="pad-btn" data-b="share" x="180" y="78" width="12" height="24" rx="6" />
      <rect class="pad-btn" data-b="options" x="368" y="78" width="12" height="24" rx="6" />
      <rect class="pad-btn" data-b="up" x="117" y="96" width="16" height="23" rx="4" />
      <rect class="pad-btn" data-b="down" x="117" y="131" width="16" height="23" rx="4" />
      <rect class="pad-btn" data-b="left" x="96" y="117" width="23" height="16" rx="4" />
      <rect class="pad-btn" data-b="right" x="131" y="117" width="23" height="16" rx="4" />
      <g class="pad-face" data-b="triangle"><circle cx="435" cy="99" r="12" /><path d="M435 92.500l6 10.500h-12z" /></g>
      <g class="pad-face" data-b="circle"><circle cx="461" cy="125" r="12" /><circle class="pad-glyph" cx="461" cy="125" r="5.500" /></g>
      <g class="pad-face" data-b="cross"><circle cx="435" cy="151" r="12" /><path d="M430 146l10 10M440 146l-10 10" /></g>
      <g class="pad-face" data-b="square"><circle cx="409" cy="125" r="12" /><rect class="pad-glyph" x="404" y="120" width="10" height="10" /></g>
      <circle class="pad-well" cx="205" cy="192" r="30" />
      <circle class="pad-well" cx="355" cy="192" r="30" />
      <g data-s="l"><circle class="pad-stick" data-b="l3" cx="205" cy="192" r="19" /></g>
      <g data-s="r"><circle class="pad-stick" data-b="r3" cx="355" cy="192" r="19" /></g>
      <circle class="pad-btn" data-b="ps" cx="280" cy="192" r="10" />
    </svg>
    <div class="pad-read">
      <div class="pad-read-block">
        <h4 class="label">${t('controllers.test.sticks')}</h4>
        <dl class="pad-values">
          <div><dt>${t('controllers.test.leftStick')}</dt><dd class="tnum"><span data-out="lx">0</span> · <span data-out="ly">0</span></dd></div>
          <div><dt>${t('controllers.test.rightStick')}</dt><dd class="tnum"><span data-out="rx">0</span> · <span data-out="ry">0</span></dd></div>
          <div><dt>L2</dt><dd class="tnum" data-out="l2">0 %</dd></div>
          <div><dt>R2</dt><dd class="tnum" data-out="r2">0 %</dd></div>
        </dl>
      </div>
      <div class="pad-read-block">
        <h4 class="label">${t('controllers.test.gyro')}</h4>
        ${axis('g', 'x')}${axis('g', 'y')}${axis('g', 'z')}
      </div>
      <div class="pad-read-block">
        <h4 class="label">${t('controllers.test.accel')}</h4>
        ${axis('a', 'x')}${axis('a', 'y')}${axis('a', 'z')}
      </div>
      <div class="pad-read-block pad-read-wide">
        <h4 class="label">${t('controllers.test.pressed')}</h4>
        <p class="strong" data-out="pressed" aria-live="off">${t('controllers.test.none')}</p>
      </div>
    </div>
  </div>`;
}
