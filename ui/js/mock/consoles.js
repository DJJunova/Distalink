// Mock commands: consoles.* (discovery, wake, pairing).
import { DISCOVERY_STATUS, newcomerConsole, CARDS, cardOffer } from './seed.js';

function hexId(host) {
  let h = 0;
  for (let i = 0; i < host.length; i++) h = (h * 31 + host.charCodeAt(i)) >>> 0;
  return `02${h.toString(16).toUpperCase().padStart(8, '0')}AA`.slice(0, 12);
}

export function registerConsoleCommands(core) {
  const c = core.commands;
  let registToken = 0;
  let registRunning = false;

  const replaceConsole = (id, patch) => {
    core.state.consoles = core.state.consoles.map((cons) => (cons.id === id ? { ...cons, ...patch } : cons));
  };

  /** One discovery pass: known consoles get a status, newcomers show up one by one. */
  async function discover({ announce }) {
    core.log('info', 'discovery', 'searching the local network');
    await core.sleep(650);
    const now = Date.now();
    if (core.flags.noConsole) {
      core.state.consoles = core.state.consoles
        .filter((cons) => cons.registered || cons.manual)
        .map((cons) => ({ ...cons, status: 'offline', runningApp: null }));
      core.emitState('consoles');
      core.log('warning', 'discovery', 'no console answered');
      await core.sleep(900);
      return;
    }
    const streamingId = core.state.stream.phase !== 'idle' ? core.state.stream.consoleId : null;
    core.state.consoles = core.state.consoles.map((cons) => {
      if (cons.id === streamingId) return cons;
      if (cons.platform === 'capture') return { ...cons, status: 'ready', lastSeen: now };
      let status = DISCOVERY_STATUS[cons.id];
      if (!status) status = cons.status === 'unknown' || cons.status === 'offline' ? 'ready' : cons.status;
      if (cons.status === 'ready' || cons.status === 'standby') status = cons.status;
      return { ...cons, status, lastSeen: status === 'offline' ? cons.lastSeen : now };
    });
    core.emitState('consoles');
    for (const cons of core.state.consoles) core.log(cons.status === 'offline' ? 'warning' : 'info', 'discovery', `${cons.name} (${cons.host}): ${cons.status}`);

    await core.sleep(1100);
    const candidates = [];
    if (core.state.app.firstRun && !core.state.consoles.length) {
      candidates.push({ ...newcomerConsole(), id: 'BC60A7D21F04', name: 'PS5-204', model: 'PlayStation 5', host: '192.168.1.20', status: 'ready' });
    }
    candidates.push(newcomerConsole());
    for (const cand of candidates) {
      if (core.state.consoles.some((x) => x.id === cand.id)) continue;
      core.state.consoles = [...core.state.consoles, { ...cand, lastSeen: Date.now() }];
      core.emitState('consoles');
      core.log('info', 'discovery', `new console: ${cand.name} (${cand.host})`);
      if (announce) core.toast('info', core.tr('toast.consoleFound', { name: cand.name }));
      await core.sleep(500);
    }
  }

  core.discover = discover;

  c['consoles.scan'] = async () => {
    await discover({ announce: false });
  };

  c['consoles.addManual'] = async ({ host }) => {
    const value = typeof host === 'string' ? host.trim() : '';
    const ipv4 = /^(25[0-5]|2[0-4]\d|1?\d?\d)(\.(25[0-5]|2[0-4]\d|1?\d?\d)){3}$/;
    const name = /^(?=.{1,253}$)[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?(\.[a-z0-9]([a-z0-9-]{0,61}[a-z0-9])?)*$/i;
    if (!ipv4.test(value) && !name.test(value)) core.fail('invalid_host', 'Not a valid address');
    if (core.state.consoles.some((cons) => cons.host === value)) core.fail('already_exists', 'A console with this address already exists');
    core.log('info', 'discovery', `probing ${value}`);
    await core.sleep(1300);
    // Addresses ending in .250-.255 (or containing "offline") never answer: lets the failure path be tested.
    if (/\.25[0-5]$/.test(value) || /offline/i.test(value) || core.flags.noConsole) {
      core.log('warning', 'discovery', `${value} did not answer`);
      core.fail('unreachable', 'No console answered at this address');
    }
    const cons = {
      ...newcomerConsole(),
      id: hexId(value),
      name: core.tr('console.manual', { host: value }),
      model: 'PlayStation 5',
      host: value,
      manual: true,
      status: 'ready',
      lastSeen: Date.now(),
    };
    core.state.consoles = [...core.state.consoles, cons];
    core.emitState('consoles');
    core.log('info', 'discovery', `console added manually: ${value}`);
  };

  c['consoles.update'] = ({ id, patch }) => {
    const cons = core.findConsole(id);
    if (!cons) core.fail('not_found', 'Unknown console');
    const next = {};
    if (patch && typeof patch.name === 'string') {
      const name = patch.name.trim().slice(0, 40);
      if (!name) core.fail('invalid_args', 'The name cannot be empty');
      next.name = name;
    }
    if (patch && typeof patch.host === 'string' && patch.host.trim()) {
      next.host = patch.host.trim();
      next.manual = true;
    }
    if (patch && 'defaultProfileId' in patch) {
      if (patch.defaultProfileId !== null && !core.state.profiles.some((p) => p.id === patch.defaultProfileId)) core.fail('not_found', 'Unknown profile');
      next.defaultProfileId = patch.defaultProfileId;
    }
    if (patch && typeof patch.pinned === 'boolean') {
      next.pinned = patch.pinned;
      if (patch.pinned) core.state.consoles = core.state.consoles.map((x) => ({ ...x, pinned: false }));
    }
    if (patch && typeof patch.hidden === 'boolean') {
      next.hidden = patch.hidden;
      if (patch.hidden) next.pinned = false;
    }
    if (patch && patch.card) {
      if (cons.platform !== 'capture') core.fail('invalid', 'Not a capture card');
      next.card = { ...cons.card, ...patch.card };
    }
    replaceConsole(id, next);
    core.emitState('consoles');
    if (next.card && next.card.format !== cons.card.format) core.streamDev.cardChanged(id);
  };

  // Capture cards: one is plugged into the PC of the preview, with a webcam.
  c['cards.list'] = async () => {
    await core.sleep(120);
    return CARDS.map((d) => ({ ...d, consoleId: (core.state.consoles.find((x) => x.platform === 'capture' && x.deviceId === d.id) || {}).id || null }));
  };
  c['cards.add'] = ({ id }) => {
    const device = CARDS.find((d) => d.id === id);
    if (!device) core.fail('not_found', 'This card is not plugged in');
    const known = core.state.consoles.find((x) => x.platform === 'capture' && x.deviceId === id);
    if (known) return { consoleId: known.id };
    const cons = {
      id: `capture-${CARDS.indexOf(device)}`,
      deviceId: id,
      name: device.name,
      platform: 'capture',
      kind: 'HDMI',
      model: device.name,
      registered: true,
      status: 'ready',
      host: '',
      manual: false,
      firmware: '',
      runningApp: null,
      lastSeen: Date.now(),
      defaultProfileId: null,
      pinned: false,
      hidden: false,
      internetPlay: false,
      lastSession: null,
      card: { format: '', sound: '', range: 'auto', matrix: 'auto' },
    };
    core.state.consoles = [...core.state.consoles, cons];
    core.emitState('consoles');
    return { consoleId: cons.id };
  };
  c['cards.offer'] = async ({ consoleId }) => {
    const cons = core.findConsole(consoleId);
    if (!cons || cons.platform !== 'capture') core.fail('not_found', 'Unknown console');
    await core.sleep(350);
    return cardOffer(core.findConsole(consoleId), core.state.stream.consoleId === consoleId && core.state.stream.phase !== 'idle');
  };

  c['consoles.remove'] = ({ id }) => {
    if (!core.findConsole(id)) core.fail('not_found', 'Unknown console');
    if (core.state.stream.consoleId === id && core.state.stream.phase !== 'idle') core.fail('busy', 'A session is open with this console');
    core.state.consoles = core.state.consoles.filter((cons) => cons.id !== id);
    core.emitState('consoles');
    core.log('info', 'core', `console removed: ${id}`);
  };

  c['consoles.wake'] = async ({ id }) => {
    const cons = core.findConsole(id);
    if (!cons) core.fail('not_found', 'Unknown console');
    if (!cons.registered) core.fail('not_registered', 'The console is not paired');
    if (cons.status === 'ready') return;
    if (cons.status !== 'standby') core.fail('unreachable', 'The console is not answering');
    core.log('info', 'wake', `wake packet sent to ${cons.name} (${cons.host})`);
    core.toast('info', core.tr('toast.wakeSent', { name: cons.name }));
    (async () => {
      await core.sleep(6500);
      const cur = core.findConsole(id);
      if (!cur || cur.status !== 'standby') return;
      replaceConsole(id, { status: 'ready', lastSeen: Date.now() });
      core.emitState('consoles');
      core.log('info', 'wake', `${cur.name} is awake`);
      core.toast('success', core.tr('toast.awake', { name: cur.name }));
    })();
  };

  c['consoles.register'] = async ({ id, host, pin, consolePin }) => {
    if (registRunning) core.fail('busy', 'A pairing is already running');
    let cons = id ? core.findConsole(id) : core.state.consoles.find((x) => x.host === host) || null;
    if (!cons) core.fail('not_found', 'Unknown console');
    if (typeof pin !== 'string' || !/^\d{8}$/.test(pin)) core.fail('invalid_pin', 'The code must have 8 digits');
    if (consolePin !== undefined && consolePin !== '' && !/^\d{4}$/.test(String(consolePin))) core.fail('invalid_pin', 'The console passcode must have 4 digits');
    const token = ++registToken;
    registRunning = true;
    core.log('info', 'regist', `pairing with ${cons.name} (${cons.host})`);
    core.emit('regist.state', { state: 'running', message: core.tr('regist.running'), consoleId: cons.id });
    (async () => {
      await core.sleep(2800);
      if (token !== registToken) return;
      registRunning = false;
      cons = core.findConsole(cons.id);
      if (!cons) return;
      if (!core.state.psn.hasAccountId) {
        core.log('error', 'regist', 'no PSN account id');
        core.emit('regist.state', { state: 'failed', message: core.tr('regist.noAccount'), consoleId: cons.id });
        return;
      }
      if (cons.status === 'offline' || cons.status === 'standby') {
        core.log('error', 'regist', 'console did not answer');
        core.emit('regist.state', { state: 'failed', message: core.tr('regist.unreachable'), consoleId: cons.id });
        return;
      }
      // Codes starting with 0000 are refused: lets the failure path be tested.
      if (pin.startsWith('0000')) {
        core.log('error', 'regist', 'console refused the code');
        core.emit('regist.state', { state: 'failed', message: core.tr('regist.badPin'), consoleId: cons.id });
        return;
      }
      const hasDefault = core.state.consoles.some((x) => x.registered);
      replaceConsole(cons.id, {
        registered: true,
        defaultProfileId: cons.defaultProfileId || null, // none of its own: it follows the default profile
        pinned: cons.pinned || !hasDefault,
        internetPlay: core.state.psn.signedIn && cons.kind === 'PS5',
      });
      core.emitState('consoles');
      core.log('info', 'regist', `paired with ${cons.name}`);
      core.emit('regist.state', { state: 'success', consoleId: cons.id });
    })();
  };

  c['consoles.registerCancel'] = () => {
    if (!registRunning) return;
    registToken++;
    registRunning = false;
    core.log('info', 'regist', 'pairing cancelled');
    core.emit('regist.state', { state: 'canceled', message: core.tr('regist.canceled') });
  };
}
