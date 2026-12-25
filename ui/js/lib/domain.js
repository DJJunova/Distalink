// Read-only helpers that turn host state into what the screens show.
import { t } from './i18n.js';
import { fmtDay, fmtDuration, fmtMs, fmtResName } from './format.js';
import { getItem, optionLabel, capability } from './schema.js';

// ------------------------------------------------------------------ streamer mode
/** Shown in place of an address or an identifier while streamer mode hides them. */
export const HIDDEN_TEXT = '•••••';

/** `text`, or dots when `hide` is set (see useStreamerMode in store.js). */
export const mask = (text, hide) => (hide && text ? HIDDEN_TEXT : text);

// ------------------------------------------------------------------ consoles
export const STATUS_TONE = { ready: 'ok', standby: 'warn', offline: 'neutral', unknown: 'neutral' };

export function statusLabel(status) {
  return t(`status.${status in STATUS_TONE ? status : 'unknown'}`);
}

/** The console the home hero shows: explicit selection, else pinned, else last used. */
export function mainConsole(consoles, selectedId) {
  if (!consoles || !consoles.length) return null;
  if (selectedId) {
    const chosen = consoles.find((c) => c.id === selectedId);
    if (chosen) return chosen;
  }
  const pinned = consoles.find((c) => c.pinned);
  if (pinned) return pinned;
  const used = consoles.filter((c) => c.lastSession).sort((a, b) => b.lastSession.startedAt - a.lastSession.startedAt);
  if (used.length) return used[0];
  return consoles.find((c) => c.registered) || consoles[0];
}

/** The profile of every console that has none of its own (the host flags it). */
export function defaultProfile(profiles) {
  if (!profiles || !profiles.length) return null;
  return profiles.find((p) => p.default) || profiles.find((p) => p.id === 'balanced') || profiles[0];
}

/** The profile a console streams with: its own, else the default one. */
export function profileOf(console, profiles) {
  if (!profiles || !profiles.length) return null;
  const wanted = console && console.defaultProfileId;
  return profiles.find((p) => p.id === wanted) || defaultProfile(profiles);
}

/** true when the console has a profile of its own (one that still exists). */
export function hasOwnProfile(console, profiles) {
  const wanted = console && console.defaultProfileId;
  return !!wanted && !!profiles && profiles.some((p) => p.id === wanted);
}

/**
 * What the main button does for a console.
 * kind: "pair" | "connect" | "wake" | "retry"
 */
/** An Xbox of the Microsoft account (reached through Xbox Live: no pairing, no address). */
export const isXbox = (console) => !!console && console.platform === 'xbox';

export function primaryAction(console) {
  if (!console.registered) return { kind: 'pair', label: t('action.pair'), icon: 'link' };
  if (console.status === 'ready') return { kind: 'connect', label: t('action.connect'), icon: 'play' };
  if (console.status === 'standby') return { kind: 'wake', label: t('action.wakeAndPlay'), icon: 'power' };
  return { kind: 'retry', label: t('action.notFoundRetry'), icon: 'refresh' };
}

export function lastSessionLine(console) {
  const s = console.lastSession;
  if (!console.registered) return t('home.hero.needsPairing');
  if (!s) return t('home.hero.neverPlayed');
  return t('home.hero.lastSession', {
    day: fmtDay(s.startedAt, true),
    duration: fmtDuration(s.durationSec),
    latency: fmtMs(s.avgLatencyMs, s.avgLatencyMs < 10 && s.avgLatencyMs % 1 !== 0 ? 1 : 0),
  });
}

/** Letter shown in a console avatar when no icon was chosen. */
export function consoleInitial(name) {
  const words = String(name || '').trim().split(/\s+/).filter(Boolean);
  const skip = /^(ps[45]?|playstation|du|de|la|le|des|the|of|console)$/i;
  // The distinctive word ("salon" in "PS5 du salon"); addresses and model names do not count.
  const word = [...words].reverse().find((w) => !skip.test(w) && /^\p{L}/u.test(w)) || words.find((w) => /^\p{L}/u.test(w)) || words[0] || '?';
  return [...word][0].toUpperCase();
}

// ------------------------------------------------------------------ picture
/**
 * Which method "auto" resolves to on this machine, the way the host does it (Renderer.cpp,
 * RequestedUpscaler): Lanczos, unless the smoothest motion was asked for; then RTX VSR driven
 * directly, else the driver's super resolution, else Lanczos.
 */
export function resolveUpscalerId(settings, system) {
  const gpu = (system && system.gpu) || {};
  const item = getItem('image.upscaler');
  let id = settings['image.upscaler'];
  // "Automatique" is the Lanczos filter, whatever the card can do, as long as the delay matters:
  // the AI methods are then only used when chosen by name.
  if (id === 'auto' && settings['display.smoothness'] !== 'smooth') return 'lanczos';
  // Until the SDK has been probed, report the configured method on the home
  // screen. A live stream reports the effective method separately.
  if (gpu.rtxPending && ['auto', 'vsr_sdk', 'dlss'].includes(id)) return id;
  if (gpu.upscalersPending && ['fsr', 'xess'].includes(id)) return id;
  const usable = (value) => {
    const opt = item && item.options.find((o) => o.value === value);
    return !!opt && opt.status !== 'soon' && (!opt.needs || capability(system, opt.needs));
  };
  if (id === 'auto' || !usable(id)) {
    if (usable('vsr_sdk')) id = 'vsr_sdk';
    else if (gpu.vsrDriver && usable('vsr_driver')) id = 'vsr_driver';
    else id = 'lanczos';
  }
  return id;
}

