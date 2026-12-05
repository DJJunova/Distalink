// "Image et 4K", the section of the settings about the picture, in a richer view than the
// others: what the PC does with the picture, the upscaling methods as cards (from the options
// of `image.upscaler`), then the other settings of the section with the generated controls.
// It is the only place of these settings; `#/image`, its former address, leads here.
import { html, cx, useEffect, useRef } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t, pick } from '../lib/i18n.js';
import { getSections, getItem, optionBlock, capabilityPending } from '../lib/schema.js';
import { setSetting, resetSetting, run } from '../lib/actions.js';
import { href, navigate } from '../lib/router.js';
import { pictureInfo, resolveUpscalerId, upscalerShort, defaultProfile } from '../lib/domain.js';
import { useAdvanced, viewGroups, viewOptions } from '../lib/settings-view.js';
import { frameGenInfo, cadenceInfo } from '../lib/framegen.js';
import { fmtNumber } from '../lib/format.js';
import { Button, Chip, Badge, Notice, Stat } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { SettingsGroup, HiddenSettings } from '../components/setting-item.js';

// DLSS, RTX Video Super Resolution driven directly and RTX Video HDR come from the
// optional NVIDIA module, distributed on its own next to each release.
const NVIDIA_MODULE_URL = 'https://github.com/DJJunova/Distalink/releases/latest';

const CAPS = [
  ['vsrDriver', 'cap.gpu.vsrDriver'],
  ['vsrSdk', 'cap.gpu.vsrSdk'],
  ['rtxHdr', 'cap.gpu.rtxHdr'],
  ['dlss', 'cap.gpu.dlss'],
  ['hevc', 'cap.gpu.hevc'],
  ['hevc10', 'cap.gpu.hevc10'],
];

