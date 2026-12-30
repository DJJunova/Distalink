// The settings: their sections at the left, one at a time in the panel at the right. The first
// ones of a section are all in view; the finer ones are one step further in. Which setting is
// where is lib/settings-map.js, what it is comes from the schema. Those of the picture are seen on
// the picture itself: the last one of the console, received at the left of a line, shown at its
// right.
import { html, useEffect, useRef, useState } from '../lib/preact.js';
import { useApp, useSession, getState } from '../store.js';
import { t, pick } from '../lib/i18n.js';
import { href, navigate } from '../lib/router.js';
import { getItem } from '../lib/schema.js';
import { fmtNumber, fmtResName } from '../lib/format.js';
import { defaultProfile, resolveUpscalerId, upscalerShort } from '../lib/domain.js';
import { setSetting, run } from '../lib/actions.js';
import { smoothnessExtras, dlss5Info } from '../lib/smoothness.js';
import { pushToast } from '../lib/toasts.js';
import { isOn } from '../lib/framegen.js';
import { useStoreValue } from '../lib/mini-store.js';
import { lazy } from '../lib/lazy.js';
import { showScene, shownConsole, usePreview, moveSplit, previewStore } from '../lib/scene.js';
import { LOOK_FILTERS } from '../lib/look.js';
import { SECTIONS, sectionOf } from '../lib/settings-map.js';
import { usePad, useStep, steered, focusFirst, inputMode, useFirstFocus } from '../lib/nav.js';
import { Icon } from '../components/icon.js';
import { Hints } from '../components/top.js';
import { Sheet, Ways } from '../components/sheet.js';
import { SettingBlock, SettingRows } from '../components/row.js';

const Controls = lazy(() => import('./set-controls.js'), 'Controls');
const Connection = lazy(() => import('./set-connection.js'), 'Connection');
const Consoles = lazy(() => import('./set-consoles.js'), 'Consoles');
const Look = lazy(() => import('./set-look.js'), 'Look');
const Application = lazy(() => import('./set-app.js'), 'Application');

// ------------------------------------------------------------------ the picture, received and shown
const rem = () => parseFloat(getComputedStyle(document.documentElement).fontSize) || 10;
/** Where the line can be: between the list and the panel, as shares of the window. In a small
 *  window there is no line (css/panels.css): the picture is the one shown, everywhere. */
function reach() {
  const width = window.innerWidth || 1;
  if (width <= 127 * rem()) return { from: 0, to: 0 };
  const from = (32 * rem()) / width;
  const sheet = Math.min(72 * rem(), width - 36 * rem()); // (--sheet, css/panels.css)
  return { from, to: Math.max(from + 0.02, (width - sheet - 5.2 * rem()) / width) };
}

/** The line between the two, held with the mouse (the arrows of the keyboard move it too). */
function Split() {
  const display = useApp((s) => s.system.display);
  const line = useRef(null);
  const [at, setAt] = useState(0.46);
  const [, resized] = useState(0);
  useEffect(() => {
    const onResize = () => {
      resized((n) => n + 1);
      place(at);
    };
    window.addEventListener('resize', onResize);
    return () => window.removeEventListener('resize', onResize);
  }, [at]);
  const { from, to } = reach();
  const place = (share) => {
    const r = reach();
    moveSplit(r.from + share * (r.to - r.from));
  };
  const move = (share) => {
    setAt(share);
    place(share);
  };
  usePreview(from + at * (to - from));
  useStep(line, (dir, again) => move(Math.max(0, Math.min(1, at + dir * (again ? 0.05 : 0.02)))));
  // With a controller: all received, half of each, all shown.
  usePad('extra', () => move(at > 0.7 ? 0.46 : at > 0.2 ? 0 : 1));
  const received = getState().profiles.length ? defaultProfile(getState().profiles).values['video.resolution'] : 1080;
  return html`<input ref=${line} class="split-drag" type="range" min="0" max="1" step="0.002" value=${at} aria-label=${t('image.split')} onInput=${(e) => move(Number(e.target.value))} data-skip />
    <div class="split" style=${`left:${((from + at * (to - from)) * 100).toFixed(3)}%`} aria-hidden="true">
      <span class="split-grip"><${Icon} name="compare" size=${26} /></span>
      <span class="split-tag split-tag--in">${t('image.received', { p: `${received}p` })}</span>
      <span class="split-tag split-tag--out">${t('image.shown', { p: fmtResName(display.height) })}</span>
    </div>`;
}

