// Where every setting is, once: the sections of the settings, what each shows first, and the
// pages one step further in. The settings themselves (words, values, limits) are the schema's.
// tools/check_ui.py checks that every setting of the schema is here, or on the page of the
// captures or of a profile, exactly once.
import { href } from './router.js';
import { getItem, isProfileItem } from './schema.js';

export const SECTIONS = [
  {
    id: 'image',
    main: ['image.upscaler', 'image.vsrQuality', 'image.dlssPreset', 'image.dlss5Intensity', 'image.dlss5Style', 'image.fsrVersion', 'image.enlargeBefore', 'image.sharpen', 'image.look'],
    pages: [
      { id: 'touch', parts: [
        { id: 'light', keys: ['image.brightness', 'image.contrast', 'image.shadows', 'image.highlights', 'image.gamma'] },
        { id: 'colour', keys: ['image.saturation', 'image.vibrance', 'image.temperature', 'image.hue'] },
        { id: 'matter', keys: ['image.clarity', 'image.cleanup', 'image.deband', 'image.grain'] },
        { id: 'table', keys: ['image.lut', 'image.lutStrength'] },
      ] },
      { id: 'hdr', parts: [{ keys: ['image.outputDepth', 'image.hdrOutput', 'image.rtxHdr', 'image.rtxHdrContrast', 'image.rtxHdrSaturation', 'image.rtxHdrMiddleGray', 'image.rtxHdrPeak', 'decoder.mode'] }] },
      { id: 'frame', parts: [{ keys: ['display.startFullscreen', 'image.scaling', 'image.zoom', 'display.fullscreenDoubleClick', 'display.streamButtons', 'display.hideCursorSec', 'display.keepAwake'] }] },
    ],
  },
  {
    id: 'motion',
    main: ['image.frameGen', 'image.frameGenPriority', 'image.frameGenEngine', 'image.frameGenQuality', 'display.smoothness', 'display.reflex'],
    pages: [{ id: 'fine', parts: [
      { id: 'gen', keys: ['image.frameGenCadence', 'image.frameGenBridge', 'image.frameGenAdapt'] },
      { id: 'display', keys: ['display.vsync', 'display.direct'] },
    ] }],
  },
  { id: 'sound', main: ['audio.device', 'audio.volume', 'audio.bufferMs', 'audio.muteInBackground'], pages: [] },
  {
    id: 'controls',
    main: ['input.rumble', 'input.triggerEffects', 'input.visualRumble', 'keyboard.enabled', 'mouse.mode', 'mouse.sensitivity'],
    pages: [
      { id: 'pad', parts: [{ keys: ['haptics.mode', 'haptics.intensity', 'input.visualRumbleStrength', 'input.motion', 'input.touchpad', 'input.lightbar', 'input.buttonsByPosition', 'input.background'] }] },
      { id: 'sticks', parts: [{ keys: ['input.deadzoneLeft', 'input.deadzoneRight', 'input.curve', 'input.invertLeftY', 'input.invertRightY', 'input.swapSticks', 'input.triggerDeadzone'] }] },
      { id: 'buttons', parts: [{ keys: ['input.remap'] }] },
      { id: 'chords', parts: [{ keys: ['input.menuChord', 'input.dpadTouch', 'input.dpadTouchChord', 'input.dpadTouchSpeed'] }] },
      { id: 'keys', parts: [{ keys: ['keyboard.bindings', 'mouse.gyroWindow', 'input.consoleKeyboard'] }] },
    ],
  },
  {
    id: 'connection',
    main: ['session.wakeOnConnect', 'session.autoConnect', 'session.onDisconnect', 'net.autoReconnect'],
    pages: [
      { id: 'network', own: true },
      { id: 'steady', parts: [{ keys: ['net.reconnectAttempts', 'net.qualityFallback', 'net.wifiStreamingMode', 'net.highPriority', 'session.onSuspend'] }] },
      { id: 'search', parts: [{ keys: ['net.discovery', 'net.wakeTimeoutSec', 'session.media'] }] },
      { id: 'away', parts: [{ keys: ['session.internetProfile', 'net.portGuessing', 'net.portGuessCount', 'net.portGuessSockets'] }] },
    ],
  },
  { id: 'consoles', main: ['session.defaultProfile'], pages: [] },
  {
    id: 'shortcuts',
    main: ['hotkey.quickMenu', 'hotkey.fullscreen', 'hotkey.screenshot', 'hotkey.hud', 'hotkey.mute', 'hotkey.look', 'hotkey.frameGen', 'hotkey.compare', 'hotkey.watch', 'hotkey.captureMouse', 'hotkey.psButton', 'hotkey.disconnect'],
    pages: [],
  },
  {
    id: 'look',
    main: ['scene.background', 'scene.keep', 'home.games'],
    pages: [{ id: 'hud', parts: [{ keys: ['hud.mode', 'hud.position', 'hud.warnOnly', 'hud.lossWarnPct'] }] }],
  },
  {
    id: 'app',
    main: ['system.updates', 'system.language', 'system.launchAtLogin', 'system.streamerMode'],
    pages: [
      { id: 'watch', parts: [{ keys: ['watch.rumble', 'watch.picture', 'watch.sound', 'watch.chime', 'watch.notify', 'watch.raise'] }] },
      { id: 'journal', parts: [{ keys: ['system.logLevel', 'system.logSanitize', 'system.gpu'] }] },
      { id: 'notes', own: true },
      { id: 'about', own: true },
    ],
  },
];

