// Mock commands: controllers.*, net.diagnose, captures.*, logs.tail
const BTN = {
  cross: 1, circle: 2, square: 4, triangle: 8, left: 16, right: 32, up: 64, down: 128,
  l1: 256, r1: 512, l3: 1024, r3: 2048, options: 4096, share: 8192, touchpad: 16384, ps: 32768,
};
const SEQUENCE = ['cross', 'circle', 'square', 'triangle', 'up', 'right', 'down', 'left', 'l1', 'r1', 'l3', 'r3', 'share', 'options', 'touchpad', 'ps'];
// Standard Gamepad API mapping -> PSR_BUTTON bits
const STANDARD = [BTN.cross, BTN.circle, BTN.square, BTN.triangle, BTN.l1, BTN.r1, 0, 0, BTN.share, BTN.options, BTN.l3, BTN.r3, BTN.up, BTN.down, BTN.left, BTN.right, BTN.ps, BTN.touchpad];

function realGamepad() {
  if (typeof navigator.getGamepads !== 'function') return null;
  let pads;
  try { pads = navigator.getGamepads(); } catch { return null; }
  for (const pad of pads) {
    if (!pad || !pad.connected || pad.mapping !== 'standard') continue;
    let buttons = 0;
    pad.buttons.forEach((b, i) => {
      if (b.pressed && STANDARD[i]) buttons |= STANDARD[i];
    });
    return {
      id: 0,
      buttons,
      l2: Math.round((pad.buttons[6] ? pad.buttons[6].value : 0) * 255),
      r2: Math.round((pad.buttons[7] ? pad.buttons[7].value : 0) * 255),
      lx: pad.axes[0] || 0, ly: pad.axes[1] || 0, rx: pad.axes[2] || 0, ry: pad.axes[3] || 0,
      touches: [],
      gyro: [0, 0, 0],
      accel: [0, 1, 0],
    };
  }
  return null;
}

/** Scripted input so the test view has something to show without a controller. */
function simulated(t, id) {
  const step = Math.floor(t / 700) % (SEQUENCE.length + 2);
  const buttons = step < SEQUENCE.length ? BTN[SEQUENCE[step]] : 0;
  const tri = (period, phase = 0) => {
    const x = ((t + phase) % period) / period;
    return x < 0.5 ? x * 2 : 2 - x * 2;
  };
  const touching = Math.floor(t / 3000) % 2 === 0;
  const a = t / 900;
  return {
    id,
    buttons,
    l2: Math.round(tri(2600) * 255),
    r2: Math.round(tri(3400, 900) * 255),
    lx: Math.cos(a) * 0.92,
    ly: Math.sin(a) * 0.92,
    rx: Math.sin(a * 0.6) * 0.7,
    ry: Math.cos(a * 1.3) * 0.45,
    touches: touching ? [{ x: 0.5 + Math.cos(a * 0.8) * 0.36, y: 0.5 + Math.sin(a * 1.6) * 0.3 }] : [],
    gyro: [Math.sin(a * 0.7) * 1.4, Math.cos(a * 0.5) * 0.9, Math.sin(a * 0.3) * 0.6],
    accel: [Math.sin(a * 0.7) * 0.35, 0.94, Math.cos(a * 0.5) * 0.28],
  };
}