/** The styles, on the picture they will be on. */
function Looks({ focus }) {
  const [settings, consoles] = useApp((s) => [s.settings, s.consoles]);
  const selected = useSession((s) => s.selectedConsoleId);
  const item = getItem('image.look');
  const cons = shownConsole(consoles, selected);
  const picture = (cons && cons.scene && cons.scene.small) || 'assets/scenes/valley-small.jpg';
  const touched = TOUCHES.some((key) => settings[key] !== getItem(key).default);
  const ref = useRef(null);
  useEffect(() => {
    if (focus === 'image.look' && ref.current) focusFirst(ref.current);
  }, [focus]);
  return html`<section class="g" ref=${ref} data-key="image.look">
    <div class="g-head"><span>${pick(item.label)}</span></div>
    <div class="looks">
      ${item.options.map(
        (o) => html`<button type="button" key=${o.value} class="look" aria-pressed=${settings['image.look'] === o.value ? 'true' : 'false'} onClick=${() => setSetting('image.look', o.value)}>
          <span class="look-pic"><img src=${picture} alt="" decoding="async" style=${LOOK_FILTERS[o.value] ? `filter:${LOOK_FILTERS[o.value]}` : null} /></span>${pick(o.label)}
        </button>`,
      )}
      <a class="look" href=${href('settings', 'image', 'touch')} aria-pressed=${touched ? 'true' : 'false'}><span class="look-pic"><${Icon} name="sliders" size=${27} /></span>${t('image.yours')}</a>
    </div>
  </section>`;
}

const TOUCHES = sectionOf('image').pages.find((p) => p.id === 'touch').parts.flatMap((part) => part.keys);
// What this copy of the program lacks: where the published installer, which has it, is.
const RELEASES_URL = 'https://github.com/DJJunova/Distalink/releases/latest';

function lacking(gpu) {
  const parts = [];
  if (gpu.vendor === 'nvidia' && gpu.nvidiaModule && gpu.nvidiaModule !== 'installed') parts.push(['nvidia', gpu.nvidiaModule]);
  if (gpu.upscalersModule && gpu.upscalersModule !== 'installed') parts.push(['upscalers', gpu.upscalersModule]);
  return ['missing', 'incompatible']
    .map((state) => ({ state, list: parts.filter(([, s]) => s === state).map(([part]) => t(`image.parts.${part}`)).join(t('image.parts.separator')) }))
    .filter((x) => x.list);
}

function ImageMain({ focus }) {
  const [settings, system, app] = useApp((s) => [s.settings, s.system, s.app]);
  const measured = useStoreValue(previewStore);
  const chosen = settings['image.upscaler'];
  const resolved = resolveUpscalerId(settings, system);
  const text = chosen === 'auto' ? t(resolved === 'lanczos' ? 'image.auto.fast' : 'image.auto.best', { method: upscalerShort(resolved) }) : t(`image.method.${chosen}.what`);
  // (what enlarges by itself, or before the technology that steadies)
  const vsr = resolved === 'vsr_sdk' || resolved === 'dlss5' || (['dlss', 'fsr', 'xess'].includes(resolved) && settings['image.enlargeBefore'] === 'auto');
  const pending = system.gpu.rtxPending || system.gpu.upscalersPending;
  useEffect(() => {
    if (pending) run('system.probeGraphics');
  }, [pending]);
  return html`<${SettingBlock} name="image.upscaler" focus=${focus} text=${text} info=${dlss5Info({ chosen: chosen === 'dlss5', able: system.gpu.dlss5 === true, app })} end=${measured.failed ? null : measured.ms === null ? t('image.measuring') : t('image.cost', { ms: fmtNumber(measured.ms, 1) })} />
    ${lacking(system.gpu).map(
      (part) => html`<p class="g-text" key=${part.state}>${t(`image.parts.${part.state}.text`, { list: part.list })}
        ${' '}<button type="button" class="link" onClick=${() => run('app.openExternal', { url: RELEASES_URL })}>${t('image.parts.download')}</button></p>`,
    )}
    <${SettingRows} keys=${['image.dlss5Intensity', 'image.dlss5Style', vsr || focus === 'image.vsrQuality' ? 'image.vsrQuality' : null, 'image.dlssPreset', 'image.fsrVersion', 'image.enlargeBefore', 'image.sharpen'].filter(Boolean)} focus=${focus} roomy=${['image.vsrQuality']} />
    <${Looks} focus=${focus} />
    <${PageWays} section="image" pages=${['hdr', 'frame']} />`;
}

// ------------------------------------------------------------------ the motion
function MotionMain({ focus }) {
  const [settings, system, app, profiles] = useApp((s) => [s.settings, s.system, s.app, s.profiles]);
  const usual = defaultProfile(profiles);
  const info = smoothnessExtras({ settings, system, app, fps: Number(usual && usual.values['video.fps']) || 60 });
  const priority = info['image.frameGenPriority'];
  const even = isOn(settings['image.frameGen']) ? 'gen' : settings['display.smoothness'];
  return html`<${SettingRows}
      keys=${sectionOf('motion').main}
      focus=${focus}
      extras=${{ ...info, 'image.frameGenPriority': priority && { ...priority, instead: true }, 'display.smoothness': { text: t(`motion.smoothness.${even}`), instead: true } }}
    />
    <${PageWays} section="motion" pages=${['fine']} />`;
}