function MethodCard({ option, selected, resolved, system, onUse }) {
  const block = optionBlock(option, system);
  const id = option.value;
  const isAuto = id === 'auto';
  // (`resolved` stays "auto" only while the probe decides it: the pacing can settle it before)
  const checking = (isAuto && resolved === 'auto') || (block === 'needs' && capabilityPending(system, option.needs));
  const active = !isAuto && resolved === id;
  return html`<article class=${cx('method', selected && 'method--selected')} aria-label=${pick(option.label)}>
    <header class="method-head">
      <h3 class="method-name">${pick(option.label)}</h3>
      <div class="row row--tight row--wrap">
        ${selected ? html`<${Chip} tone="accent" small>${t('image.selected')}<//>` : null}
        ${active && !selected ? html`<${Chip} tone="ok" small>${t('image.usedByAuto')}<//>` : null}
        ${block === 'soon' ? html`<${Badge}>${t('common.soon')}<//>` : null}
        ${option.experimental ? html`<${Badge} tone="warn">${t('common.experimental')}<//>` : null}
      </div>
    </header>
    <p class="pretty">${t(`image.method.${id}.what`)}</p>
    <p class="muted pretty"><strong>${t('image.when')}</strong> ${t(`image.method.${id}.when`)}</p>
    <div class="method-foot">
      <span class=${cx('method-avail', !checking && block !== null && 'method-avail--no')}>
        <${Icon} name=${checking || block === 'soon' ? 'clock' : block === 'needs' ? 'close' : 'check'} size=${16} />
        ${checking ? t('settings.graphicsDetecting') : isAuto
          ? t('image.autoResolves', { method: upscalerShort(resolved) })
          : block === 'needs'
            ? t('image.unavailable', { cap: t(`cap.${option.needs}`) })
            : block === 'soon'
              ? t('image.soon')
              : t('image.available')}
      </span>
      ${selected ? null : html`<${Button} variant="solid" disabled=${block !== null} onClick=${onUse}>${t('image.use')}<//>`}
    </div>
  </article>`;
}

export function ImageSettings({ focusKey = null }) {
  const [settings, system, stream, profiles] = useApp((s) => [s.settings, s.system, s.stream, s.profiles]);
  const advanced = useAdvanced();
  const methodsRef = useRef(null);
  useEffect(() => {
    if (system.gpu.rtxPending) run('system.probeGraphics');
  }, [system.gpu.rtxPending]);
  // A link to the method itself (the search, the command palette) shows the cards.
  useEffect(() => {
    if (focusKey !== 'image.upscaler') return undefined;
    const frame = requestAnimationFrame(() => methodsRef.current && methodsRef.current.scrollIntoView({ block: 'start' }));
    return () => cancelAnimationFrame(frame);
  }, [focusKey]);
  const section = getSections().find((s) => s.id === 'image');
  const upscaler = getItem('image.upscaler');
  if (!section || !upscaler) return null;
  const info = pictureInfo({ settings, system, stream });
  // What "Automatique" stands for on this PC, whatever method is selected right now.
  const resolved = resolveUpscalerId({ ...settings, 'image.upscaler': 'auto' }, system);
  const gpu = system.gpu;
  const display = system.display;
  const getValue = (key) => settings[key];
  const onChange = (key, value) => setSetting(key, value);
  const onReset = (key) => resetSetting(key);
  // The method has its cards; what remains of its group (sharpness, quality of each method)
  // follows them under a name of its own, then the other groups, in the view of the settings.
  const methods = viewOptions(upscaler, settings['image.upscaler'], advanced, system);
  const others = section.groups.map((g) => (g.id === 'upscale'
    ? { ...g, label: { fr: t('image.methodSettings'), en: t('image.methodSettings') }, items: g.items.filter((it) => it.key !== 'image.upscaler') }
    : g));
  const view = viewGroups(others, { advanced, reveal: focusKey, getValue, system });
  const usual = defaultProfile(profiles);
  const genFor = { value: settings['image.frameGen'], refreshHz: display.refreshHz, fps: Number(usual && usual.values['video.fps']) || 60 };
  const extras = {
    'image.frameGen': frameGenInfo(genFor),
    'image.frameGenCadence': cadenceInfo(genFor),
  };

  return html`<div class="set-section-head">
      <h2 class="display set-section-title">${pick(section.label)}</h2>
      ${section.description ? html`<p class="muted pretty">${pick(section.description)}</p>` : null}
    </div>

    <section class="tile tile--accent image-hero" aria-label=${t('image.summary')}>
      <div class="image-hero-main">
        <div class="image-big num">${info.outName}</div>
        <div>
          <p class="strong" style="font-size:1.7rem">${info.method}${info.isAuto ? ` · ${t('image.autoShort')}` : ''}</p>
          <p class="image-hero-sub">${t('image.outputLine', { w: fmtNumber(display.width), h: fmtNumber(display.height), hz: fmtNumber(display.refreshHz) })}${display.hdr ? ` · HDR` : ''}${display.bits >= 10 ? ` · ${t('image.bits', { n: display.bits })}` : ''}</p>
        </div>
      </div>
      <div class="stats stats--2 image-hero-stats">
        <${Stat} label=${t('image.gpu')} value=${gpu.name} />
        <${Stat} label=${t('image.display')} value=${`${display.width} × ${display.height}`} sub=${t('image.displaySub', { hz: display.refreshHz, scale: Math.round(display.scale * 100) })} />
      </div>
      ${advanced ? html`<ul class="row row--wrap row--tight" aria-label=${t('image.capabilities')}>
        ${CAPS.filter(([key]) => !capabilityPending(system, `gpu.${key}`)).map(
          ([key, label]) => html`<li key=${key} class=${cx('cap', !gpu[key] && 'cap--no')}>
            <${Icon} name=${gpu[key] ? 'check' : 'close'} size=${14} />
            ${t(label)}
            <span class="sr-only">${gpu[key] ? t('image.capYes') : t('image.capNo')}</span>
          </li>`,
        )}
      </ul>` : null}
    </section>

    ${info.inactive
      ? html`<${Notice} tone="warn" title=${t('image.inactive.title', { method: info.method })}>${t('image.inactive.text')}<//>`
      : null}

    ${gpu.vendor === 'nvidia' && gpu.nvidiaModule && gpu.nvidiaModule !== 'installed'
      ? html`<${Notice} icon="info" title=${t(`image.nvidiaModule.${gpu.nvidiaModule}.title`)}>
          ${t(`image.nvidiaModule.${gpu.nvidiaModule}.text`)}
          <div class="row row--wrap row--tight" style="margin-top:0.8rem">
            <${Button} iconEnd="external" onClick=${() => run('app.openExternal', { url: NVIDIA_MODULE_URL })}>${t('image.nvidiaModule.download')}<//>
          </div>
        <//>`
      : null}

    <section ref=${methodsRef} aria-label=${pick(upscaler.label)} class=${cx('stack', focusKey === 'image.upscaler' && 'set-row--highlight')}>
      <div class="set-section-head">
        <h3 class="display set-section-title">${t('image.methodsTitle')}</h3>
        <p class="muted pretty">${upscaler.help ? pick(upscaler.help) : ''}</p>
      </div>
      <div class="methods">
        ${methods.map(
          (o) => html`<${MethodCard}
            key=${o.value}
            option=${o}
            selected=${settings['image.upscaler'] === o.value}
            resolved=${resolved}
            system=${system}
            onUse=${() => setSetting('image.upscaler', o.value)}
          />`,
        )}
      </div>
    </section>

    ${advanced ? html`<details class="tile">
      <summary class="strong">${t('image.honest.title')}</summary>
      <div class="honest">
        <${Notice} icon="info" title=${t('image.honest.source.title')}>${t('image.honest.source.text')}<//>
        <${Notice} icon="sparkles" title=${t('image.honest.vsr.title')}>${t('image.honest.vsr.text')}<//>
        <${Notice} icon="alert" title=${t('image.honest.dlss.title')}>${t('image.honest.dlss.text')}<//>
        <${Notice} icon="hdr" title=${t('image.honest.hdr.title')}>${display.hdr ? t('image.honest.hdr.on') : t('image.honest.hdr.off')}<//>
      </div>
    </details>` : null}

    ${view.groups.map(
      (g) => html`<${SettingsGroup}
        key=${g.id}
        group=${g}
        values=${settings}
        onChange=${onChange}
        onReset=${onReset}
        system=${system}
        getValue=${getValue}
        focusKey=${focusKey}
        showAdvanced=${advanced}
        extras=${extras}
      />`,
    )}
    <${HiddenSettings} count=${view.hidden} />`;
}

/** The former address of this section ("#/image"): the section in the settings. */
export function ImageScreen({ route }) {
  useEffect(() => {
    navigate(href('settings', 'image', route.query.focus ? { focus: route.query.focus } : undefined), { replace: true });
  }, []);
  return null;
}