/**
 * The methods whose label comes from the host while a stream runs: it knows what really
 * runs and what enlarged the picture before it ("RTX VSR + DLSS 4.5 (modèle M)",
 * "Lanczos + FSR 3.1.6").
 */
export const hostNamed = (id) => id === 'dlss' || id === 'fsr' || id === 'xess';

/** Short name of a method; falls back to the label the host gave for ids unknown here. */
export function upscalerShort(id, hostLabel) {
  const key = `upscaler.${id}.short`;
  const label = t(key);
  return label === key ? hostLabel || id : label;
}

const AI_UPSCALERS = ['vsr_driver', 'vsr_sdk', 'dlss', 'fsr', 'xess'];

/**
 * `active: false` only matters for the AI methods: one was requested but the driver is
 * not applying it. For the other methods the flag says nothing worth showing.
 */
export function upscalerInactive(up) {
  return !!up && up.active === false && AI_UPSCALERS.includes(up.id);
}

/** Everything the image tile and the quick menu say about the picture. */
export function pictureInfo(state) {
  const { settings, system, stream } = state;
  const live = stream && (stream.phase === 'streaming' || stream.phase === 'reconnecting');
  const display = (system && system.display) || { width: 0, height: 0, hdr: false };
  let id = resolveUpscalerId(settings, system);
  let outHeight = display.height;
  let outWidth = display.width;
  let hostLabel = '';
  let inactive = false;
  if (live && stream.upscaler) {
    // While a stream runs, the host says what it really uses.
    id = stream.upscaler.id || id;
    hostLabel = stream.upscaler.label || '';
    outHeight = stream.upscaler.outHeight || outHeight;
    outWidth = stream.upscaler.outWidth || outWidth;
    // Only while pictures arrive: during a reconnection nothing is being scaled.
    inactive = stream.phase === 'streaming' && upscalerInactive(stream.upscaler);
  }
  let method = upscalerShort(id, hostLabel);
  if (id === 'vsr_sdk') method += ` ${optionLabel(getItem('image.vsrQuality'), settings['image.vsrQuality']).replace(/^\d+\s*·\s*/, '')}`;
  if (hostNamed(id) && hostLabel) method = hostLabel;
  return {
    id,
    method,
    isAuto: settings['image.upscaler'] === 'auto',
    inactive,
    outWidth,
    outHeight,
    outName: fmtResName(outHeight),
    hdrAuto: settings['image.hdrOutput'] !== 'off' && display.hdr,
  };
}

// ------------------------------------------------------------------ network
export function primaryAdapter(system) {
  const list = (system && system.network) || [];
  return list.find((a) => a.kind === 'ethernet' && a.linkMbps > 0) || list.find((a) => a.kind === 'wifi') || list[0] || null;
}

export const VERDICT_TONE = { excellent: 'ok', good: 'ok', unstable: 'warn', poor: 'bad' };

export function adapterLabel(adapter) {
  if (!adapter) return t('network.noAdapter');
  if (adapter.kind === 'wifi') return adapter.band ? t('network.wifiBand', { band: adapter.band }) : 'Wi-Fi';
  if (adapter.kind === 'ethernet') return 'Ethernet';
  return adapter.name;
}

// ------------------------------------------------------------------ controllers
export function controllerFeatures(pad) {
  const f = pad.features || {};
  const out = [];
  if (f.haptics) out.push(t('controllers.feature.haptics'));
  else if (f.rumble) out.push(t('controllers.feature.rumble'));
  if (f.triggerEffects) out.push(t('controllers.feature.triggers'));
  if (f.touchpad) out.push(t('controllers.feature.touchpad'));
  if (f.motion) out.push(t('controllers.feature.motion'));
  if (f.led) out.push(t('controllers.feature.led'));
  return out;
}

export function connectionLabel(pad) {
  return pad.connection === 'usb' ? 'USB' : pad.connection === 'bluetooth' ? 'Bluetooth' : t('controllers.connectionUnknown');
}

export function batteryTone(pct) {
  if (pct < 0) return null;
  return pct <= 15 ? 'bad' : pct <= 30 ? 'warn' : null;
}

// ------------------------------------------------------------------ PSN
export function psnStatus(psn) {
  if (psn && psn.signedIn) return { tone: 'ok', label: t('psn.linked') };
  if (psn && psn.hasAccountId) return { tone: 'neutral', label: t('psn.idOnly') };
  return { tone: 'neutral', label: t('psn.notLinked'), hollow: true };
}

// ------------------------------------------------------------------ stream
export const PHASE_LABEL_KEYS = {
  idle: 'phase.idle', waking: 'phase.waking', connecting: 'phase.connecting', pin: 'phase.pin',
  streaming: 'phase.streaming', reconnecting: 'phase.reconnecting', ending: 'phase.ending', error: 'phase.error',
};

export const HEALTH_TONE = { excellent: 'ok', good: 'ok', unstable: 'warn', poor: 'bad' };
