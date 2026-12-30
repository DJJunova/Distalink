// Settings, "Apparence": what is behind the interface, its colours, its shapes, and the HUD.
// Everything but the first two is the interface's own (lib/look.js) and shows at once.
import { html, cx, useRef, useState } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t } from '../lib/i18n.js';
import { fmtPct } from '../lib/format.js';
import { usePref } from '../lib/prefs.js';
import { run } from '../lib/actions.js';
import { LOOK_KEY, ACCENTS, TONES, FONTS, DEFAULT_LOOK, sanitizeLook, patchLook, exportLook, importLook } from '../lib/look.js';
import { setPref } from '../lib/prefs.js';
import { href } from '../lib/router.js';
import { pushToast } from '../lib/toasts.js';
import { confirmDialog } from '../lib/dialogs.js';
import { sectionOf } from '../lib/settings-map.js';
import { Button } from '../components/ui.js';
import { Segmented, Slider, Swatches, ColorField } from '../components/form.js';
import { Sheet } from '../components/sheet.js';
import { SettingRows, useFound } from '../components/row.js';
import { HudSample } from '../components/hud.js';
import { PageWays } from './settings.js';

const useLook = () => sanitizeLook(usePref(LOOK_KEY, null));

/** name: its text and its place ("look.accent"), which a search leads to. */
function Row({ name, focus, help, children, whole = false }) {
  const ref = useRef(null);
  const found = focus === name;
  useFound(ref, found);
  return html`<div ref=${ref} class=${cx('r', whole ? 'r--whole' : 'r--under', found && 'r--found')} data-key=${name}><div class="r-text"><span class="r-name">${t(name)}</span>${help ? html`<span class="r-help">${help}</span>` : null}</div><div class="r-ctl">${children}</div></div>`;
}

/** A choice of the look among a few. */
function Choice({ look, name, values, focus, help, whole = false }) {
  return html`<${Row} name=${`look.${name}`} focus=${focus} help=${help} whole=${whole}>
    <${Segmented} wide label=${t(`look.${name}`)} value=${look[name]} options=${values.map((value) => ({ value, label: t(`look.${name}.${value}`) }))} onChange=${(value) => patchLook({ [name]: value })} />
  <//>`;
}

/** An amount. later: shown while it is dragged, but only taken at the end (it moves what is being dragged). */
function Amount({ look, name, min, max, focus, help, later = false }) {
  const [draft, setDraft] = useState(null);
  return html`<${Row} name=${`look.${name}`} focus=${focus} help=${help}>
    <${Slider}
      label=${t(`look.${name}`)}
      value=${look[name]}
      min=${min}
      max=${max}
      step=${5}
      valueText=${(v) => fmtPct(v)}
      onInput=${(v) => (later ? setDraft(v) : patchLook({ [name]: v }, { debounce: 150 }))}
      onCommit=${(v) => {
        setDraft(null);
        patchLook({ [name]: v });
      }}
    />
    <output class="r-value">${fmtPct(draft === null ? look[name] : draft)}</output>
  <//>`;
}

function save(name, data) {
  const url = URL.createObjectURL(new Blob([JSON.stringify(data, null, 2)], { type: 'application/json' }));
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 4000);
}

function Exchange({ focus }) {
  const input = useRef(null);
  const read = async (e) => {
    const file = e.target.files && e.target.files[0];
    e.target.value = '';
    if (!file) return;
    try {
      if (file.size > 100000) throw new Error('format');
      importLook(JSON.parse(await file.text()));
      pushToast({ level: 'success', message: t('look.imported') });
    } catch {
      pushToast({ level: 'error', message: t('look.notALook') });
    }
  };
  const reset = async () => {
    if (await confirmDialog({ title: t('look.reset.title'), text: t('look.reset.text'), confirmLabel: t('look.reset') })) setPref(LOOK_KEY, { ...DEFAULT_LOOK });
  };
  return html`<${Row} name="look.exchange" focus=${focus} help=${t('look.exchange.help')}>
    <div class="row row--wrap">
      <${Button} size="sm" icon="download" onClick=${() => save('distalink-apparence.json', exportLook())}>${t('look.export')}<//>
      <${Button} size="sm" icon="upload" onClick=${() => input.current && input.current.click()}>${t('look.import')}<//>
      <${Button} size="sm" icon="reset" onClick=${reset}>${t('look.reset')}<//>
    </div>
    <input ref=${input} type="file" accept="application/json,.json" hidden onChange=${read} />
  <//>`;
}

function HudPage({ focus }) {
  const look = useLook();
  const keys = sectionOf('look').pages.find((p) => p.id === 'hud').parts[0].keys;
  return html`<div class="hud-sample"><${HudSample} /></div>
    <${SettingRows} keys=${keys} focus=${focus} />
    <div class="rows">
      <${Choice} look=${look} focus=${focus} name="hudStyle" values=${['pill', 'panel', 'text']} />
      <${Amount} look=${look} focus=${focus} name="hudOpacity" min=${40} max=${100} />
      <${Amount} look=${look} focus=${focus} name="hudScale" min=${80} max=${150} />
    </div>`;
}

export function Look({ page, focus }) {
  const look = useLook();
  const ownAt = useApp((s) => (s.app.scene && s.app.scene.ownAt) || 0);
  if (page) return html`<${Sheet} id=${`look/${page.id}`} title=${t(`set.look.${page.id}`)} back=${href('settings', 'look')}><${HudPage} focus=${focus} /><//>`;
  const own = ownAt
    ? { text: '', actions: [{ label: t('scene.another'), run: () => run('scene.choose') }, { label: t('scene.remove'), run: () => run('scene.choose', { remove: true }) }] }
    : { text: '', actions: [{ label: t('scene.choose'), run: () => run('scene.choose') }] };
  const still = window.matchMedia('(prefers-reduced-motion: reduce)').matches;
  return html`<${Sheet} id="look" title=${t('set.look')}>
    <${SettingRows} keys=${sectionOf('look').main} focus=${focus} extras=${{ 'scene.background': own }} />
    <div class="rows">
      <${Row} name="look.accent" focus=${focus} help=${t('look.accent.help')} whole>
        <div class="row row--wrap">
          <${Swatches} label=${t('look.accent')} colors=${ACCENTS} value=${look.accent} onChange=${(accent) => patchLook({ accent })} />
          <${ColorField} label=${t('look.accent.other')} value=${look.accent} onInput=${(accent) => patchLook({ accent }, { debounce: 120 })} onCommit=${(accent) => patchLook({ accent })} />
        </div>
      <//>
      <${Choice} look=${look} focus=${focus} name="tone" values=${Object.keys(TONES)} help=${t('look.tone.help')} whole />
      <${Amount} look=${look} focus=${focus} name="veil" min=${0} max=${80} help=${t('look.veil.help')} />
      <${Choice} look=${look} focus=${focus} name="font" values=${Object.keys(FONTS)} />
      <${Amount} look=${look} focus=${focus} name="scale" min=${85} max=${130} later />
      <${Amount} look=${look} focus=${focus} name="round" min=${0} max=${100} />
      <${Choice} look=${look} focus=${focus} name="motion" values=${['full', 'reduced', 'none']} help=${still ? t('look.motion.system') : t('look.motion.help')} />
      <${Exchange} focus=${focus} />
    </div>
    <${PageWays} section="look" pages=${['hud']} />
  <//>`;
}
