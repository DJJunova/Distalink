// Appearance: everything is stored with ui.set and applied through CSS custom properties,
// so each change shows immediately. Presets are token sets over the same options.
import { html, cx, useRef, useState } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t } from '../lib/i18n.js';
import { fmtPct, fmtBytes, fmtNumber } from '../lib/format.js';
import { usePref, setPref } from '../lib/prefs.js';
import {
  APPEARANCE_KEY, BG_IMAGE_KEY, ACCENT_SWATCHES, HERO_SWATCHES, FONT_PAIRS, PRESET_IDS,
  sanitizeAppearance, patchAppearance, applyPreset, activePreset, imageFileToDataUrl,
  exportAppearance, importAppearance, resetAppearance, saveLayout, DEFAULT_LAYOUT,
} from '../lib/appearance.js';
import { readableOn, contrast } from '../lib/color.js';
import { getSections } from '../lib/schema.js';
import { setSetting, resetSetting } from '../lib/actions.js';
import { confirmDialog } from '../lib/dialogs.js';
import { pushToast } from '../lib/toasts.js';
import { href } from '../lib/router.js';
import { PageHeader, Button, ButtonLink, Notice } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Segmented, Slider, Swatches, ColorField } from '../components/form.js';
import { SettingsGroup } from '../components/setting-item.js';
import { ConsoleAvatar } from '../components/console-avatar.js';
import { CustomizeDialog } from './consoles.js';

const PREVIEW = {
  'bento-light': { ground: '#ECEEF2', surface: '#FFFFFF', hero: '#101418', accent: '#4B3FE4', line: 'transparent', radius: 6, side: false },
  'bento-dark': { ground: '#0B0D11', surface: '#15191F', hero: '#F1F3F6', accent: '#6457F0', line: 'transparent', radius: 6, side: false },
  carbone: { ground: '#0B0C0E', surface: '#131519', hero: '#191C21', accent: '#6AA5FF', line: '#30343B', radius: 2, side: true },
  signal: { ground: '#0D0D0B', surface: '#151513', hero: '#1C1C19', accent: '#D4F53C', line: '#45453F', radius: 2, side: false },
};

function Row({ label, help, children, stacked = false, id }) {
  return html`<div class=${cx('set-row', stacked && 'set-row--stacked')}>
    <div class="set-text">
      <span class="set-label" id=${id || null}>${label}</span>
      ${help ? html`<span class="set-help pretty">${help}</span>` : null}
    </div>
    <div class="set-ctl">${children}</div>
  </div>`;
}

function Section({ title, text, children }) {
  return html`<section class="tile set-group" aria-label=${title}>
    <h2 class="label set-group-title">${title}</h2>
    ${text ? html`<p class="muted pretty">${text}</p>` : null}
    <div class="set-list">${children}</div>
  </section>`;
}

function PresetCard({ id, active }) {
  const p = PREVIEW[id];
  const border = p.line === 'transparent' ? 'none' : `1px solid ${p.line}`;
  const box = (extra) => `border-radius:${p.radius}px;border:${border};${extra}`;
  return html`<button type="button" class="preset" role="radio" aria-checked=${active ? 'true' : 'false'} onClick=${() => applyPreset(id)}>
    <span class="preset-thumb" style=${`background:${p.ground}`} aria-hidden="true">
      ${p.side ? html`<span class="preset-rail" style=${box(`background:${p.surface}`)} />` : html`<span class="preset-bar" style=${box(`background:${p.surface}`)} />`}
      <span class="preset-grid">
        <span style=${box(`background:${p.hero};grid-column:span 2`)}><i style=${`background:${p.accent};border-radius:${p.radius}px`} /></span>
        <span style=${box(`background:${p.surface}`)} />
        <span style=${box(`background:${p.accent}`)} />
        <span style=${box(`background:${p.surface}`)} />
        <span style=${box(`background:${p.surface}`)} />
      </span>
    </span>
    <span class="preset-name">
      <span class="strong">${t(`appearance.preset.${id}`)}</span>
      <span class="muted small">${t(`appearance.preset.${id}.text`)}</span>
    </span>
    ${active ? html`<span class="preset-check"><${Icon} name="check" size=${14} /></span>` : null}
  </button>`;
}