/** Shown with the captures, not in the settings. */
export const CAPTURE_KEYS = ['capture.folder', 'capture.screenshotFormat', 'capture.screenshotSource'];

export const sectionOf = (id) => SECTIONS.find((s) => s.id === id) || null;

const keysOf = (page) => (page.parts || []).flatMap((part) => part.keys);

/** The address of a setting: its section, its page when it is on one, and itself put forward. */
export function settingHref(key) {
  if (CAPTURE_KEYS.includes(key)) return href('captures', { focus: key });
  const item = getItem(key);
  if (item && isProfileItem(item)) return href('settings', 'consoles', 'profile', 'default', { focus: key });
  for (const section of SECTIONS) {
    if (section.main.includes(key)) return href('settings', section.id, { focus: key });
    const page = section.pages.find((p) => keysOf(p).includes(key));
    if (page) return href('settings', section.id, page.id, { focus: key });
  }
  return href('settings');
}

/** What is set in the pages besides the settings of the schema: its name (a text), where it is,
 *  other texts it is looked for by, and when it is there at all (of the application's state). */
export const OWN_PLACES = [
  ...['accent', 'tone', 'veil', 'font', 'scale', 'round', 'motion'].map((id) => ({ id: `look.${id}`, at: ['look'] })),
  { id: 'look.exchange', at: ['look'], words: ['look.export', 'look.import', 'look.reset'] },
  ...['hudStyle', 'hudOpacity', 'hudScale'].map((id) => ({ id: `look.${id}`, at: ['look', 'hud'] })),
  { id: 'account.title', at: ['connection'], words: ['account.link', 'account.unlink', 'psn.login', 'xbox.login'] },
  { id: 'settings.resetAll.title', at: ['app'], words: ['settings.resetAll.button'] },
  { id: 'dlss5.file', at: ['app', 'journal'], words: ['common.delete'], when: (app) => !!(app.dlss5 && app.dlss5.version) },
];

/** The addresses earlier versions used, and what they were for. */
export const OLD_ROUTES = {
  consoles: ['settings', 'consoles'], profiles: ['settings', 'consoles'], controllers: ['settings', 'controls'], network: ['settings', 'connection', 'network'],
  image: ['settings', 'image'], appearance: ['settings', 'look'], about: ['settings', 'app'], notes: ['settings', 'app', 'notes'],
};