export function registerMiscCommands(core) {
  const c = core.commands;
  let testTimer = 0;
  let diagToken = 0;

  c['controllers.rumbleTest'] = async ({ id }) => {
    const pad = core.state.controllers.find((x) => x.id === id);
    if (!pad) core.fail('not_found', 'Unknown controller');
    if (!pad.features.rumble) core.fail('unsupported', 'This controller has no rumble');
    core.log('debug', 'input', `rumble test on controller ${id}`);
    await core.sleep(600);
  };

  c['controllers.testMode'] = ({ enabled }) => {
    clearInterval(testTimer);
    testTimer = 0;
    if (!enabled) return;
    const t0 = performance.now();
    testTimer = setInterval(() => {
      const first = core.state.controllers[0];
      if (!first) return;
      core.emit('controllers.state', realGamepad() || simulated(performance.now() - t0, first.id));
    }, 33);
  };

  c['net.diagnose'] = ({ consoleId, host }) => {
    const cons = consoleId ? core.findConsole(consoleId) : null;
    if (consoleId && !cons) core.fail('not_found', 'Unknown console');
    const token = ++diagToken;
    const target = cons ? cons.host : host || '';
    core.log('info', 'net', `diagnostic started${target ? ` towards ${target}` : ''}`);
    (async () => {
      const steps = ['diag.step.find', 'diag.step.latency', 'diag.step.latency', 'diag.step.loss', 'diag.step.link'];
      const total = 30;
      for (let i = 0; i <= total; i++) {
        if (token !== diagToken) return;
        const progress = i / total;
        const step = core.tr(steps[Math.min(steps.length - 1, Math.floor(progress * steps.length))]);
        core.emit('net.diag', { phase: 'running', progress, step });
        await core.sleep(150);
      }
      if (token !== diagToken) return;
      const adapters = core.state.system.network;
      const adapter = adapters.find((a) => a.kind === 'ethernet') || adapters[0];
      const speed = adapter.linkMbps >= 1000 ? `${adapter.linkMbps / 1000} ${core.tr('unit.gbps')}` : `${adapter.linkMbps} ${core.tr('unit.mbps')}`;
      const link = adapter.kind === 'wifi' ? core.tr('diag.link.wifi', { band: adapter.band, speed }) : core.tr('diag.link.ethernet', { speed });
      const unreachable = (cons && cons.status === 'offline') || core.flags.noConsole;
      if (unreachable) {
        core.emit('net.diag', {
          phase: 'failed', progress: 1, step: '', // as the host: "failed" when nothing answered
          result: {
            reachable: false, method: 'discovery', latencyMs: null, jitterMs: null, lossPct: 100, link, mtu: 1500, verdict: 'poor',
            advice: [core.tr('diag.advice.unreachable.1'), core.tr('diag.advice.unreachable.2')], samples: [],
          },
        });
        core.log('warning', 'net', 'diagnostic: console unreachable');
        return;
      }
      const wifi = adapter.kind === 'wifi';
      const unstable = core.flags.unstable;
      const base = unstable ? 11 : wifi ? 5.5 : 2;
      const samples = [];
      for (let i = 0; i < 48; i++) {
        let v = base + (Math.random() - 0.5) * (unstable ? 9 : wifi ? 2.2 : 0.6);
        if (unstable && Math.random() < 0.18) v += 18 + Math.random() * 40;
        else if (i === 31) v += wifi ? 9 : 3.4;
        samples.push(Math.max(0.6, Math.round(v * 10) / 10));
      }
      const mean = samples.reduce((a, b) => a + b, 0) / samples.length;
      const jitter = samples.slice(1).reduce((a, v, i) => a + Math.abs(v - samples[i]), 0) / (samples.length - 1);
      const loss = unstable ? 2.3 : 0;
      const verdict = unstable ? (loss > 3 ? 'poor' : 'unstable') : wifi ? 'good' : 'excellent';
      const adviceCount = { excellent: 2, good: 2, unstable: 3, poor: 3 }[verdict];
      const advice = [];
      for (let i = 1; i <= adviceCount; i++) advice.push(core.tr(`diag.advice.${verdict}.${i}`));
      core.emit('net.diag', {
        phase: 'done', progress: 1, step: '',
        result: {
          reachable: true,
          method: 'ping',
          latencyMs: Math.round(mean * 10) / 10,
          jitterMs: Math.round(jitter * 10) / 10,
          lossPct: loss,
          link,
          mtu: 1500,
          verdict,
          advice,
          samples,
        },
      });
      core.log('info', 'net', `diagnostic done: ${verdict}, ${mean.toFixed(1)} ms`);
    })();
  };

  c['captures.list'] = async () => {
    await core.sleep(220);
    return core.captures;
  };

  c['captures.small'] = ({ file }) => {
    const item = core.captures.find((x) => x.file === file);
    if (!item) core.fail('not_found', 'This file no longer exists');
    return { url: item.thumbnail };
  };

  c['captures.reveal'] = ({ file }) => {
    if (!core.captures.some((x) => x.file === file)) core.fail('not_found', 'This file no longer exists');
    core.log('info', 'shell', `reveal: ${file}`);
    core.toast('info', core.tr('toast.preview.reveal'));
  };

  c['captures.delete'] = ({ file }) => {
    const index = core.captures.findIndex((x) => x.file === file);
    if (index === -1) core.fail('not_found', 'This file no longer exists');
    core.captures.splice(index, 1);
    core.log('info', 'capture', `deleted: ${file}`);
  };

  c['logs.tail'] = ({ lines }) => {
    const n = Math.max(1, Math.min(2000, Number(lines) || 200));
    return core.logs.slice(-n);
  };
}
