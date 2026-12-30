// Mock commands: stream.* with a realistic session life cycle and statistics.
import { isOn, stepOf, delayMs } from '../lib/framegen.js';
import { resolveUpscaler, isAiUpscaler } from './core.js';
import { RUNNING_APPS, cardOffer, thumbnail } from './seed.js';

const RES = { 360: [640, 360], 540: [960, 540], 720: [1280, 720], 1080: [1920, 1080], 1440: [2560, 1440], 2160: [3840, 2160] };
const LOWER_PROFILE = ['stability', 'away'];

export function registerStreamCommands(core) {
  const c = core.commands;
  let statsTimer = 0;
  let recordTimer = 0;
  let acc = null;                 // running averages of the session
  let episode = null;             // automatic unstable phase { from, to }
  let unstableSince = 0;
  let framesLost = 0;
  let framesDropped = 0;
  let pinTries = 0;
  let wakeAsked = false;          // stream.start { wake: true }: wake even when the setting says no

  const st = () => core.state.stream;
  const setStream = (patch) => {
    core.state.stream = { ...core.state.stream, ...patch };
    core.emitState('stream');
  };
  const profileOf = (id) => core.state.profiles.find((p) => p.id === id) || core.state.profiles.find((p) => p.default) || core.state.profiles[0];
  const alive = (token) => token === core.streamToken;

  function setError(code, message, canRetry = true) {
    stopLoops();
    core.log('error', 'stream', `${code}: ${message}`);
    setStream({ phase: 'error', error: { code, message, canRetry }, pinIncorrect: false, reconnect: null });
  }

  let watchTimer = 0;               // the lookout: "something happens" after a while
  const idleWatch = () => ({ armed: false, since: 0, watching: { rumble: false, picture: false, sound: false }, fired: null });

  function stopLoops() {
    clearInterval(statsTimer);
    clearInterval(recordTimer);
    clearTimeout(watchTimer);
    statsTimer = 0;
    recordTimer = 0;
    watchTimer = 0;
  }

  /** The lookout saw something: it says what, and is over. */
  function fireWatch(reason) {
    clearTimeout(watchTimer);
    const watch = st().watch || idleWatch();
    if (!watch.armed) return;
    setStream({ watch: { ...idleWatch(), fired: { reason, at: Date.now() } } });
    core.log('info', 'watch', `lookout: ${reason}`);
    core.toast(reason === 'lost' ? 'warning' : 'success', core.tr(`toast.watch.${reason}`));
  }

  function sample() {
    const s = st();
    const profile = profileOf(s.profileId);
    const card = s.via === 'card';
    const targetFps = card ? s.video.fps : profile.values['video.fps'];
    const kb = (s.requested && s.requested.bitrateKbps) || profile.values['video.bitrate'] || 15000;
    const internet = s.via === 'internet';
    const now = Date.now();
    const elapsed = now - s.startedAt;
    if (!episode && elapsed > 45000 && Math.random() < 0.004) episode = { from: now, to: now + 7000 + Math.random() * 5000 };
    if (episode && now > episode.to) episode = null;
    const trouble = core.flags.unstable || episode !== null;
    const rnd = (a, b) => a + Math.random() * (b - a);

    let latency = internet ? rnd(26, 38) : rnd(3.2, 4.8);
    let jitter = internet ? rnd(2, 5) : rnd(0.2, 0.7);
    let loss = 0;
    let fps = targetFps - (Math.random() < 0.06 ? 1 : 0);
    let bitrate = (kb / 1000) * rnd(0.9, 1.02);
    if (trouble) {
      latency += rnd(14, 60);
      jitter += rnd(6, 16);
      loss = rnd(0.8, 4.5);
      fps = Math.round(targetFps * rnd(0.72, 0.95));
      bitrate *= rnd(0.45, 0.8);
      framesLost += Math.round(rnd(0, 3));
      framesDropped += Math.round(rnd(0, 2));
    }
    const upscaling = s.upscaler.active;
    let health = 100 - latency * (internet ? 0.35 : 0.9) - jitter * 2.2 - loss * 9 - (targetFps - fps) * 1.5;
    health = Math.max(4, Math.min(100, Math.round(health)));
    const healthLabel = health >= 85 ? 'excellent' : health >= 65 ? 'good' : health >= 40 ? 'unstable' : 'poor';

    acc.n++;
    acc.latency += latency;
    acc.loss += loss;
    acc.bitrate += bitrate;

    // Frame generation, in whole refreshes of the display (see lib/framegen.js).
    const refreshHz = (core.state.system.display && core.state.system.display.refreshHz) || 60;
    const asked = core.state.settings['image.frameGen'] || 'off';
    // A game at half the stream's rate ("game30" in the test tools): the generation follows it.
    const slow = core.flags.game30 && targetFps >= 50 && core.state.settings['image.frameGenCadence'] !== false;
    const shown = isOn(asked) && refreshHz > (slow ? targetFps / 2 : targetFps) * 1.2 ? Math.round(refreshHz / stepOf(asked, refreshHz, targetFps)) : targetFps;
    const generating = isOn(asked) && (shown > targetFps || slow);
    const gameFps = generating && slow ? targetFps / 2 : targetFps;
    const added = delayMs({ value: asked, refreshHz, fps: targetFps, priority: core.state.settings['image.frameGenPriority'], gameFps }) + rnd(2.2, 2.8);

    core.emit('stream.stats', {
      fps,
      displayFps: generating ? shown : fps,
      frameGen: generating ? Math.round((shown / targetFps) * 10) / 10 : 1,
      frameGenDelayMs: generating ? Math.round(added * 10) / 10 : 0,
      frameGenEngine: !generating ? '' : core.state.settings['image.frameGenEngine'] === 'nvidia' && core.state.app.vfg.state === 'ready' ? 'nvidia' : 'distalink',
      frameGenCarried: generating ? 0.25 : 0,
      frameGenFrozen: 0,
      gameFps: generating && slow ? gameFps : 0,
      displayDelayMs: Math.round((9 + (generating ? added : 0) + rnd(-0.4, 0.4)) * 10) / 10,
      evenness: Math.round((1 - Math.min(0.2, jitter / 400)) * 1000) / 1000,
      bitrateMbps: card ? 0 : Math.round(bitrate * 10) / 10,
      latencyMs: card ? 0 : Math.round(latency * 10) / 10,
      jitterMs: Math.round(jitter * 10) / 10,
      lossPct: Math.round(loss * 10) / 10,
      framesLost,
      framesDropped,
      decodeMs: Math.round(rnd(1.0, 1.5) * 10) / 10,
      upscaleMs: upscaling ? Math.round(rnd(2.7, 3.5) * 10) / 10 : 0,
      renderMs: Math.round(rnd(0.5, 0.8) * 10) / 10,
      health,
      healthLabel,
    });

    // "Lower the quality automatically": after ~12 s of trouble the host restarts lower.
    if (healthLabel === 'unstable' || healthLabel === 'poor') {
      if (!unstableSince) unstableSince = now;
      if (now - unstableSince > 12000 && core.state.settings['net.qualityFallback'] === 'auto') {
        const next = LOWER_PROFILE.find((id) => id !== s.profileId && profileOf(id).values['video.resolution'] < profile.values['video.resolution']);
        if (next) {
          unstableSince = 0;
          core.setFlag('unstable', false);
          episode = null;
          core.toast('warning', core.tr('toast.qualityLowered', { profile: profileOf(next).name }));
          restartWith(next);
        }
      }
    } else {
      unstableSince = 0;
    }
  }

  async function restartWith(profileId) {
    const token = ++core.streamToken;
    stopLoops();
    core.log('warning', 'stream', `restarting the session with profile ${profileId}`);
    setStream({ phase: 'connecting', profileId, video: null });
    await core.sleep(1800);
    if (!alive(token)) return;
    enterStreaming(token);
  }

  function cardVideo(cons) {
    const offer = cardOffer(cons, true);
    const f = offer.formats.find((x) => x.id === offer.running) || offer.formats[0];
    return { width: f.width, height: f.height, fps: f.fps, codec: f.pixels, hdr: f.hdr && core.state.system.display.hdr, bits: f.hdr ? 10 : 8 };
  }

  function enterStreaming(token) {
    if (!alive(token)) return;
    const s = st();
    const profile = profileOf(s.profileId);
    const settings = core.state.settings;
    const [w, h] = RES[profile.values['video.resolution']] || RES[1080];
    // The PS5 encodes at 1080p at most: experimental resolutions fall back to it.
    const width = Math.min(w, 1920);
    const height = Math.min(h, 1080);
    const cons = core.findConsole(s.consoleId);
    const codec = cons && cons.kind === 'PS4' ? 'h264' : profile.values['video.codec'] === 'h264' ? 'h264' : 'hevc';
    const hdr = codec === 'hevc' && profile.values['video.codec'] === 'hevc_hdr' && core.state.system.display.hdr;
    const up = resolveUpscaler(settings, core.state.system.gpu, core.state.app.language, core.state.app.dlss5.state === 'ready');
    const display = core.state.system.display;
    // As the host does: colour precision in 10 bits asks a PS5 for its 10-bit picture.
    const depth = settings['image.outputDepth'];
    const tenBit = hdr || (codec === 'hevc' && profile.values['video.codec'] === 'hevc' && !!cons && cons.kind === 'PS5'
      && (depth === '10' || (depth === 'auto' && (display.bits >= 10 || display.hdr))));
    if (!acc) acc = { n: 0, latency: 0, loss: 0, bitrate: 0 };
    if (cons && !cons.runningApp && s.via !== 'card') {
      core.state.consoles = core.state.consoles.map((x) => (x.id === cons.id ? { ...x, status: 'ready', runningApp: RUNNING_APPS[0], lastSeen: Date.now() } : x));
      core.emitState('consoles');
    }
    setStream({
      phase: 'streaming',
      startedAt: s.startedAt || Date.now(),
      error: null,
      pinIncorrect: false,
      reconnect: null,
      video: s.via === 'card' ? cardVideo(cons) : { width, height, fps: profile.values['video.fps'], codec, hdr, bits: tenBit ? 10 : 8 },
      // active:false = an AI upscaler was requested but the driver is not applying it.
      upscaler: { id: up.id, label: up.label, active: !(isAiUpscaler(up.id) && core.flags.vsrInactive), outWidth: display.width, outHeight: display.height },
      // (as the host does: NVIDIA Reflex is in use when it is asked for and the card has it)
      output: { ...s.output, reflex: settings['display.reflex'] === true && core.state.system.gpu.reflex === true },
      audio: { volume: settings['audio.volume'], muted: s.audio.muted },
      mic: { available: false, connected: false, muted: true }, // the microphone is not built yet: as the host says
      fullscreen: s.fullscreen || settings['display.startFullscreen'] === true,
    });
    core.log('info', 'stream', `streaming ${width}x${height}@${profile.values['video.fps']} ${codec}${hdr ? ' HDR' : ''} via ${s.via}`);
    clearInterval(statsTimer);
    statsTimer = setInterval(sample, 250);
  }

  async function runStart(token) {
    const s = st();
    const cons = core.findConsole(s.consoleId);
    const settings = core.state.settings;
    if (s.via === 'internet' && !core.state.psn.signedIn) {
      setError('psn_required', core.tr('stream.error.psn'), false);
      return;
    }
    if (cons.status === 'standby') {
      if (!settings['session.wakeOnConnect'] && !wakeAsked) {
        setError('console_standby', core.tr('stream.error.standby'), true);
        return;
      }
      setStream({ phase: 'waking' });
      core.log('info', 'wake', `waking ${cons.name}`);
      await core.sleep(5200);
      if (!alive(token)) return;
      core.state.consoles = core.state.consoles.map((x) => (x.id === cons.id ? { ...x, status: 'ready', lastSeen: Date.now() } : x));
      core.emitState('consoles');
    }
    setStream({ phase: 'connecting' });
    core.log('info', 'stream', `connecting to ${cons.name} (${cons.host})`);
    const reachable = cons.status !== 'offline' && cons.status !== 'unknown';
    await core.sleep(reachable || s.via === 'internet' ? 2300 : 4200);
    if (!alive(token)) return;
    if (!reachable && s.via !== 'internet') {
      setError('unreachable', core.tr('stream.error.unreachable'), true);
      return;
    }
    if (core.flags.failNextStart) {
      core.setFlag('failNextStart', false);
      setError('refused', core.tr('stream.error.refused'), true);
      return;
    }
    if (core.flags.pinNextStart) {
      core.setFlag('pinNextStart', false);
      pinTries = 0;
      core.log('info', 'stream', 'the console asks for its login passcode');
      setStream({ phase: 'pin', pinIncorrect: false });
      return;
    }
    enterStreaming(token);
  }

  function finishSession(sleep) {
    const s = st();
    const cons = core.findConsole(s.consoleId);
    if (cons && s.startedAt && acc && acc.n > 0) {
      const profile = profileOf(s.profileId);
      const lastSession = {
        startedAt: s.startedAt,
        durationSec: Math.max(1, Math.round((Date.now() - s.startedAt) / 1000)),
        profileName: s.via === 'card' ? `${s.video.height}p, ${s.video.fps} i/s` : profile.name,
        avgLatencyMs: Math.round((acc.latency / acc.n) * 10) / 10,
        lossPct: Math.round((acc.loss / acc.n) * 100) / 100,
        avgBitrateMbps: Math.round((acc.bitrate / acc.n) * 10) / 10,
      };
      core.state.consoles = core.state.consoles.map((x) => (x.id === cons.id ? { ...x, lastSession, status: sleep ? 'standby' : 'ready', runningApp: sleep ? null : x.runningApp } : x));
    } else if (cons && sleep) {
      core.state.consoles = core.state.consoles.map((x) => (x.id === cons.id ? { ...x, status: 'standby', runningApp: null } : x));
    }
    acc = null;
    episode = null;
    unstableSince = 0;
    framesLost = 0;
    framesDropped = 0;
  }

  c['stream.start'] = ({ consoleId, profileId, via, wake }) => {
    const cons = core.findConsole(consoleId);
    if (!cons) core.fail('not_found', 'Unknown console');
    if (!cons.registered) core.fail('not_registered', 'The console is not paired');
    if (st().phase !== 'idle' && st().phase !== 'error') core.fail('busy', 'A session is already open');
    if (profileId && !core.state.profiles.some((p) => p.id === profileId)) core.fail('not_found', 'Unknown profile');
    const token = ++core.streamToken;
    stopLoops();
    // The profile: the one asked for; away from home the one set aside for that; else the
    // console's own; else the default one.
    const known = (id) => !!id && core.state.profiles.some((p) => p.id === id);
    const away = via === 'internet' ? core.state.settings['session.internetProfile'] : '';
    const chosen = profileOf(known(profileId) ? profileId : known(away) ? away : known(cons.defaultProfileId) ? cons.defaultProfileId : '');
    const resolution = Number(chosen.values['video.resolution']);
    const automatic = { 360: 2000, 540: 6000, 720: 10000, 1440: 25000, 2160: 40000 }[resolution] || 15000;
    core.state.stream = {
      ...core.idleStream(),
      phase: 'connecting',
      consoleId,
      profileId: chosen.id,
      via: via === 'internet' ? 'internet' : 'lan',
      requested: { bitrateKbps: chosen.values['video.bitrate'] || automatic },
    };
    if (cons.platform === 'capture') Object.assign(core.state.stream, { profileId: null, via: 'card', requested: { bitrateKbps: 0 } });
    acc = null;
    wakeAsked = wake === true;
    runStart(token);
  };

  c['stream.stop'] = ({ sleep }) => {
    const phase = st().phase;
    if (phase === 'idle' || phase === 'ending') return;
    const token = ++core.streamToken;
    stopLoops();
    if (phase === 'error') {
      finishSession(false);
      core.state.stream = core.idleStream();
      core.emitState('stream', 'consoles');
      return;
    }
    core.log('info', 'stream', sleep ? 'ending the session and putting the console in rest mode' : 'ending the session');
    setStream({ phase: 'ending', keyboard: { open: false, text: '' }, mouseCaptured: false, reconnect: null });
    (async () => {
      await core.sleep(900);
      if (!alive(token)) return;
      finishSession(sleep === true);
      core.state.stream = core.idleStream();
      core.emitState('stream', 'consoles');
    })();
  };

  c['stream.sendPin'] = async ({ pin }) => {
    if (st().phase !== 'pin') core.fail('not_expected', 'No passcode is requested');
    if (typeof pin !== 'string' || !/^\d{4}$/.test(pin)) core.fail('invalid_pin', 'The passcode must have 4 digits');
    const token = core.streamToken;
    await core.sleep(700);
    if (!alive(token)) return;
    // 0000 is always refused: lets the "incorrect code" path be tested.
    if (pin === '0000') {
      pinTries++;
      if (pinTries >= 3) {
        setError('pin_locked', core.tr('stream.error.pinLocked'), false);
        return;
      }
      setStream({ pinIncorrect: true });
      return;
    }
    setStream({ phase: 'connecting', pinIncorrect: false });
    await core.sleep(900);
    enterStreaming(token);
  };

  const needStreaming = () => {
    if (st().phase !== 'streaming') core.fail('not_streaming', 'No stream is running');
  };

  c['stream.button'] = ({ button, action }) => {
    needStreaming();
    if (!['ps', 'share', 'options', 'touchpad'].includes(button)) core.fail('invalid_args', 'Unknown button');
    core.log('debug', 'input', `button ${button} ${action || 'tap'}`);
  };

  c['stream.goHome'] = () => {
    needStreaming();
    core.log('info', 'input', 'PS button: home screen');
    const cons = core.findConsole(st().consoleId);
    if (cons && cons.runningApp) {
      core.state.consoles = core.state.consoles.map((x) => (x.id === cons.id ? { ...x, runningApp: null } : x));
      core.emitState('consoles');
    }
  };

  c['stream.keyboard'] = ({ action, text }) => {
    needStreaming();
    const kb = st().keyboard;
    if (!kb.open) core.fail('keyboard_closed', 'The console keyboard is not open');
    if (action === 'set') {
      setStream({ keyboard: { open: true, text: String(text || '').slice(0, 500) } });
    } else if (action === 'accept' || action === 'reject') {
      core.log('info', 'input', `console keyboard ${action}ed`);
      setStream({ keyboard: { open: false, text: '' } });
    } else {
      core.fail('invalid_args', 'Unknown keyboard action');
    }
  };

  function addCapture(kind, sizeBytes) {
    const d = new Date();
    const pad = (v) => String(v).padStart(2, '0');
    const stamp = `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}.${pad(d.getMinutes())}.${pad(d.getSeconds())}`;
    const ext = kind === 'video' ? 'mp4' : core.state.settings['capture.screenshotFormat'] === 'jpg' ? 'jpg' : 'png';
    const name = `Distalink ${stamp}.${ext}`;
    const folder = core.state.settings['capture.folder'] || 'D:\\Captures\\Distalink';
    const file = `${folder.replace(/[\\/]+$/, '')}\\${name}`;
    core.captures.unshift({ file, name, kind, sizeBytes, createdAt: d.getTime(), thumbnail: thumbnail(core.captures.length + 1) });
    return file;
  }

  c['stream.screenshot'] = () => {
    needStreaming();
    const file = addCapture('screenshot', 5_400_000 + Math.round(Math.random() * 1_600_000));
    core.log('info', 'capture', `screenshot saved: ${file}`);
    core.toast('success', core.tr('toast.screenshot'), { label: core.tr('toast.reveal'), cmd: 'captures.reveal', args: { file } });
    return { file };
  };

  c['stream.record'] = ({ action }) => {
    needStreaming();
    const rec = st().recording;
    if (action === 'start') {
      if (rec.active) return;
      setStream({ recording: { active: true, seconds: 0, file: null } });
      core.toast('info', core.tr('toast.recordStart'));
      clearInterval(recordTimer);
      recordTimer = setInterval(() => {
        const cur = st().recording;
        if (!cur.active) return;
        setStream({ recording: { ...cur, seconds: cur.seconds + 1 } });
      }, 1000);
    } else if (action === 'stop') {
      if (!rec.active) return;
      clearInterval(recordTimer);
      const file = addCapture('video', Math.max(1, rec.seconds) * 3_600_000);
      setStream({ recording: { active: false, seconds: rec.seconds, file } });
      core.log('info', 'capture', `video saved: ${file}`);
      core.toast('success', core.tr('toast.recordStop'), { label: core.tr('toast.reveal'), cmd: 'captures.reveal', args: { file } });
    } else {
      core.fail('invalid_args', 'Unknown record action');
    }
  };

  c['stream.replaySave'] = () => {
    needStreaming();
    if (!core.state.settings['capture.replaySec']) core.fail('replay_disabled', 'The replay buffer is off');
    const file = addCapture('video', core.state.settings['capture.replaySec'] * 3_600_000);
    core.toast('success', core.tr('toast.recordStop'), { label: core.tr('toast.reveal'), cmd: 'captures.reveal', args: { file } });
    return { file };
  };

  c['stream.mic'] = ({ action }) => {
    needStreaming();
    const mic = st().mic;
    if (!mic.available) core.fail('mic_unavailable', 'No microphone');
    const muted = action === 'mute' ? true : action === 'unmute' ? false : !mic.muted;
    setStream({ mic: { ...mic, muted } });
    core.toast('info', core.tr(muted ? 'toast.micOff' : 'toast.micOn'));
  };

  c['stream.compare'] = ({ enabled, split }) => {
    needStreaming();
    const before = st().compare || { enabled: false, split: 0.5 };
    if (before.enabled !== (enabled === true)) core.toast('info', core.tr(enabled ? 'toast.compareOn' : 'toast.compareOff'));
    core.compare = enabled === true;
    setStream({ compare: { enabled: enabled === true, split: typeof split === 'number' ? split : before.split } });
    core.log('debug', 'render', `compare ${enabled ? 'on' : 'off'}${typeof split === 'number' ? ` split ${split.toFixed(2)}` : ''}`);
  };

  c['stream.mute'] = ({ muted } = {}) => {
    needStreaming();
    const audio = st().audio;
    setStream({ audio: { ...audio, muted: typeof muted === 'boolean' ? muted : !audio.muted } });
  };

  c['stream.captureMouse'] = ({ enabled }) => {
    needStreaming();
    if (enabled && core.state.settings['mouse.mode'] === 'off') core.fail('unavailable', core.tr('error.mouseOff'));
    setStream({ mouseCaptured: enabled === true });
    core.toast('info', enabled ? core.tr('toast.mouseCaptured', { key: core.state.settings['hotkey.captureMouse'] }) : core.tr('toast.mouseReleased'));
  };

  c['stream.watch'] = ({ enabled } = {}) => {
    needStreaming();
    const watch = st().watch || idleWatch();
    const on = typeof enabled === 'boolean' ? enabled : !watch.armed;
    clearTimeout(watchTimer);
    if (!on) {
      if (watch.armed) setStream({ watch: idleWatch() });
      return;
    }
    const settings = core.state.settings;
    const watching = { rumble: settings['watch.rumble'] !== false, picture: settings['watch.picture'] !== 'off', sound: settings['watch.sound'] === true };
    if (!watching.rumble && !watching.picture && !watching.sound) {
      core.toast('warning', core.tr('toast.watch.nothing'));
      return;
    }
    setStream({ watch: { armed: true, since: Date.now(), watching, fired: null } });
    core.toast('info', core.tr('toast.watch.on'));
    // The preview has no game: here the screen "changes" by itself after a while.
    if (watching.picture) watchTimer = setTimeout(() => fireWatch('picture'), 12000);
  };

  // ---------------------------------------------------------------- development hooks
  core.streamDev = {
    /** A capture card played in another format: it is taken again. */
    cardChanged(consoleId) {
      if (st().phase === 'streaming' && st().consoleId === consoleId) setStream({ video: cardVideo(core.findConsole(consoleId)) });
    },
    drop() {
      if (st().phase !== 'streaming') return;
      const token = ++core.streamToken;
      stopLoops();
      const settings = core.state.settings;
      if (!settings['net.autoReconnect']) {
        setError('connection_lost', core.tr('stream.error.lostNoRetry'), true);
        return;
      }
      (async () => {
        const max = settings['net.reconnectAttempts'];
        const successAt = core.flags.reconnectFails ? Infinity : Math.min(2, max);
        for (let attempt = 1; attempt <= max; attempt++) {
          core.log('warning', 'stream', `connection lost, attempt ${attempt}/${max}`);
          setStream({ phase: 'reconnecting', reconnect: { attempt, max } });
          await core.sleep(2800);
          if (!alive(token)) return;
          if (attempt >= successAt) {
            enterStreaming(token);
            core.toast('success', core.tr('toast.reconnected'));
            return;
          }
        }
        setError('connection_lost', core.tr('stream.error.lost', { n: max }), true);
      })();
    },
    fail() {
      const phase = st().phase;
      if (phase === 'idle') return;
      core.streamToken++;
      setError('refused', core.tr('stream.error.refused'), true);
    },
    openKeyboard() {
      if (st().phase !== 'streaming') return;
      setStream({ keyboard: { open: true, text: '' } });
    },
    toggleFullscreen() {
      setStream({ fullscreen: !st().fullscreen });
    },
    toggleMute() {
      const audio = st().audio;
      setStream({ audio: { ...audio, muted: !audio.muted } });
      core.toast('info', core.tr(audio.muted ? 'toast.unmuted' : 'toast.muted'));
    },
    /** A strong shake that fades, then two light taps: what the game "sends" the controller. */
    rumble() {
      if (st().phase !== 'streaming') return;
      const watch = st().watch || idleWatch();
      if (watch.armed && watch.watching.rumble) setTimeout(() => fireWatch('rumble'), 150);
      if (core.state.settings['input.visualRumble'] === 'off') return;
      const steps = [[0, 0.9, 0.3], [130, 0.7, 0.25], [260, 0.45, 0.18], [390, 0.2, 0.08], [520, 0, 0], [760, 0, 0.5], [880, 0, 0], [1040, 0, 0.5], [1160, 0, 0]];
      for (const [at, left, right] of steps) setTimeout(() => core.emit('stream.rumble', { left, right }), at);
    },
  };
}