function HudPreview({ appearance }) {
  const text = appearance.hudStyle === 'text';
  return html`<div class="hud-preview" aria-hidden="true">
    <div class="hud" data-mode="compact" data-health="excellent" style="position:static">
      <div class="hud-line">
        <span class="hud-health"><i class="hud-dot" /><span>${t('health.good')}</span></span>
        <span class="hud-v">60 ${t('unit.fps')}</span>
        <span class="hud-v">4 ms</span>
        <span class="hud-v">${fmtNumber(28.4, 1)} ${t('unit.mbps')}</span>
        ${text ? null : html`<span class="hud-v hud-dim">${t('hud.loss', { v: fmtPct(0) })}</span>`}
      </div>
    </div>
  </div>`;
}

function downloadJson(name, data) {
  const blob = new Blob([JSON.stringify(data, null, 2)], { type: 'application/json' });
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 4000);
}

export function Appearance() {
  const appearance = sanitizeAppearance(usePref(APPEARANCE_KEY, null));
  const bgImage = usePref(BG_IMAGE_KEY, null);
  const [consoles, settings, system] = useApp((s) => [s.consoles, s.settings, s.system]);
  const [customizing, setCustomizing] = useState(null);
  const [scaleDraft, setScaleDraft] = useState(null);
  const [busyImage, setBusyImage] = useState(false);
  const imageInput = useRef(null);
  const importInput = useRef(null);
  const set = (patch, options) => patchAppearance(patch, options);
  const preset = activePreset(appearance);
  const onAccent = readableOn(appearance.accent);
  const hudGroup = getSections().flatMap((s) => s.groups).find((g) => g.id === 'hud');
  const reducedBySystem = window.matchMedia('(prefers-reduced-motion: reduce)').matches;

  const chooseImage = async (e) => {
    const file = e.target.files && e.target.files[0];
    e.target.value = '';
    if (!file) return;
    setBusyImage(true);
    try {
      const url = await imageFileToDataUrl(file);
      setPref(BG_IMAGE_KEY, url);
      set({ bgKind: 'image' });
    } catch (err) {
      const reason = ['type', 'size', 'decode', 'tooLarge'].includes(err.message) ? err.message : 'decode';
      pushToast({ level: 'error', message: t(`appearance.bg.error.${reason}`) });
    }
    setBusyImage(false);
  };

  const doImport = async (e) => {
    const file = e.target.files && e.target.files[0];
    e.target.value = '';
    if (!file) return;
    if (file.size > 6 * 1024 * 1024) {
      pushToast({ level: 'error', message: t('appearance.io.tooBig') });
      return;
    }
    try {
      importAppearance(JSON.parse(await file.text()));
      pushToast({ level: 'success', message: t('appearance.io.imported') });
    } catch {
      pushToast({ level: 'error', message: t('appearance.io.invalid') });
    }
  };

  const doReset = async () => {
    const ok = await confirmDialog({
      title: t('appearance.io.resetTitle'),
      text: t('appearance.io.resetText'),
      confirmLabel: t('appearance.io.resetConfirm'),
      danger: true,
    });
    if (ok) resetAppearance();
  };

  const seg = (key, values, extra = {}) =>
    html`<${Segmented}
      label=${t(`appearance.${key}`)}
      value=${appearance[key]}
      onChange=${(v) => set({ [key]: v })}
      options=${values.map((v) => ({ value: v, label: t(`appearance.${key}.${v}`), icon: extra[v] }))}
    />`;

  return html`<div class="page page--form">
    <${PageHeader} title=${t('nav.appearance')} subtitle=${t('appearance.subtitle')}>
      <${Button} icon="download" onClick=${() => downloadJson('distalink-apparence.json', exportAppearance())}>${t('appearance.io.export')}<//>
      <${Button} icon="upload" onClick=${() => importInput.current && importInput.current.click()}>${t('appearance.io.import')}<//>
      <input ref=${importInput} type="file" accept="application/json,.json" hidden onChange=${doImport} />
    <//>

    <section class="tile set-group" aria-label=${t('appearance.presets')}>
      <div class="tile-head">
        <h2 class="label">${t('appearance.presets')}</h2>
        <span class="muted small">${preset ? t('appearance.presetActive', { name: t(`appearance.preset.${preset}`) }) : t('appearance.presetCustom')}</span>
      </div>
      <div class="presets" role="radiogroup" aria-label=${t('appearance.presets')}>
        ${PRESET_IDS.map((id) => html`<${PresetCard} key=${id} id=${id} active=${preset === id} />`)}
      </div>
    </section>

    <${Section} title=${t('appearance.section.theme')}>
      <${Row} label=${t('appearance.theme')} help=${t('appearance.theme.help')}>${seg('theme', ['light', 'dark', 'auto'], { light: 'sun', dark: 'moon', auto: 'auto' })}<//>
      <${Row} label=${t('appearance.palette')} help=${t('appearance.palette.help')}>${seg('palette', ['bento', 'carbone', 'signal'])}<//>
      <${Row} label=${t('appearance.nav')} help=${t('appearance.nav.help')}>${seg('nav', ['top', 'side'], { top: 'topbar', side: 'sidebar' })}<//>
    <//>

    <${Section} title=${t('appearance.section.colors')}>
      <${Row} label=${t('appearance.accent')} help=${t('appearance.accent.help', { on: onAccent === '#F3F5F8' ? t('appearance.accent.onLight') : t('appearance.accent.onDark'), ratio: fmtNumber(contrast(onAccent, appearance.accent), 1) })} stacked>
        <div class="stack">
          <${Swatches} label=${t('appearance.accent')} colors=${ACCENT_SWATCHES} value=${appearance.accent} onChange=${(c) => set({ accent: c })} />
          <${ColorField} label=${t('appearance.accent.custom')} value=${appearance.accent} onInput=${(c) => set({ accent: c }, { debounce: 120 })} onCommit=${(c) => set({ accent: c })} />
        </div>
      <//>
      <${Row} label=${t('appearance.heroMode')} help=${t('appearance.heroMode.help')} stacked>
        <div class="stack">
          ${seg('heroMode', ['ink', 'accent', 'surface', 'custom'])}
          ${appearance.heroMode === 'custom'
            ? html`<${Swatches} label=${t('appearance.heroColor')} colors=${HERO_SWATCHES} value=${appearance.heroColor} onChange=${(c) => set({ heroColor: c })} />
                <${ColorField} label=${t('appearance.heroColor')} value=${appearance.heroColor} onInput=${(c) => set({ heroColor: c }, { debounce: 120 })} onCommit=${(c) => set({ heroColor: c })} />`
            : null}
        </div>
      <//>
    <//>

    <${Section} title=${t('appearance.section.shape')}>
      <${Row} label=${t('appearance.radius')} help=${t('appearance.radius.help')}>
        <div class="set-slider">
          <${Slider} label=${t('appearance.radius')} value=${appearance.radius} min=${0} max=${32} step=${1} onInput=${(v) => set({ radius: v }, { debounce: 150 })} onCommit=${(v) => set({ radius: v })} />
          <output class="set-value tnum">${appearance.radius} px</output>
        </div>
      <//>
      <${Row} label=${t('appearance.density')} help=${t('appearance.density.help')}>${seg('density', ['compact', 'comfortable', 'airy'])}<//>
      <${Row} label=${t('appearance.scale')} help=${t('appearance.scale.help')}>
        <div class="set-slider">
          <${Slider}
            label=${t('appearance.scale')}
            value=${appearance.scale}
            min=${90}
            max=${130}
            step=${5}
            valueText=${(v) => fmtPct(v)}
            onInput=${(v) => setScaleDraft(v)}
            onCommit=${(v) => {
              setScaleDraft(null);
              set({ scale: v });
            }}
          />
          <output class="set-value tnum">${fmtPct(scaleDraft === null ? appearance.scale : scaleDraft)}</output>
        </div>
      <//>
    <//>

    <${Section} title=${t('appearance.section.type')}>
      <div class="fontpairs" role="radiogroup" aria-label=${t('appearance.fonts')}>
        ${Object.keys(FONT_PAIRS).map((id) => {
          const pair = FONT_PAIRS[id];
          return html`<button key=${id} type="button" class="fontpair" role="radio" aria-checked=${appearance.fonts === id ? 'true' : 'false'} onClick=${() => set({ fonts: id })}>
            <span class="fontpair-sample" style=${`font-family:${pair.display};font-weight:${pair.weight};letter-spacing:${pair.tracking}`}>PS5 du salon</span>
            <span class="fontpair-body" style=${`font-family:${pair.body}`}>${t('appearance.fonts.sample')}</span>
            <span class="fontpair-name">${t(`appearance.fonts.${id}`)}</span>
          </button>`;
        })}
      </div>
      <${Row} label=${t('appearance.numerals')} help=${t('appearance.numerals.help')}>
        <div class="row">
          <span class="num" style="font-size:2.8rem" aria-hidden="true">1080 · 4K</span>
          ${seg('numerals', ['proportional', 'mono'])}
        </div>
      <//>
    <//>

    <${Section} title=${t('appearance.section.background')}>
      <${Row} label=${t('appearance.bgKind')} help=${t('appearance.bgKind.help')}>${seg('bgKind', ['plain', 'pattern', 'image'])}<//>
      ${appearance.bgKind === 'pattern' ? html`<${Row} label=${t('appearance.bgPattern')}>${seg('bgPattern', ['dots', 'grid', 'lines'])}<//>` : null}
      ${appearance.bgKind === 'image'
        ? html`<${Row} label=${t('appearance.bg.image')} help=${t('appearance.bg.imageHelp')} stacked>
              <div class="row row--wrap">
                ${bgImage ? html`<span class="bg-thumb" style=${`background-image:url("${bgImage}")`} role="img" aria-label=${t('appearance.bg.current')} />` : null}
                <${Button} icon="image" busy=${busyImage} onClick=${() => imageInput.current && imageInput.current.click()}>${bgImage ? t('appearance.bg.change') : t('appearance.bg.choose')}<//>
                ${bgImage ? html`<${Button} variant="ghost" icon="trash" onClick=${() => { setPref(BG_IMAGE_KEY, null); set({ bgKind: 'plain' }); }}>${t('appearance.bg.remove')}<//>` : null}
                ${bgImage ? html`<span class="muted small">${t('appearance.bg.size', { size: fmtBytes(Math.round(bgImage.length * 0.75)) })}</span>` : null}
                <input ref=${imageInput} type="file" accept="image/png,image/jpeg,image/webp,image/avif,image/bmp,image/gif" hidden onChange=${chooseImage} />
              </div>
            <//>
            <${Row} label=${t('appearance.bgDim')} help=${t('appearance.bgDim.help')}>
              <div class="set-slider">
                <${Slider} label=${t('appearance.bgDim')} value=${appearance.bgDim} min=${0} max=${90} step=${5} onInput=${(v) => set({ bgDim: v }, { debounce: 150 })} onCommit=${(v) => set({ bgDim: v })} />
                <output class="set-value tnum">${fmtPct(appearance.bgDim)}</output>
              </div>
            <//>`
        : null}
    <//>

    <${Section} title=${t('appearance.section.motion')}>
      <${Row} label=${t('appearance.motion')} help=${t('appearance.motion.help')}>${seg('motion', ['full', 'reduced', 'none'])}<//>
      ${reducedBySystem && appearance.motion === 'full' ? html`<${Notice} icon="info">${t('appearance.motion.system')}<//>` : null}
    <//>

    <${Section} title=${t('appearance.section.home')} text=${t('appearance.home.text')}>
      <div class="row row--wrap">
        <${ButtonLink} variant="solid" icon="layout" href=${href('home', { edit: '1' })}>${t('home.editLayout')}<//>
        <${Button} icon="reset" onClick=${() => { saveLayout(DEFAULT_LAYOUT.map((x) => ({ ...x }))); pushToast({ level: 'success', message: t('home.edit.resetAnnounce'), duration: 2500 }); }}>${t('home.edit.reset')}<//>
      </div>
    <//>

    <${Section} title=${t('appearance.section.consoles')} text=${t('appearance.consoles.text')}>
      ${consoles.length
        ? consoles.map(
            (c) => html`<div class="set-row" key=${c.id}>
              <div class="row grow"><${ConsoleAvatar} console=${c} /><span class="strong truncate">${c.name}</span></div>
              <div class="set-ctl"><${Button} icon="palette" onClick=${() => setCustomizing(c.id)}>${t('consoles.customize.action')}<//></div>
            </div>`,
          )
        : html`<p class="muted">${t('appearance.consoles.none')}</p>`}
    <//>

    <${Section} title=${t('appearance.section.stream')} text=${t('appearance.stream.text')}>
      <${HudPreview} appearance=${appearance} />
      <${Row} label=${t('appearance.hudStyle')} help=${t('appearance.hudStyle.help')}>${seg('hudStyle', ['pill', 'panel', 'text'])}<//>
      <${Row} label=${t('appearance.hudOpacity')}>
        <div class="set-slider">
          <${Slider} label=${t('appearance.hudOpacity')} value=${appearance.hudOpacity} min=${40} max=${100} step=${5} onInput=${(v) => set({ hudOpacity: v }, { debounce: 150 })} onCommit=${(v) => set({ hudOpacity: v })} />
          <output class="set-value tnum">${fmtPct(appearance.hudOpacity)}</output>
        </div>
      <//>
      <${Row} label=${t('appearance.hudScale')}>
        <div class="set-slider">
          <${Slider} label=${t('appearance.hudScale')} value=${appearance.hudScale} min=${80} max=${150} step=${5} onInput=${(v) => set({ hudScale: v }, { debounce: 150 })} onCommit=${(v) => set({ hudScale: v })} />
          <output class="set-value tnum">${fmtPct(appearance.hudScale)}</output>
        </div>
      <//>
      <${Row} label=${t('appearance.menuPosition')} help=${t('appearance.menuPosition.help')}>${seg('menuPosition', ['dock', 'right', 'center'])}<//>
      <${Row} label=${t('appearance.menuTile')}>${seg('menuTile', ['s', 'm', 'l'])}<//>
    <//>

    ${hudGroup
      ? html`<${SettingsGroup}
          group=${hudGroup}
          values=${settings}
          onChange=${(key, v) => setSetting(key, v)}
          onReset=${(key) => resetSetting(key)}
          system=${system}
          getValue=${(key) => settings[key]}
        />`
      : null}

    <${Section} title=${t('appearance.section.io')} text=${t('appearance.io.text')}>
      <div class="row row--wrap">
        <${Button} icon="download" onClick=${() => downloadJson('distalink-apparence.json', exportAppearance())}>${t('appearance.io.export')}<//>
        <${Button} icon="upload" onClick=${() => importInput.current && importInput.current.click()}>${t('appearance.io.import')}<//>
        <${Button} variant="danger" icon="reset" onClick=${doReset}>${t('appearance.io.reset')}<//>
      </div>
    <//>

    ${customizing && consoles.find((c) => c.id === customizing)
      ? html`<${CustomizeDialog} console=${consoles.find((c) => c.id === customizing)} onClose=${() => setCustomizing(null)} />`
      : null}
  </div>`;
}
