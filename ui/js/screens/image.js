// "Image et 4K", the section of the settings about the picture, in a richer view than the
// others: what the PC does with the picture, then the settings of the section with the
// generated controls. Every technology is a choice in a selector (`image.upscaler` first:
// what it is and what "Automatic" stands for on this PC is said under it), never a card.
// It is the only place of these settings; `#/image`, its former address, leads here.
import { html, cx, useEffect } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t, pick } from '../lib/i18n.js';
import { getSections, getItem, capabilityPending } from '../lib/schema.js';
import { resetSetting, run } from '../lib/actions.js';
import { href, navigate } from '../lib/router.js';
import { pictureInfo, resolveUpscalerId, upscalerShort, defaultProfile } from '../lib/domain.js';
import { useAdvanced, viewGroups } from '../lib/settings-view.js';
import { changeSetting, smoothnessExtras } from '../lib/smoothness.js';
import { QUICK_PRESETS, currentPreset, applyPreset } from '../lib/quick-presets.js';
import { fmtNumber } from '../lib/format.js';
import { Button, Notice, Stat } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Segmented } from '../components/form.js';
import { SettingsGroup, HiddenSettings } from '../components/setting-item.js';

// The technologies of NVIDIA (DLSS, RTX Video Super Resolution driven directly, RTX Video
// HDR), AMD (FSR) and Intel (XeSS) are components of the published installer, each in its
// own folder next to the program. A copy without them (built from the sources without
// their kits, or installed with them unticked) says so, with where to find the installer.
const RELEASES_URL = 'https://github.com/DJJunova/Distalink/releases/latest';

// [capability, its label, where the card says what it really is ("FSR 4.1.2")]
const CAPS = [
  ['vsrDriver', 'cap.gpu.vsrDriver'],
  ['vsrSdk', 'cap.gpu.vsrSdk'],
  ['rtxHdr', 'cap.gpu.rtxHdr'],
  ['dlss', 'cap.gpu.dlss'],
  ['fsr', 'cap.gpu.fsr', 'fsrName'],
  ['xess', 'cap.gpu.xess', 'xessName'],
  ['reflex', 'cap.gpu.reflex'],
  ['hevc', 'cap.gpu.hevc'],
  ['hevc10', 'cap.gpu.hevc10'],
];

/** One press for a whole set of settings: what each is for is said under it. */
function QuickPresets({ settings, system }) {
  const current = currentPreset(settings, system);
  const id = 'quick-presets';
  return html`<section class="tile set-group" aria-label=${t('quick.title')}>
    <h3 class="label set-group-title">${t('quick.title')}</h3>
    <div class="set-list">
      <div class="set-row set-row--stacked">
        <div class="set-text">
          <span class="set-label" id=${id}>${t('quick.label')}</span>
          <span class="set-help pretty">${t('quick.help')}</span>
          <span class="set-info" role="status">${t(current ? `quick.${current}.what` : 'quick.custom')}</span>
        </div>
        <div class="set-ctl">
          <${Segmented}
            value=${current}
            options=${QUICK_PRESETS.map((p) => ({ value: p.id, label: t(`quick.${p.id}`) }))}
            onChange=${(value) => applyPreset(value, settings, system)}
            labelledBy=${id}
          />
        </div>
      </div>
    </div>
  </section>`;
}

export function ImageSettings({ focusKey = null }) {
  const [settings, system, stream, profiles, app] = useApp((s) => [s.settings, s.system, s.stream, s.profiles, s.app]);
  const advanced = useAdvanced();
  useEffect(() => {
    if (system.gpu.rtxPending || system.gpu.upscalersPending) run('system.probeGraphics');
  }, [system.gpu.rtxPending, system.gpu.upscalersPending]);
  const section = getSections().find((s) => s.id === 'image');
  const upscaler = getItem('image.upscaler');
  if (!section || !upscaler) return null;
  const info = pictureInfo({ settings, system, stream });
  // What "Automatique" stands for on this PC, whatever method is selected right now.
  const resolved = resolveUpscalerId({ ...settings, 'image.upscaler': 'auto' }, system);
  const gpu = system.gpu;
  const display = system.display;
  // What this copy lacks: NVIDIA's part only matters on an NVIDIA card.
  const lacking = [];
  if (gpu.vendor === 'nvidia' && gpu.nvidiaModule && gpu.nvidiaModule !== 'installed') lacking.push(['nvidia', gpu.nvidiaModule]);
  if (gpu.upscalersModule && gpu.upscalersModule !== 'installed') lacking.push(['upscalers', gpu.upscalersModule]);
  // (one notice for what is not there, one for what was made for another version)
  const lackingNotices = ['missing', 'incompatible']
    .map((state) => ({ state, list: lacking.filter(([, s]) => s === state).map(([part]) => t(`image.parts.${part}`)).join(t('image.parts.separator')) }))
    .filter((notice) => notice.list);
  const getValue = (key) => settings[key];
  const onChange = (key, value) => changeSetting(key, value);
  const onReset = (key) => resetSetting(key);
  const view = viewGroups(section.groups, { advanced, reveal: focusKey, getValue, system });
  const usual = defaultProfile(profiles);
  // Under the selector: what the chosen technology is, and what "Automatic" stands for here
  // (`resolved` stays "auto" only while the graphics card is being looked at).
  const chosen = settings['image.upscaler'];
  const what = t(`image.method.${chosen}.what`);
  const extras = {
    'image.upscaler': {
      text: chosen === 'auto' && resolved !== 'auto' ? `${what} ${t('image.autoResolves', { method: upscalerShort(resolved) })}` : what,
    },
    ...smoothnessExtras({ settings, system, app, fps: Number(usual && usual.values['video.fps']) || 60 }),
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
          ([key, label, name]) => html`<li key=${key} class=${cx('cap', !gpu[key] && 'cap--no')}>
            <${Icon} name=${gpu[key] ? 'check' : 'close'} size=${14} />
            ${(name && gpu[key] && gpu[name]) || t(label)}
            <span class="sr-only">${gpu[key] ? t('image.capYes') : t('image.capNo')}</span>
          </li>`,
        )}
      </ul>` : null}
    </section>

    ${info.inactive
      ? html`<${Notice} tone="warn" title=${t('image.inactive.title', { method: info.method })}>${t('image.inactive.text')}<//>`
      : null}

    ${lackingNotices.map(
      (notice) => html`<${Notice} key=${notice.state} icon="info" title=${t(`image.parts.${notice.state}.title`)}>
          ${t(`image.parts.${notice.state}.text`, { list: notice.list })}
          <div class="row row--wrap row--tight" style="margin-top:0.8rem">
            <${Button} iconEnd="external" onClick=${() => run('app.openExternal', { url: RELEASES_URL })}>${t('image.parts.download')}<//>
          </div>
        <//>`,
    )}

    ${advanced ? html`<details class="tile">
      <summary class="strong">${t('image.honest.title')}</summary>
      <div class="honest">
        <${Notice} icon="info" title=${t('image.honest.source.title')}>${t('image.honest.source.text')}<//>
        <${Notice} icon="sparkles" title=${t('image.honest.vsr.title')}>${t('image.honest.vsr.text')}<//>
        <${Notice} icon="alert" title=${t('image.honest.dlss.title')}>${t('image.honest.dlss.text')}<//>
        <${Notice} icon="hdr" title=${t('image.honest.hdr.title')}>${display.hdr ? t('image.honest.hdr.on') : t('image.honest.hdr.off')}<//>
      </div>
    </details>` : null}

    <${QuickPresets} settings=${settings} system=${system} />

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
