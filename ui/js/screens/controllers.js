// Controllers: what is connected, battery and features, and a live test view.
import { html, useState, useEffect } from '../lib/preact.js';
import { useApp } from '../store.js';
import { isMock } from '../bridge.js';
import { t, tn } from '../lib/i18n.js';
import { fmtPct } from '../lib/format.js';
import { controllerFeatures, connectionLabel, batteryTone, isXbox } from '../lib/domain.js';
import { run } from '../lib/actions.js';
import { href, navigate } from '../lib/router.js';
import { pushToast } from '../lib/toasts.js';
import { PageHeader, Button, ButtonLink, Chip, Meter, EmptyState, Notice, Badge } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { PadView } from '../components/pad-view.js';

function ControllerCard({ pad, testing, onTest }) {
  const [rumbling, setRumbling] = useState(false);
  const features = controllerFeatures(pad);
  const tone = batteryTone(pad.batteryPct);
  const rumble = async () => {
    setRumbling(true);
    const res = await run('controllers.rumbleTest', { id: pad.id });
    setRumbling(false);
    if (res.ok) pushToast({ level: 'success', message: t('controllers.rumbleSent'), duration: 2500 });
  };
  return html`<article class="tile pad-card" aria-label=${pad.name}>
    <div class="row row--top">
      <span class="pad-card-icon"><${Icon} name="gamepad" size=${24} /></span>
      <div class="grow">
        <h2 class="pad-card-name display">${pad.name}</h2>
        <p class="muted">${t(`controllers.kind.${pad.kind}`)} · ${connectionLabel(pad)}</p>
      </div>
      <${Chip} tone="ok" small>${t('controllers.connected')}<//>
    </div>
    ${pad.batteryPct >= 0
      ? html`<div class="battery-row">
          <${Icon} name=${pad.connection === 'usb' ? 'usb' : pad.connection === 'bluetooth' ? 'bluetooth' : 'battery'} size=${18} />
          <${Meter} value=${pad.batteryPct} tone=${tone} label=${t('controllers.battery', { pct: fmtPct(pad.batteryPct) })} />
          <span class="strong">${fmtPct(pad.batteryPct)}</span>
          ${pad.charging ? html`<${Badge}><${Icon} name="bolt" size=${12} />${t('controllers.charging')}<//>` : null}
        </div>`
      : html`<p class="muted small">${t('controllers.batteryUnknown')}</p>`}
    <ul class="row row--wrap row--tight" aria-label=${t('controllers.features')}>
      ${features.length
        ? features.map((f) => html`<li key=${f} class="cap"><${Icon} name="check" size=${14} />${f}</li>`)
        : html`<li class="muted small">${t('controllers.noFeatures')}</li>`}
    </ul>
    <div class="tile-grow" />
    <div class="row row--wrap">
      <${Button} variant=${testing ? 'solid' : 'primary'} icon=${testing ? 'stop' : 'target'} aria-pressed=${testing ? 'true' : 'false'} onClick=${onTest}>
        ${testing ? t('controllers.testStop') : t('controllers.test')}
      <//>
      <${Button} icon="vibrate" busy=${rumbling} disabled=${!pad.features.rumble} onClick=${rumble}>${t('controllers.rumble')}<//>
    </div>
  </article>`;
}

function TestPanel({ pad, onStop }) {
  // The host only sends "controllers.state" while test mode is enabled.
  useEffect(() => {
    run('controllers.testMode', { enabled: true });
    return () => {
      run('controllers.testMode', { enabled: false }, { silent: true });
    };
  }, []);
  return html`<section class="tile" aria-label=${t('controllers.test.title', { name: pad.name })}>
    <div class="tile-head">
      <h2 class="label">${t('controllers.test.title', { name: pad.name })}</h2>
      <${Button} icon="stop" onClick=${onStop}>${t('controllers.testStop')}<//>
    </div>
    <p class="muted pretty">${t('controllers.test.help')}</p>
    ${isMock() ? html`<${Notice} icon="info">${t('controllers.test.mock')}<//>` : null}
    <${PadView} padId=${pad.id} />
  </section>`;
}

export function Controllers({ route }) {
  const controllers = useApp((s) => s.controllers);
  const hasXbox = useApp((s) => s.consoles.some(isXbox));
  const [testId, setTestId] = useState(route.query.test === '1' && controllers[0] ? controllers[0].id : null);
  const testPad = controllers.find((p) => p.id === testId) || null;
  // "Test the controller" asked while this page is already shown (command palette), or
  // before the controller was seen: the test opens as soon as it can.
  const wanted = route.query.test === '1';
  useEffect(() => {
    if (wanted && controllers[0]) setTestId((id) => (id === null ? controllers[0].id : id));
  }, [wanted, controllers.length]);
  const toggleTest = (id) => {
    const closing = testId === id;
    setTestId(closing ? null : id);
    // (so that asking again opens it again)
    if (closing && wanted) navigate(href('controllers'), { replace: true });
  };

  return html`<div class="page page--narrow">
    <${PageHeader} title=${t('nav.controllers')} subtitle=${controllers.length ? tn('controllers.count', controllers.length) : t('controllers.count.none')}>
      <${ButtonLink} href=${href('settings', 'input')} icon="settings">${t('controllers.settingsLink')}<//>
    <//>

    ${controllers.length
      ? html`<div class="cards cards--wide">
          ${controllers.map(
            (pad) => html`<${ControllerCard} key=${pad.id} pad=${pad} testing=${testId === pad.id} onTest=${() => toggleTest(pad.id)} />`,
          )}
        </div>`
      : html`<div class="tile">
          <${EmptyState} icon="gamepad" title=${t('controllers.empty.title')} text=${t('controllers.empty.text')} />
        </div>`}

    ${testPad ? html`<${TestPanel} key=${testPad.id} pad=${testPad} onStop=${() => toggleTest(testPad.id)} />` : null}

    <${Notice} icon="info" title=${t('controllers.tips.title')}>
      <ul class="bullets" style="padding-left:1.8rem">
        <li>${t('controllers.tips.usb')}</li>
        <li>${t('controllers.tips.bluetooth')}</li>
        <li>${t('controllers.tips.keyboard')}</li>
        ${hasXbox ? html`<li>${t('controllers.tips.xbox')}</li>` : null}
      </ul>
    <//>
  </div>`;
}