// ------------------------------------------------------------------ the parts of a page
/** The ways to the pages of a section where something can be set on this PC. */
export function PageWays({ section, pages, before = [] }) {
  return html`<${Ways} list=${[...before, ...pages.map((id) => ({ href: href('settings', section, id), label: t(`set.${section}.${id}`) }))]} />`;
}

/** A page that is nothing but its settings. */
export function PageRows({ page, focus, section }) {
  return page.parts.map((part) => html`<${SettingRows} key=${part.id || page.id} keys=${part.keys} focus=${focus} title=${part.id ? t(`set.${section}.${page.id}.${part.id}`) : null} />`);
}

function TouchReset() {
  const settings = useApp((s) => s.settings);
  const changed = TOUCHES.filter((key) => settings[key] !== getItem(key).default);
  const reset = () => {
    const before = changed.map((key) => [key, settings[key]]);
    changed.forEach((key) => run('settings.reset', { key }));
    pushToast({ level: 'info', message: t('image.touchReset.done'), action: { label: t('common.undo'), run: () => before.forEach(([key, value]) => setSetting(key, value)) } });
  };
  return html`<button type="button" class="btn btn--sm" disabled=${!changed.length} onClick=${reset}>${t('image.touchReset')}</button>`;
}

const PICTURED = ['image', 'motion'];
const OWN = { controls: Controls, connection: Connection, consoles: Consoles, look: Look, app: Application };
const MAIN = { image: ImageMain, motion: MotionMain };

export function Settings({ route }) {
  const [consoles, updateReady] = useApp((s) => [s.consoles, !!s.app.update && ['available', 'ready'].includes(s.app.update.state)]);
  const selected = useSession((s) => s.selectedConsoleId);
  const focus = route.query.focus || null;
  const cons = shownConsole(consoles, selected);
  const section = sectionOf(route.parts[1]) || SECTIONS[0];
  const deep = route.parts.slice(2);
  const page = section.pages.find((p) => p.id === deep[0]) || null;
  const pictured = PICTURED.includes(section.id);
  const nav = useRef(null);
  const root = useRef(null);

  useEffect(() => {
    showScene(cons ? cons.id : '', pictured ? 'picture' : 'page');
  }, [cons && cons.id, pictured]);
  useFirstFocus(deep.length || focus ? null : 'settings', nav);

  // Back: from a page to its section, from the panel to the list, from the list to the home.
  usePad('back', () => {
    if (deep.length) navigate(href('settings', section.id, ...deep.slice(0, -1).filter((part) => !['profile', 'test'].includes(part))));
    else if (inputMode() !== 'mouse' && nav.current && !nav.current.contains(document.activeElement)) focusFirst(nav.current);
    else navigate(href('home'));
  });

  const Own = OWN[section.id];
  const Main = MAIN[section.id];
  let body;
  if (Own) body = html`<${Own} route=${route} deep=${deep} page=${page} focus=${focus} />`;
  else if (page) {
    body = html`<${Sheet} id=${`${section.id}/${page.id}`} title=${t(`set.${section.id}.${page.id}`)} back=${href('settings', section.id)} end=${page.id === 'touch' ? html`<${TouchReset} />` : null}>
      <${PageRows} section=${section.id} page=${page} focus=${focus} />
    <//>`;
  } else {
    body = html`<${Sheet} id=${section.id} title=${t(`set.${section.id}`)}>
      ${Main ? html`<${Main} focus=${focus} />` : html`<${SettingRows} keys=${section.main} focus=${focus} />`}
    <//>`;
  }
  return html`<main class="set" ref=${root}>
    ${section.id === 'image' ? html`<${Split} />` : null}
    <nav class="set-nav" aria-label=${t('settings.sections')} data-region="sections" ref=${nav}>
      ${SECTIONS.map(
        (s) => html`<a
          key=${s.id}
          href=${href('settings', s.id)}
          aria-current=${s === section ? 'true' : null}
          data-first=${s === section ? 'true' : null}
          onFocus=${() => steered() && s !== section && navigate(href('settings', s.id), { replace: true })}
          onClick=${(e) => {
            if (s !== section || deep.length || inputMode() === 'mouse') return;
            // (with a controller, choosing the section that is there already goes into it)
            e.preventDefault();
            focusFirst(root.current.querySelector('.sheet-body') || undefined);
          }}
        >${t(`set.${s.id}`)}${s.id === 'app' && updateReady ? html`<i class="top-dot" title=${t('nav.updateReady')} />` : null}</a>`,
      )}
    </nav>
    ${body}
    <${Hints} list=${[section.id === 'image' ? ['pad-left', t('set.hint.compare')] : null, ['dpad', t('set.hint.change')], ['pad-right', t('common.back')]]} />
  </main>`;
}
