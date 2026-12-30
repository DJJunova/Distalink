// Settings, "Commandes": the controllers there are, what they do, the keyboard and the mouse.
import { html, useEffect, useState } from '../lib/preact.js';
import { useApp } from '../store.js';
import { isMock } from '../bridge.js';
import { t } from '../lib/i18n.js';
import { fmtPct } from '../lib/format.js';
import { controllerFeatures, connectionLabel, batteryTone, isXbox } from '../lib/domain.js';
import { run } from '../lib/actions.js';
import { href, navigate } from '../lib/router.js';
import { pushToast } from '../lib/toasts.js';
import { sectionOf } from '../lib/settings-map.js';
import { useQuietPad } from '../lib/nav.js';
import { Button, ButtonLink, Meter, Notice } from '../components/ui.js';
import { Icon } from '../components/icon.js';
import { Sheet } from '../components/sheet.js';
import { SettingRows } from '../components/row.js';
import { PadView } from '../components/pad-view.js';
import { PageRows, PageWays } from './settings.js';

function Controller({ pad }) {
  const [rumbling, setRumbling] = useState(false);
  const rumble = async () => {
    setRumbling(true);
    const res = await run('controllers.rumbleTest', { id: pad.id });
    setRumbling(false);
    if (res.ok) pushToast({ level: 'success', message: t('controllers.rumbleSent'), duration: 2500 });
  };
  const features = controllerFeatures(pad);
  return html`<div class="r">
    <span class="r-icon"><${Icon} name="gamepad" size=${24} /></span>
    <div class="r-text">
      <span class="r-name">${pad.name}</span>
      <span class="r-help">${[connectionLabel(pad), ...features].join(' · ')}</span>
      ${pad.batteryPct >= 0
        ? html`<span class="battery"><${Meter} value=${pad.batteryPct} tone=${batteryTone(pad.batteryPct)} label=${t('controllers.battery', { pct: fmtPct(pad.batteryPct) })} /><span class="tnum">${fmtPct(pad.batteryPct)}</span>${pad.charging ? html`<span class="muted">${t('controllers.charging')}</span>` : null}</span>`
        : null}
    </div>
    <div class="r-ctl">
      <${Button} size="sm" icon="vibrate" busy=${rumbling} disabled=${!pad.features.rumble} onClick=${rumble}>${t('controllers.rumble')}<//>
      <${ButtonLink} size="sm" icon="target" href=${href('settings', 'controls', 'test', String(pad.id))}>${t('controllers.test')}<//>
    </div>
  </div>`;
}

/** Everything the controller says, live. Its buttons do nothing else meanwhile. */
function Test({ pad }) {
  useQuietPad();
  // The host only sends "controllers.state" while the test is on.
  useEffect(() => {
    run('controllers.testMode', { enabled: true });
    return () => {
      run('controllers.testMode', { enabled: false }, { silent: true });
    };
  }, []);
  return html`<p class="sheet-note">${t('controllers.test.help')} <strong>${t('controllers.test.leave')}</strong></p>
    ${isMock() ? html`<${Notice}>${t('controllers.test.mock')}<//>` : null}
    <${PadView} padId=${pad.id} />`;
}

export function Controls({ deep, page, focus }) {
  const controllers = useApp((s) => s.controllers);
  const hasXbox = useApp((s) => s.consoles.some(isXbox));
  const section = sectionOf('controls');
  const back = href('settings', 'controls');
  const testing = deep[0] === 'test';
  const tested = testing ? controllers.find((p) => String(p.id) === deep[1]) || controllers[0] : null;
  // (unplugged during its test)
  useEffect(() => {
    if (testing && !controllers.length) navigate(back, { replace: true });
  }, [testing, controllers.length]);
  if (tested) {
    return html`<${Sheet} id=${`test/${tested.id}`} title=${tested.name} back=${back} end=${html`<${Button} icon="stop" onClick=${() => navigate(back)}>${t('controllers.testStop')}<//>`}><${Test} key=${tested.id} pad=${tested} /><//>`;
  }
  if (page) return html`<${Sheet} id=${`controls/${page.id}`} title=${t(`set.controls.${page.id}`)} back=${back}><${PageRows} section="controls" page=${page} focus=${focus} /><//>`;
  return html`<${Sheet} id="controls" title=${t('set.controls')}>
    ${controllers.length
      ? html`<div class="rows">${controllers.map((pad) => html`<${Controller} key=${pad.id} pad=${pad} />`)}</div>`
      : html`<${Notice} icon="gamepad" title=${t('controllers.empty.title')}>${t('controllers.empty.text')} ${t('controllers.tips.bluetooth')}<//>`}
    <${SettingRows} keys=${section.main} focus=${focus} />
    <${PageWays} section="controls" pages=${section.pages.map((p) => p.id)} />
    <p class="sheet-note">${t(hasXbox ? 'controllers.tips.xbox' : 'controllers.tips.usb')}</p>
  <//>`;
}
