#include "dev/BridgeTest.h"

namespace psr {

const wchar_t kBridgeTestScript[] = LR"JS(
(async () => {
  const bridge = await import('https://distalink.app/js/bridge.js');
  const results = [];
  const events = { state: 0, toast: 0, 'regist.state': [], 'net.diag': [], 'controllers.state': 0, 'stream.stats': 0 };
  bridge.on('state', () => { events.state++; });
  bridge.on('toast', () => { events.toast++; });
  bridge.on('regist.state', (d) => { events['regist.state'].push(d && d.state); });
  let diagDone = null;
  bridge.on('net.diag', (d) => { events['net.diag'].push(d && d.phase); if (d && (d.phase === 'done' || d.phase === 'failed')) diagDone = d; });
  bridge.on('controllers.state', () => { events['controllers.state']++; });
  bridge.on('stream.stats', () => { events['stream.stats']++; });
  const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

  // expect: 'ok', or the error code that must come back.
  async function step(name, cmd, args, expect, check) {
    const entry = { name, cmd, expect };
    try {
      const value = await bridge.call(cmd, args);
      entry.got = 'ok';
      if (check) {
        try { entry.detail = String(check(value)); } catch (e) { entry.got = 'check_failed'; entry.detail = String(e && e.message || e); }
      }
      entry.value = value;
    } catch (e) {
      entry.got = (e && e.code) || 'error';
      entry.detail = e && e.message;
    }
    entry.pass = entry.got === expect;
    results.push(entry);
    return entry.value;
  }
  const must = (cond, text) => { if (!cond) throw new Error(text); return text; };

  const state = await step('full state', 'app.ready', undefined, 'ok', (s) =>
    must(s && s.app && s.system && s.settings && s.profiles && s.consoles && s.psn && s.controllers && s.stream
      && s.system.devices && Array.isArray(s.system.devices.audioOutput) && Array.isArray(s.system.network), 'all slices present'));

  // Updates: the state is there; a development build never installs over itself, and an
  // automated run does not ask GitHub by itself.
  await step('update state', 'app.ready', undefined, 'ok', (s) =>
    must(s.app.update && s.app.update.state === 'idle' && s.app.update.canInstall === false, 'idle, cannot install itself'));
  await step('refuse to install without an installer', 'app.update.install', undefined, 'unsupported');
  await step('patch notes kept', 'app.releaseNotes', { fetch: 'no' }, 'ok', (v) =>
    must(v && Array.isArray(v.releases) && v.failed === false && typeof v.fetchedAt === 'number', 'a list, nothing asked'));
  // Xbox: no account in a test run; cancelling and signing out are harmless.
  await step('xbox state', 'app.ready', undefined, 'ok', (s) =>
    must(s.xbox && s.xbox.signedIn === false && s.xbox.login && s.xbox.login.phase === 'idle', 'signed out, no sign-in running'));
  await step('cancel a sign-in that is not running', 'xbox.loginCancel', undefined, 'ok');
  await step('sign out without an account', 'xbox.logout', undefined, 'ok');
  await step('refresh the Xbox list without an account', 'xbox.refresh', undefined, 'ok');
  // Capture cards: listed without opening anything; what is not one is refused.
  await step('list the capture cards', 'cards.list', undefined, 'ok', (v) =>
    must(Array.isArray(v) && v.every((d) => d.id && d.name && typeof d.card === 'boolean' && d.consoleId === null), 'a list, none added'));
  await step('refuse an unknown card', 'cards.add', { id: 'no such card' }, 'not_found');
  await step('refuse the offer of an unknown card', 'cards.offer', { consoleId: 'aabbccddeeff' }, 'not_found');
  await step('automatic updates setting', 'settings.set', { key: 'system.updates', value: 'notify' }, 'ok');
  await step('automatic updates back', 'settings.reset', { key: 'system.updates' }, 'ok');
  await step('set a setting', 'settings.set', { key: 'image.sharpen', value: 25 }, 'ok');
  await step('refuse a bad value', 'settings.set', { key: 'image.sharpen', value: 'beaucoup' }, 'invalid');
  await step('refuse an unknown setting', 'settings.set', { key: 'no.such.key', value: 1 }, 'invalid');
  await step('reset a setting', 'settings.reset', { key: 'image.sharpen' }, 'ok');
  // The settings whose value is a small map, and the ones taken over from the protocol library's own client.
  await step('change one keyboard key', 'settings.set', { key: 'keyboard.bindings', value: { cross: 'Enter', circle: '' } }, 'ok');
  await step('refuse an unknown key', 'settings.set', { key: 'keyboard.bindings', value: { cross: 'F99' } }, 'invalid');
  await step('refuse a key map that is not a map', 'settings.set', { key: 'keyboard.bindings', value: 'KeyW' }, 'invalid');
  await step('reset the keyboard keys', 'settings.reset', { key: 'keyboard.bindings' }, 'ok');
  await step('remap controller buttons', 'settings.set', { key: 'input.remap', value: { paddle1: 'cross', l1: 'l2', l2: 'l1', cross: 'cross' } }, 'ok');
  await step('refuse an unknown button target', 'settings.set', { key: 'input.remap', value: { paddle1: 'turbo' } }, 'invalid');
  await step('reset the button map', 'settings.reset', { key: 'input.remap' }, 'ok');
  await step('menu combination', 'settings.set', { key: 'input.menuChord', value: 'l3r3' }, 'ok');
  await step('menu combination back', 'settings.reset', { key: 'input.menuChord' }, 'ok');
  // The quick menu and the swipe toggle cannot share a combination: the toggle gives way.
  await step('swipe toggle on L3 + R3', 'settings.set', { key: 'input.dpadTouchChord', value: 'l3r3' }, 'ok');
  await step('menu on the same combination', 'settings.set', { key: 'input.menuChord', value: 'l3r3' }, 'ok');
  await step('the swipe toggle gave way', 'app.ready', undefined, 'ok', (s) =>
    must(s.settings['input.menuChord'] === 'l3r3' && s.settings['input.dpadTouchChord'] === 'l1r1', 'menu l3r3, toggle back to l1r1'));
  await step('menu combination back again', 'settings.reset', { key: 'input.menuChord' }, 'ok');
  await step('D-pad swipes on', 'settings.set', { key: 'input.dpadTouch', value: true }, 'ok');
  await step('D-pad swipes off', 'settings.reset', { key: 'input.dpadTouch' }, 'ok');
  await step('zoom', 'settings.set', { key: 'image.zoom', value: 150 }, 'ok');
  await step('hue', 'settings.set', { key: 'image.hue', value: 20 }, 'ok');
  await step('colour temperature', 'settings.set', { key: 'image.temperature', value: -15 }, 'ok');
  await step('gradient smoothing', 'settings.set', { key: 'image.deband', value: 'medium' }, 'ok');
  for (const key of ['image.zoom', 'image.hue', 'image.temperature', 'image.deband']) await step(`reset ${key}`, 'settings.reset', { key }, 'ok');
  await step('profile away from home', 'settings.set', { key: 'session.internetProfile', value: 'away' }, 'ok');
  await step('profile away from home back', 'settings.reset', { key: 'session.internetProfile' }, 'ok');
  await step('action when the PC sleeps', 'settings.set', { key: 'session.onSuspend', value: 'sleep' }, 'ok');
  await step('action when the PC sleeps back', 'settings.reset', { key: 'session.onSuspend' }, 'ok');
  await step('stream content', 'settings.set', { key: 'session.media', value: 'noVideo' }, 'ok');
  await step('stream content back', 'settings.reset', { key: 'session.media' }, 'ok');
  await step('streamer mode', 'settings.set', { key: 'system.streamerMode', value: true }, 'ok');
  await step('streamer mode back', 'settings.reset', { key: 'system.streamerMode' }, 'ok');
  await step('port guessing', 'settings.set', { key: 'net.portGuessing', value: true }, 'ok');
  await step('port guessing back', 'settings.reset', { key: 'net.portGuessing' }, 'ok');
  await step('HDR output off', 'settings.set', { key: 'image.hdrOutput', value: 'off' }, 'ok');
  await step('HDR output back', 'settings.reset', { key: 'image.hdrOutput' }, 'ok');
  await step('refuse an unknown colour precision', 'settings.set', { key: 'image.outputDepth', value: '12' }, 'invalid');
  await step('RTX Video HDR settings', 'settings.set', { key: 'image.rtxHdrMiddleGray', value: 60 }, 'ok');
  await step('RTX Video HDR settings back', 'settings.reset', { key: 'image.rtxHdrMiddleGray' }, 'ok');
)JS"
// (the compiler takes a text of this size in several pieces only)
LR"JS(
  await step('store an interface value', 'ui.set', { key: 'test.value', value: { a: 1, b: [2, 3] } }, 'ok');
  await step('it is in the state', 'app.ready', undefined, 'ok', (s) => must(s.ui && s.ui['test.value'] && s.ui['test.value'].a === 1, 'stored'));
  await step('forget it', 'ui.set', { key: 'test.value', value: null }, 'ok');
  await step('it is gone', 'app.ready', undefined, 'ok', (s) => must(s.ui && s.ui['test.value'] === undefined, 'erased'));
  await step('window frame colours', 'ui.set', { key: 'host.frame', value: { background: '#ECEEF2', dark: false } }, 'ok');
  await step('overlay on', 'ui.overlay', { interactive: true }, 'ok');
  await step('overlay off', 'ui.overlay', { interactive: false }, 'ok');
  // (outside a stream the page stays, whatever it says)
  await step('nothing to show', 'ui.overlay', { interactive: false, visible: false, pointer: false }, 'ok');
  await step('something again', 'ui.overlay', { interactive: true, visible: true, pointer: true }, 'ok');

  const saved = await step('create a profile', 'profiles.save',
    { profile: { id: '', name: 'Essai auto', values: { 'video.resolution': 720, 'video.fps': 60, 'video.codec': 'hevc', 'video.bitrate': 9000 } } },
    'ok', (v) => must(v && typeof v.id === 'string' && v.id.length > 0, 'id returned'));
  const copy = await step('duplicate a profile', 'profiles.duplicate', { id: 'balanced' }, 'ok', (v) => must(v && v.id, 'id returned'));
  await step('refuse deleting a built-in profile', 'profiles.delete', { id: 'balanced' }, 'invalid');
  if (saved && saved.id) await step('delete the created profile', 'profiles.delete', { id: saved.id }, 'ok');
  if (copy && copy.id) await step('delete the copy', 'profiles.delete', { id: copy.id }, 'ok');
)JS"
LR"JS(
  // Frame generation: off, as many as the display shows, x2 to x8, nothing else.
  for (const v of ['auto', 'x2', 'x8', 'off']) await step(`frame generation ${v}`, 'settings.set', { key: 'image.frameGen', value: v }, 'ok');
  await step('refuse an unknown factor', 'settings.set', { key: 'image.frameGen', value: 'x9' }, 'invalid');
  // NVIDIA's files are never fetched without its licence having been accepted.
  await step('refuse NVIDIA VFG without its licence', 'vfg.install', {}, state.system.gpu.vfg ? 'invalid' : 'card');
  await step('nothing to cancel', 'vfg.cancel', undefined, 'ok');
  // DLSS 5 comes by itself (not in an automated run). A file given in its place has to be named.
  await step('DLSS 5 fetched again', 'dlss5.fetch', undefined, state.system.gpu.dlss5 ? 'ok' : 'card');
  await step('refuse DLSS 5 without a file', 'dlss5.add', {}, state.system.gpu.dlss5 ? 'invalid' : 'card');
  await step('no file of DLSS 5 to delete', 'dlss5.remove', undefined, 'ok');
  await step('a strength of DLSS 5', 'settings.set', { key: 'image.dlss5Intensity', value: 55 }, 'ok');
  await step('refuse an unknown style of DLSS 5', 'settings.set', { key: 'image.dlss5Style', value: 'none' }, 'invalid');
  await step('the strength of DLSS 5 again', 'settings.reset', { key: 'image.dlss5Intensity' }, 'ok');
  // A colour file that is not one: refused by the picture, not by the setting.
  await step('a colour file that does not exist', 'settings.set', { key: 'image.lut', value: 'C:\\nowhere\\none.cube' }, 'ok');
  await step('no colour file', 'settings.reset', { key: 'image.lut' }, 'ok');
  // What the log replaces before writing ("system.logSanitize").
  const clean = (name, text, keep, gone) => step(name, 'dev.sanitize', { text }, 'ok', (v) =>
    must(keep.every((p) => v.text.includes(p)) && gone.every((p) => !v.text.includes(p)), v.text));
  await clean('log: an address', 'Console at 192.168.1.20 answers', ['<ip>', 'answers'], ['192.168']);
  await clean('log: an address inside an IPv6 one', 'from ::ffff:192.168.1.20 port 9295', ['<ip>', 'port 9295'], ['168.1.20', 'ffff']);
  await clean('log: an account id in JSON', '{"accountId":"QUJDREVGRw==","x":1}', ['<redacted>', '"x":1'], ['QUJD']);
  await clean('log: an online id', 'onlineId=Jean_Dupont, ok', ['<redacted>', ', ok'], ['Jean']);
  await clean('log: a token in a longer name', 'access_token: abc.def-ghi next', ['<redacted>', 'next'], ['abc.def']);
  await clean('log: a bearer token', 'Authorization: Bearer abc123xyz', ['<redacted>'], ['abc123xyz']);
  await clean('log: a time is not an address', 'started at 12:34:56 with 3 frames', ['12:34:56', '3 frames'], ['<ip>']);
  await clean('log: a Windows account in a path', 'C:\\Users\\Camille\\AppData\\x.log', ['<user>', 'x.log'], ['Camille']);
  // A profile that goes away leaves no setting pointing at it.
  const gone = await step('a profile for play away from home', 'profiles.save', { profile: { id: '', name: 'Ailleurs', values: { 'video.resolution': 720 } } }, 'ok');
  if (gone && gone.id) {
    await step('choose it for play away from home', 'settings.set', { key: 'session.internetProfile', value: gone.id }, 'ok');
    await step('delete it', 'profiles.delete', { id: gone.id }, 'ok');
    await step('no setting names it any more', 'app.ready', undefined, 'ok', (s) => must(s.settings['session.internetProfile'] !== gone.id, 'cleared'));
  }
  // A name is cut by characters, never in the middle of one.
  const long = await step('a very long profile name', 'profiles.save', { profile: { id: '', name: 'é'.repeat(80), values: {} } }, 'ok');
  if (long && long.id) {
    await step('its name is 60 whole characters', 'app.ready', undefined, 'ok', (s) => {
      const p = s.profiles.find((x) => x.id === long.id);
      return must(p && p.name === 'é'.repeat(60), p ? `${[...p.name].length} characters` : 'missing');
    });
    await step('delete the long one', 'profiles.delete', { id: long.id }, 'ok');
  }

