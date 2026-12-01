// Development panel, only with the mock backend (Ctrl+Shift+D or the "Aperçu" badge).
// Forces the states that are hard to reach by hand: errors, PIN request, unstable link...
import { html, useEffect, useRef, useForceUpdate } from '../lib/preact.js';
import { getMockDev } from '../bridge.js';
import { useSession, setSession, useApp } from '../store.js';
import { Button, IconButton } from './ui.js';
import { Switch, Segmented } from './form.js';
import { t } from '../lib/i18n.js';

export function DevPanel() {
  const dev = getMockDev();
  const open = useSession((s) => s.devOpen);
  const phase = useApp((s) => (s.stream ? s.stream.phase : 'idle'));
  const mockBright = useSession((s) => s.mockBright === true);
  const ref = useRef(null);
  const force = useForceUpdate();

  useEffect(() => (dev ? dev.subscribe(force) : undefined), []);
  useEffect(() => {
    const el = ref.current;
    if (!el) return;
    const shown = el.matches(':popover-open');
    if (open && !shown) el.showPopover();
    else if (!open && shown) el.hidePopover();
  }, [open]);

  if (!dev) return null;
  const s = dev.snapshot();
  const streaming = phase === 'streaming';
  const row = (label, checked, onChange) => html`<label class="dev-row"><span>${label}</span><${Switch} checked=${checked} onChange=${onChange} /></label>`;

  return html`<aside ref=${ref} class="dev" popover="manual" aria-label=${t('dev.title')}>
    <header class="dev-head">
      <h2>${t('dev.title')}</h2>
      <${IconButton} icon="close" label=${t('common.close')} onClick=${() => setSession({ devOpen: false })} />
    </header>
    ${open
      ? html`<div class="dev-body">
          <p class="muted">${t('dev.intro')}</p>

          <section class="dev-group">
            <h3>${t('dev.group.stream')}</h3>
            ${row(t('dev.failNext'), s.failNextStart, (v) => dev.setFlag('failNextStart', v))}
            ${row(t('dev.pinNext'), s.pinNextStart, (v) => dev.setFlag('pinNextStart', v))}
            ${row(t('dev.unstable'), s.unstable, (v) => dev.setFlag('unstable', v))}
            ${row(t('dev.game30'), s.game30, (v) => dev.setFlag('game30', v))}
            ${row(t('dev.reconnectFails'), s.reconnectFails, (v) => dev.setFlag('reconnectFails', v))}
            ${row(t('dev.vsrInactive'), s.vsrInactive, (v) => dev.setVsrInactive(v))}
            ${row(t('dev.brightScene'), mockBright, (v) => setSession({ mockBright: v }))}
            <div class="dev-grid">
              <${Button} disabled=${phase === 'idle'} onClick=${() => dev.streamFail()}>${t('dev.failNow')}<//>
              <${Button} disabled=${!streaming} onClick=${() => dev.streamDrop()}>${t('dev.drop')}<//>
              <${Button} disabled=${!streaming} onClick=${() => dev.openKeyboard()}>${t('dev.keyboard')}<//>
              <${Button} disabled=${!streaming} onClick=${() => dev.rumble()}>${t('dev.rumble')}<//>
              <${Button} disabled=${!streaming} onClick=${() => dev.hotkey('quickMenu')}>${t('dev.hotkeyMenu')}<//>
              <${Button} disabled=${!streaming} onClick=${() => dev.hotkey('hud')}>${t('dev.hotkeyHud')}<//>
              <${Button} disabled=${!streaming} onClick=${() => dev.hotkey('escape')}>${t('dev.hotkeyEsc')}<//>
            </div>
          </section>

          <section class="dev-group">
            <h3>${t('dev.group.consoles')}</h3>
            ${row(t('dev.noConsole'), s.noConsole, (v) => {
              dev.setFlag('noConsole', v);
              dev.rescan();
            })}
            ${row(t('dev.psnFails'), s.psnLoginFails, (v) => dev.setFlag('psnLoginFails', v))}
            <div class="dev-row">
              <span>PSN</span>
              <${Segmented}
                label="PSN"
                value=${s.psn}
                onChange=${(v) => dev.setPsn(v)}
                options=${[
                  { value: 'in', label: t('dev.psn.in') },
                  { value: 'id', label: t('dev.psn.id') },
                  { value: 'out', label: t('dev.psn.out') },
                ]}
              />
            </div>
            <div class="dev-row">
              <span>${t('dev.controllers')}</span>
              <${Segmented}
                label=${t('dev.controllers')}
                value=${s.controllers}
                onChange=${(v) => dev.setControllers(v)}
                options=${[{ value: 0, label: '0' }, { value: 1, label: '1' }, { value: 2, label: '2' }]}
              />
            </div>
          </section>

          <section class="dev-group">
            <h3>${t('dev.group.machine')}</h3>
            <div class="dev-grid">
              ${dev.gpuPresets.map(
                (name) => html`<${Button} key=${name} aria-pressed=${s.gpu === name ? 'true' : 'false'} onClick=${() => dev.setGpu(name)}>${t(`dev.gpu.${name}`)}<//>`,
              )}
            </div>
            <div class="dev-grid">
              <${Button} onClick=${() => dev.setNetwork('both')}>${t('dev.net.both')}<//>
              <${Button} onClick=${() => dev.setNetwork('wifi')}>${t('dev.net.wifi')}<//>
            </div>
            <div class="dev-row">
              <span>${t('dev.display')}</span>
              <${Segmented}
                label=${t('dev.display')}
                value=${s.displayHz}
                onChange=${(v) => dev.setDisplayHz(v)}
                options=${[60, 120, 144, 240, 360].map((hz) => ({ value: hz, label: `${hz}` }))}
              />
            </div>
          </section>

          <section class="dev-group">
            <h3>${t('dev.group.host')}</h3>
            ${row(t('dev.soon'), s.notImplemented === '*', (v) => dev.setFlag('notImplemented', v ? '*' : null))}
            ${row(t('dev.fast'), s.speed > 1, (v) => dev.setSpeed(v ? 6 : 1))}
            <div class="dev-grid">
              <${Button} onClick=${() => dev.toast('info')}>${t('dev.toast.info')}<//>
              <${Button} onClick=${() => dev.toast('success')}>${t('dev.toast.success')}<//>
              <${Button} onClick=${() => dev.toast('warning')}>${t('dev.toast.warning')}<//>
              <${Button} onClick=${() => dev.toast('action')}>${t('dev.toast.action')}<//>
            </div>
          </section>

          <section class="dev-group">
            <h3>${t('dev.group.data')}</h3>
            <div class="dev-grid">
              <${Button} onClick=${() => dev.firstRun()}>${t('dev.firstRun')}<//>
              <${Button} variant="danger" onClick=${() => dev.resetData()}>${t('dev.reset')}<//>
            </div>
            <p class="dev-state">phase=${s.phase} · overlay=${s.overlayInteractive ? 'interactive' : 'pass-through'}</p>
          </section>
        </div>`
      : null}
  </aside>`;
}