  // The stream settings: a built-in profile can be adjusted and put back, one profile is the default.
  const profileNamed = (s, id) => ((s && s.profiles) || []).find((p) => p.id === id) || {};
  await step('default profile at start', 'app.ready', undefined, 'ok', (s) => {
    const p = profileNamed(s, 'balanced');
    return must(p.default === true && p.modified === false && s.profiles.filter((x) => x.default).length === 1, 'balanced is the only default, unmodified');
  });
  await step('adjust a built-in profile to 100 Mb/s', 'profiles.save', { profile: { id: 'balanced', name: '', values: { 'video.bitrate': 100000 } } }, 'ok',
    (v) => must(v && v.id === 'balanced', 'same profile'));
  await step('the adjusted profile', 'app.ready', undefined, 'ok', (s) => {
    const p = profileNamed(s, 'balanced');
    return must(p.modified === true && p.values['video.bitrate'] === 100000 && p.values['video.codec'] === 'hevc' && /100 Mb\/s/.test(p.summary),
      'modified, 100 Mb/s, the other values kept');
  });
  await step('a bitrate above the maximum', 'profiles.save', { profile: { id: 'balanced', name: '', values: { 'video.bitrate': 250000 } } }, 'ok');
  await step('is capped', 'app.ready', undefined, 'ok', (s) => must(profileNamed(s, 'balanced').values['video.bitrate'] === 100000, 'capped at 100000'));
  await step('a bitrate under the minimum', 'profiles.save', { profile: { id: 'balanced', name: '', values: { 'video.bitrate': 500 } } }, 'ok');
  await step('becomes the minimum', 'app.ready', undefined, 'ok', (s) => must(profileNamed(s, 'balanced').values['video.bitrate'] === 2000, 'raised to 2000'));
  await step('refuse an unknown codec in a profile', 'profiles.save', { profile: { id: 'balanced', name: '', values: { 'video.codec': 'av1' } } }, 'invalid');
  await step('put the built-in profile back', 'profiles.reset', { id: 'balanced' }, 'ok');
  await step('the restored profile', 'app.ready', undefined, 'ok', (s) => {
    const p = profileNamed(s, 'balanced');
    return must(p.modified === false && p.values['video.bitrate'] === 0, 'original values');
  });
  await step('refuse putting an unknown profile back', 'profiles.reset', { id: 'no-such-profile' }, 'invalid');
  await step('choose the default profile', 'settings.set', { key: 'session.defaultProfile', value: 'quality4k' }, 'ok');
  await step('the new default profile', 'app.ready', undefined, 'ok', (s) =>
    must(profileNamed(s, 'quality4k').default === true && profileNamed(s, 'balanced').default === false, 'quality4k is the default'));
  await step('refuse an unknown default profile', 'settings.set', { key: 'session.defaultProfile', value: 'no-such-profile' }, 'invalid');
  await step('refuse having no default profile', 'settings.set', { key: 'session.defaultProfile', value: '' }, 'invalid');
  // A custom profile made the default one, then deleted: the default goes back to the usual one.
  const mine = await step('create a profile to be the default', 'profiles.save', { profile: { id: '', name: 'Defaut auto', values: { 'video.bitrate': 55500 } } }, 'ok');
  if (mine && mine.id) {
    await step('make it the default', 'settings.set', { key: 'session.defaultProfile', value: mine.id }, 'ok');
    await step('refuse putting a custom profile back', 'profiles.reset', { id: mine.id }, 'invalid');
    await step('delete the default profile', 'profiles.delete', { id: mine.id }, 'ok');
    await step('the default after the deletion', 'app.ready', undefined, 'ok', (s) =>
      must(s.settings['session.defaultProfile'] === 'balanced' && profileNamed(s, 'balanced').default === true, 'balanced again'));
  }
  await step('default profile back', 'settings.reset', { key: 'session.defaultProfile' }, 'ok');
)JS"
LR"JS(

  await step('add a console by address', 'consoles.addManual', { host: '192.0.2.10' }, 'ok');
  await step('refuse a bad address', 'consoles.addManual', { host: 'pas une adresse !' }, 'invalid');
  await step('rename and pin it', 'consoles.update', { id: 'manual-192.0.2.10', patch: { name: 'Salon', pinned: true, defaultProfileId: 'stability' } }, 'ok');
  await step('give it back the default profile', 'consoles.update', { id: 'manual-192.0.2.10', patch: { defaultProfileId: null } }, 'ok');
  await step('it follows the default profile', 'app.ready', undefined, 'ok', (s) => {
    const c = ((s && s.consoles) || []).find((x) => x.id === 'manual-192.0.2.10');
    return must(c && c.defaultProfileId === null, 'no profile of its own');
  });
  await step('update an unknown console', 'consoles.update', { id: 'nope', patch: { name: 'x' } }, 'not_found');
  // The HUD: hidden, shown at each level, refused at an unknown one.
  for (const mode of ['off', 'detailed', 'graph', 'compact']) await step(`HUD ${mode}`, 'settings.set', { key: 'hud.mode', value: mode }, 'ok');
  await step('refuse an unknown HUD level', 'settings.set', { key: 'hud.mode', value: 'huge' }, 'invalid');
  await step('HUD back to its default', 'settings.reset', { key: 'hud.mode' }, 'ok');
  await step('hide it', 'consoles.update', { id: 'manual-192.0.2.10', patch: { hidden: true } }, 'ok');
  await step('show it again', 'consoles.update', { id: 'manual-192.0.2.10', patch: { hidden: false } }, 'ok');
  await step('remove it', 'consoles.remove', { id: 'manual-192.0.2.10' }, 'ok');
  await step('scan', 'consoles.scan', undefined, 'ok');
  await step('wake an unknown console', 'consoles.wake', { id: 'nope' }, 'not_found');

  await step('refuse a bad account id', 'psn.setAccountId', { accountId: 'abc' }, 'invalid');
  await step('pairing without an account', 'consoles.register', { host: '127.0.0.1', pin: '12345678' }, 'no_account');
  await step('set an account id', 'psn.setAccountId', { accountId: 'AQIDBAUGBwg=' }, 'ok');
  await step('refuse a short pairing code', 'consoles.register', { host: '127.0.0.1', pin: '1234' }, 'invalid');
  // (a documentation address: nothing answers, not even "port closed" as 127.0.0.1 does at once)
  await step('start a pairing nothing will answer', 'consoles.register', { host: '192.0.2.1', pin: '12345678' }, 'ok');
  await step('refuse a second pairing meanwhile', 'consoles.register', { host: '192.0.2.1', pin: '12345678' }, 'busy');
  await sleep(1500);
  await step('cancel the pairing', 'consoles.registerCancel', undefined, 'ok');
  await step('sign out', 'psn.logout', undefined, 'ok');
  const gamesShown = (s) => s.games && s.games.shown === true && ['playstation', 'xbox'].every((a) => s.games[a].linked === false && Array.isArray(s.games[a].list));
  await step('the games last played', 'app.ready', undefined, 'ok', (s) => must(gamesShown(s), 'no account, no game'));
  await step('without them', 'settings.set', { key: 'home.games', value: false }, 'ok');
  await step('they are not shown', 'app.ready', undefined, 'ok', (s) => must(s.games.shown === false, 'hidden'));
  await step('with them', 'settings.reset', { key: 'home.games' }, 'ok');

  await step('list captures', 'captures.list', undefined, 'ok', (v) => must(Array.isArray(v), 'array'));
  await step('refuse the small picture of a file outside captures', 'captures.small', { file: 'C:\\Windows\\notepad.exe' }, 'invalid');
  await step('refuse revealing a file outside captures', 'captures.reveal', { file: 'C:\\Windows\\notepad.exe' }, 'invalid');
  await step('refuse deleting a file outside captures', 'captures.delete', { file: 'C:\\Windows\\notepad.exe' }, 'invalid');
  await step('log tail', 'logs.tail', { lines: 5 }, 'ok', (v) => must(Array.isArray(v) && v.length > 0 && v[0].message !== undefined, 'lines returned'));
  await step('controller test mode on', 'controllers.testMode', { enabled: true }, 'ok');
  await step('rumble test', 'controllers.rumbleTest', { id: 0 }, 'ok');
  await step('controller test mode off', 'controllers.testMode', { enabled: false }, 'ok');
  await step('refuse a non-web link', 'app.openExternal', { url: 'file:///C:/Windows/notepad.exe' }, 'invalid');
  await step('unknown window action', 'app.window', { action: 'explode' }, 'invalid');
  await step('unknown command', 'does.not.exist', {}, 'not_implemented');
  await step('recording is not there yet', 'stream.record', { action: 'start' }, 'not_implemented');

)JS"
LR"JS(
  const streaming = state && state.stream && state.stream.phase === 'streaming';
  const nowhere = [0, 0, 0, 0];
  await step('what is behind the interface', 'scene.show', { console: '', look: { left: [0.6, 0.4, 0.3, 0.5], right: nowhere, top: nowhere, bottom: nowhere, veil: 0.25, blur: 0.5 }, fade: 100, home: true }, 'ok');
  await step('the next start begins with it', 'app.ready', undefined, 'ok', (s) => must(s.ui['host.scene'] && s.ui['host.scene'].look.veil === 0.25, 'kept'));
  await step('refuse a picture that is not one', 'scene.choose', { data: 'data:image/png;base64,AAAA' }, 'decode');
  const canvas = document.createElement('canvas');
  canvas.width = 320;
  canvas.height = 180;
  canvas.getContext('2d').fillRect(40, 40, 100, 100);
  await step("a picture of the user's own", 'scene.choose', { data: canvas.toDataURL('image/jpeg'), use: true }, 'ok');
  await step('it is the one shown', 'app.ready', undefined, 'ok', (s) => must(s.app.scene.ownAt > 0 && s.settings['scene.background'] === 'own', 'chosen'));
  await step('take it away', 'scene.choose', { remove: true }, 'ok');
  await step('it is gone', 'app.ready', undefined, 'ok', (s) => must(s.app.scene.ownAt === 0, 'none'));
  await step('the background back', 'settings.reset', { key: 'scene.background' }, 'ok');
  await step('every console has a picture', 'app.ready', undefined, 'ok', (s) => must(s.consoles.every((c) => c.scene && typeof c.scene.small === 'string'), `${s.consoles.length} consoles`));
)JS"
LR"JS(
  if (streaming) {
    await step('no preview during a stream', 'preview.start', { split: 0.5 }, 'busy');
    await step('the page out of the way', 'ui.overlay', { interactive: false, visible: false, pointer: false }, 'ok');
    await sleep(400);
    results.push({ name: 'it is hidden', cmd: 'ui.overlay', expect: 'hidden', got: document.visibilityState, pass: document.visibilityState === 'hidden' });
    await step('and back', 'ui.overlay', { interactive: false, visible: true, pointer: true }, 'ok');
    await sleep(200);
    results.push({ name: 'it is there again', cmd: 'ui.overlay', expect: 'visible', got: document.visibilityState, pass: document.visibilityState === 'visible' });
    await step('compare split', 'stream.compare', { enabled: true, split: 0.5 }, 'ok');
    await sleep(300);
    await step('compare off', 'stream.compare', { enabled: false }, 'ok');
    // The display path changes precision while pictures keep coming.
    await step('10 bits per colour during the stream', 'settings.set', { key: 'image.outputDepth', value: '10' }, 'ok');
    await sleep(500);
    await step('compare split in 10 bits', 'stream.compare', { enabled: true, split: 0.4 }, 'ok');
    await sleep(300);
    await step('compare off again', 'stream.compare', { enabled: false }, 'ok');
    await step('RTX Video HDR on (shows only on an HDR display)', 'settings.set', { key: 'image.rtxHdr', value: true }, 'ok');
    await sleep(500);
    await step('RTX Video HDR off', 'settings.reset', { key: 'image.rtxHdr' }, 'ok');
    await step('back to 8 bits', 'settings.reset', { key: 'image.outputDepth' }, 'ok');
    await sleep(300);
    // Frame generation during the stream: the statistics say what is shown.
    let generated = null;
    bridge.on('stream.stats', (d) => { if (d && d.frameGen > 1 && d.displayFps > d.fps * 1.5) generated = d; });
    await step('frame generation x2 during the stream', 'settings.set', { key: 'image.frameGen', value: 'x2' }, 'ok');
    for (let i = 0; i < 50 && !generated; i++) await sleep(100);
    results.push({ name: 'the statistics show it', cmd: 'stream.stats', expect: 'x2', got: generated ? 'x' + generated.frameGen : 'nothing',
      pass: !!generated && generated.frameGen === 2,
      detail: generated ? `${generated.fps} -> ${generated.displayFps} pictures per second, +${generated.frameGenDelayMs} ms, ${generated.frameGenGpuMs} ms GPU` : '' });
)JS"
LR"JS(
    // Every choice of it, and the picture options with it, while pictures keep coming.
    generated = null;
    await step('as many pictures as the display shows', 'settings.set', { key: 'image.frameGen', value: 'auto' }, 'ok');
    for (const v of ['quality', 'reactive', 'latency', 'balanced']) {
      await step(`priority ${v}`, 'settings.set', { key: 'image.frameGenPriority', value: v }, 'ok');
      await sleep(250);
    }
    for (const [key, value] of [['image.look', 'cinema'], ['image.clarity', 60], ['image.shadows', 20], ['image.highlights', -20], ['image.vibrance', 20], ['image.grain', 30], ['image.cleanup', 'medium']]) {
      await step(`${key} = ${value}`, 'settings.set', { key, value }, 'ok');
      await sleep(120);
    }
    await sleep(600);
    results.push({ name: 'the motion is even', cmd: 'stream.stats', expect: 'over 95 %', got: generated ? `${Math.round(generated.evenness * 1000) / 10} %` : 'nothing',
      pass: !!generated && generated.evenness > 0.95 && generated.displayDelayMs >= 0 && generated.displayDelayMs < 100, detail: !generated ? ''
        : `${generated.displayDelayMs > 0 ? `on screen ${generated.displayDelayMs} ms after coming in` : 'no telling when on screen (Windows says nothing of a window that others cover)'}, by ${generated.frameGenEngine}` });
    for (const key of ['image.look', 'image.clarity', 'image.shadows', 'image.highlights', 'image.vibrance', 'image.grain', 'image.cleanup', 'image.frameGenPriority']) await step(`${key} back`, 'settings.reset', { key }, 'ok');
    await step('frame generation off again', 'settings.reset', { key: 'image.frameGen' }, 'ok');
    // NVIDIA Reflex during the stream, where the graphics card has it: the state says
    // when it is in use.
    if (state.system.gpu.reflex) {
      const inUse = async (wanted) => {
        let said = null;
        for (let i = 0; i < 40 && said !== wanted; i++) {
          if (i) await sleep(100);
          const s = await bridge.call('app.ready');
          said = !!(s.stream && s.stream.output && s.stream.output.reflex);
        }
        return said;
      };
      await step('NVIDIA Reflex on during the stream', 'settings.set', { key: 'display.reflex', value: true }, 'ok');
      const on = await inUse(true);
      results.push({ name: 'the state says it is in use', cmd: 'app.ready', expect: 'true', got: String(on), pass: on === true });
      await step('NVIDIA Reflex off again', 'settings.reset', { key: 'display.reflex' }, 'ok');
      const off = await inUse(false);
      results.push({ name: 'the state says it no longer is', cmd: 'app.ready', expect: 'false', got: String(off), pass: off === false });
    }
    await step('tap PS', 'stream.button', { button: 'ps' }, 'ok');
    await step('hold and release Share', 'stream.button', { button: 'share', action: 'down' }, 'ok');
    await step('release Share', 'stream.button', { button: 'share', action: 'up' }, 'ok');
    await step('unknown button', 'stream.button', { button: 'turbo' }, 'invalid');
    await step('home', 'stream.goHome', undefined, 'ok');
    await step('capture the mouse (it has no role: refused)', 'stream.captureMouse', { enabled: true }, 'unavailable');
    await step('give the mouse a role', 'settings.set', { key: 'mouse.mode', value: 'rightStick' }, 'ok');
    await step('capture the mouse', 'stream.captureMouse', { enabled: true }, 'ok');
    await step('release the mouse', 'stream.captureMouse', { enabled: false }, 'ok');
    await step('the mouse back to no role', 'settings.reset', { key: 'mouse.mode' }, 'ok');
    await step('cut the sound', 'stream.mute', { muted: true }, 'ok');
    await step('the sound is cut', 'app.ready', undefined, 'ok', (s) => must(s.stream.audio.muted === true, 'muted'));
    await step('sound back', 'stream.mute', { muted: false }, 'ok');
    await step('comparison on', 'stream.compare', { enabled: true, split: 0.5 }, 'ok');
    await step('the state says so', 'app.ready', undefined, 'ok', (s) => must(s.stream.compare && s.stream.compare.enabled === true, 'compare on'));
    await step('comparison off', 'stream.compare', { enabled: false }, 'ok');
    await step('lookout on', 'stream.watch', { enabled: true }, 'ok');
    await step('the state says so', 'app.ready', undefined, 'ok', (s) => must(s.stream.watch && s.stream.watch.armed === true && s.stream.watch.watching.rumble === true, 'lookout set'));
    await step('lookout off', 'stream.watch', { enabled: false }, 'ok');
    await step('the state says so', 'app.ready', undefined, 'ok', (s) => must(s.stream.watch && s.stream.watch.armed === false && !s.stream.watch.fired, 'lookout off'));
    await step('refuse a bad login code', 'stream.sendPin', { pin: 'abcd' }, 'invalid');
    await step('screenshot', 'stream.screenshot', undefined, 'ok', (v) => must(v && typeof v.file === 'string' && v.file.length > 3, 'file returned'));
    const shots = await step('captures now list it', 'captures.list', undefined, 'ok', (v) => must(Array.isArray(v) && v.length > 0 && v[0].kind === 'screenshot', 'one capture'));
    const small = await step('its small picture', 'captures.small', { file: shots && shots[0] ? shots[0].file : '' }, 'ok', (v) => must(v && /^https:/.test(v.url), 'an address'));
    if (small) {
      const image = new Image();
      image.src = small.url;
      await image.decode().catch(() => {});
      results.push({ name: 'it can be read', cmd: 'captures.small', expect: 'up to 640 x 360', got: `${image.naturalWidth} x ${image.naturalHeight}`, pass: image.naturalWidth > 100 && image.naturalWidth <= 640 });
    }
    // Leaving with the lookout set: ending the stream from here is not news for it.
    await step('lookout on before leaving', 'stream.watch', { enabled: true }, 'ok');
    await sleep(600);
    await step('disconnect', 'stream.stop', {}, 'ok');
    await sleep(700);
    await step('no alert for a stream ended from here', 'app.ready', undefined, 'ok', (s) => must(s.stream.watch && s.stream.watch.armed === false && !s.stream.watch.fired, 'lookout off, nothing fired'));
)JS"
LR"JS(
  } else {
    await step('refuse an unknown console', 'stream.start', { consoleId: 'nope' }, 'not_found');
    await step('no lookout without a stream', 'stream.watch', { enabled: true }, 'not_streaming');
    // The settings of the picture, seen on it: what this PC's enlargement really costs comes back.
    let measured = null;
    bridge.on('preview', (d) => { if (d && d.measuring === false) measured = d; });
    await step('the picture as the stream would show it', 'preview.start', { split: 0.4 }, 'ok');
    for (let i = 0; i < 80 && !measured; i++) await sleep(100);
    results.push({ name: 'its cost', cmd: 'preview', expect: 'a figure', got: measured ? `${measured.upscaleMs} ms (${measured.upscaler})` : 'nothing',
      pass: !!measured && measured.upscaleMs >= 0 && measured.outWidth > 0 });
    await step('move the line between the two', 'preview.split', { split: 0.7 }, 'ok');
    await step('leave it', 'preview.stop', undefined, 'ok');
    await step('network diagnosis', 'net.diagnose', { host: '127.0.0.1' }, 'ok');
    for (let i = 0; i < 80 && !events['net.diag'].some((p) => p === 'done' || p === 'failed'); i++) await sleep(100);
    // A real console answering on the network, when there is one: the same measurement against it.
    const now = await bridge.call('app.ready');
    const real = ((now && now.consoles) || []).find((c) => c.status === 'ready' && c.host && c.host !== '127.0.0.1' && !c.manual);
    if (real) {
      diagDone = null;
      await step('diagnosis of a console found on the network', 'net.diagnose', { consoleId: real.id }, 'ok');
      for (let i = 0; i < 200 && !diagDone; i++) await sleep(100);
      results.push({ name: 'its result', cmd: 'net.diag', expect: 'done', got: diagDone ? diagDone.phase : 'nothing', pass: !!diagDone && diagDone.phase === 'done',
        detail: diagDone ? JSON.stringify(diagDone.result || diagDone).slice(0, 400) : '' });
    }
    await step('stop when idle', 'stream.stop', {}, 'ok');
  }

  await sleep(300);
  await bridge.call('dev.report', { results: results.map((r) => ({ name: r.name, cmd: r.cmd, expect: r.expect, got: r.got, pass: r.pass, detail: r.detail || '' })), events });
})().catch((e) => {
  import('https://distalink.app/js/bridge.js').then((b) => b.call('dev.report', { fatal: String((e && e.stack) || e) }));
});
)JS";

} // namespace psr
