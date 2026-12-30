// Demonstration data for the mock backend.

const HOUR = 3600 * 1000;
const DAY = 24 * HOUR;

function at(daysAgo, hour, minute) {
  const d = new Date(Date.now() - daysAgo * DAY);
  d.setHours(hour, minute, 0, 0);
  return d.getTime();
}

export const GPU_PRESETS = {
  // An RTX card with a copy that has none of the technologies (built from the sources without
  // their kits): the driver's super resolution only.
  nvidia: { name: 'NVIDIA GeForce RTX 4070', vendor: 'nvidia', vsrDriver: true, vsrSdk: false, rtxHdr: false, dlss: false, reflex: false, vfg: false, dlss5: false, nvidiaModule: 'missing', fsr: false, xess: false, upscalersModule: 'missing', hevc: true, hevc10: true },
  // The published application: RTX VSR driven directly, RTX Video HDR, DLSS, FSR, XeSS.
  'nvidia-sdk': { name: 'NVIDIA GeForce RTX 5080', vendor: 'nvidia', vsrDriver: true, vsrSdk: true, rtxHdr: true, dlss: true, reflex: true, vfg: true, dlss5: true, nvidiaModule: 'installed', fsr: true, xess: true, fsrName: 'FSR 3.1.6', xessName: 'XeSS 2.0.2', upscalersModule: 'installed', hevc: true, hevc10: true },
  amd: { name: 'AMD Radeon RX 7800 XT', vendor: 'amd', vsrDriver: false, vsrSdk: false, rtxHdr: false, dlss: false, reflex: false, vfg: false, dlss5: false, nvidiaModule: 'missing', fsr: true, xess: true, fsrName: 'FSR 4.1.2', xessName: 'XeSS 2.0.2', upscalersModule: 'installed', hevc: true, hevc10: true },
  intel: { name: 'Intel UHD Graphics 770', vendor: 'intel', vsrDriver: false, vsrSdk: false, rtxHdr: false, dlss: false, reflex: false, vfg: false, dlss5: false, nvidiaModule: 'missing', fsr: true, xess: true, fsrName: 'FSR 3.1.6', xessName: 'XeSS 2.0.2', upscalersModule: 'installed', hevc: true, hevc10: false },
};

export function seedSystem(gpu = 'nvidia') {
  const card = { ...(GPU_PRESETS[gpu] || GPU_PRESETS.nvidia) };
  const gpus = [{ id: 'gpu0', name: card.name }];
  if (card.vendor !== 'intel') gpus.push({ id: 'gpu1', name: 'Intel UHD Graphics 770' });
  return {
    gpu: card,
    display: { width: 3840, height: 2160, refreshHz: 120, hdr: true, scale: 1.5 },
    network: [
      { name: 'Ethernet', kind: 'ethernet', linkMbps: 1000, ipv4: '192.168.1.42' },
      { name: 'Wi-Fi', kind: 'wifi', linkMbps: 866, ipv4: '192.168.1.57', ssid: 'Maison-5G', band: '5', signalPct: 78 },
    ],
    devices: {
      audioOutput: [
        { id: '{0.0.0.00000000}.{a1f4c2d0-out-speakers}', name: 'Haut-parleurs (Realtek Audio)' },
        { id: '{0.0.0.00000000}.{b7e09a13-out-headset}', name: 'Casque (DualSense Wireless Controller)' },
        { id: '{0.0.0.00000000}.{c3d81f55-out-hdmi}', name: 'LG OLED (NVIDIA High Definition Audio)' },
      ],
      audioInput: [
        { id: '{0.0.1.00000000}.{d9a2b6e4-in-headset}', name: 'Microphone (DualSense Wireless Controller)' },
        { id: '{0.0.1.00000000}.{e5c7f081-in-webcam}', name: 'Microphone (Webcam HD)' },
      ],
      gpu: gpus,
    },
  };
}

/** The library of DLSS 5: there, or not yet (see AppInfo.dlss5). */
export const seedDlss5 = (there) => ({
  state: there ? 'ready' : 'absent', version: there ? '310.9.16.0' : null, waiting: false,
  receivedBytes: there ? 188402948 : 0, totalBytes: 188402948, diskBytes: there ? 266424944 : 0, error: null,
});

export function seedConsoles(lang) {
  const fr = lang !== 'en';
  return [
    {
      id: 'BC60A7D21F04',
      name: fr ? 'PS5 du salon' : 'Living room PS5',
      kind: 'PS5',
      model: 'PlayStation 5',
      registered: true,
      status: 'unknown',
      host: '192.168.1.20',
      manual: false,
      firmware: '25.07-12.00.00',
      runningApp: null,
      lastSeen: Date.now() - 6 * 60 * 1000,
      defaultProfileId: 'quality4k',
      pinned: true,
      internetPlay: true,
      lastSession: { startedAt: at(1, 21, 14), durationSec: 6120, profileName: fr ? 'Qualité 4K' : '4K quality', avgLatencyMs: 4, lossPct: 0, avgBitrateMbps: 28.4 },
    },
    {
      id: '70662A9C3B18',
      name: fr ? 'PS5 chambre' : 'Bedroom PS5',
      kind: 'PS5',
      model: 'PlayStation 5 Slim',
      registered: true,
      status: 'unknown',
      host: '192.168.1.34',
      manual: false,
      firmware: '25.07-12.00.00',
      runningApp: null,
      lastSeen: Date.now() - 2 * HOUR,
      defaultProfileId: null,
      pinned: false,
      internetPlay: false,
      lastSession: { startedAt: at(8, 18, 2), durationSec: 2880, profileName: fr ? 'Équilibré' : 'Balanced', avgLatencyMs: 5, lossPct: 0.1, avgBitrateMbps: 14.6 },
    },
    {
      id: '0CFE45B7A210',
      name: fr ? 'PS4 du bureau' : 'Office PS4',
      kind: 'PS4',
      model: 'PlayStation 4 Pro',
      registered: true,
      status: 'unknown',
      host: '192.168.1.51',
      manual: false,
      firmware: '12.52',
      runningApp: null,
      lastSeen: at(48, 20, 5),
      defaultProfileId: 'stability',
      pinned: false,
      internetPlay: false,
      lastSession: { startedAt: at(48, 19, 40), durationSec: 1500, profileName: fr ? 'Stabilité' : 'Stability', avgLatencyMs: 9, lossPct: 0.4, avgBitrateMbps: 7.8 },
    },
  ];
}

/** Status each demo console gets once discovery has answered. */
export const DISCOVERY_STATUS = {
  BC60A7D21F04: 'standby',
  '70662A9C3B18': 'ready',
  '0CFE45B7A210': 'offline',
};

/** A console that is on the network but not paired yet. */
export function newcomerConsole() {
  return {
    id: 'A4FC77E05512',
    name: 'PS5-512',
    kind: 'PS5',
    model: 'PlayStation 5 Pro',
    registered: false,
    status: 'ready',
    host: '192.168.1.63',
    manual: false,
    firmware: '25.07-12.00.00',
    runningApp: null,
    lastSeen: Date.now(),
    defaultProfileId: null,
    pinned: false,
    internetPlay: false,
    lastSession: null,
  };
}

/** What is plugged into the PC of the preview: a capture card, and a webcam (which is not one). */
export const CARDS = [
  { id: 'usb#preview-card', name: 'Capture HDMI 4K', card: true },
  { id: 'usb#preview-camera', name: 'Webcam HD', card: false },
];

export function cardOffer(cons, playing) {
  const camera = cons.model === CARDS[1].name;
  const formats = (camera ? ['1920x1080@30:MJPEG', '1280x720@30:YUY2'] : ['3840x2160@60:NV12', '3840x2160@60:P010', '2560x1440@120:NV12', '1920x1080@120:NV12', '1920x1080@60:NV12', '1920x1080@60:YUY2', '1280x720@60:MJPEG']).map((id) => {
    const [, width, height, fps, pixels] = /(\d+)x(\d+)@(\d+):(\w+)/.exec(id);
    return { id, width: Number(width), height: Number(height), fps: Number(fps), pixels, hdr: pixels === 'P010', compressed: pixels === 'MJPEG' };
  });
  return {
    formats,
    best: formats[0].id,
    running: playing ? cons.card.format || formats[0].id : null,
    sounds: [
      { id: 'card', name: 'Audio HDMI (Capture HDMI 4K)' },
      { id: 'mic', name: 'Microphone (Webcam HD)' },
    ],
    ownSound: camera ? '' : 'Audio HDMI (Capture HDMI 4K)',
    soundWithPictures: false,
    problem: null,
  };
}

export const RUNNING_APPS = [
  { name: 'Lumen Rally', titleId: 'PPSA09001' },
  { name: 'Orbital Drift', titleId: 'PPSA09002' },
];

export function seedControllers() {
  return [
    {
      id: 0,
      name: 'DualSense',
      kind: 'dualsense',
      connection: 'usb',
      batteryPct: 84,
      charging: true,
      features: { rumble: true, triggerEffects: true, touchpad: true, motion: true, haptics: true, led: true },
    },
  ];
}

export const EXTRA_CONTROLLER = {
  id: 1,
  name: 'Xbox Wireless Controller',
  kind: 'xbox',
  connection: 'bluetooth',
  batteryPct: 46,
  charging: false,
  features: { rumble: true, triggerEffects: false, touchpad: false, motion: false, haptics: false, led: false },
};

const THUMB_SKIES = ['#18263A', '#2B1F3D', '#0F2F33', '#3A2418', '#1B2A1F', '#22263F'];
const THUMB_SUNS = ['#E9C98A', '#F2A6C2', '#9BE3D8', '#FFB36B', '#D8E98A', '#B9C2FF'];

/** Small landscape drawn as an SVG data URL (stands in for a capture preview). */
export function thumbnail(index) {
  const sky = THUMB_SKIES[index % THUMB_SKIES.length];
  const sun = THUMB_SUNS[index % THUMB_SUNS.length];
  const sx = 80 + ((index * 67) % 180);
  const sy = 50 + ((index * 31) % 40);
  const svg =
    `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 320 180">` +
    `<rect width="320" height="180" fill="${sky}"/>` +
    `<circle cx="${sx}" cy="${sy}" r="22" fill="${sun}"/>` +
    `<polygon points="0,112 46,86 82,104 128,72 170,100 214,80 258,104 300,82 320,96 320,180 0,180" fill="#FFFFFF" fill-opacity="0.12"/>` +
    `<polygon points="0,136 54,112 100,130 150,106 204,134 256,114 320,132 320,180 0,180" fill="#000000" fill-opacity="0.28"/>` +
    `<rect y="150" width="320" height="30" fill="#000000" fill-opacity="0.35"/>` +
    `</svg>`;
  return `data:image/svg+xml,${encodeURIComponent(svg)}`;
}

/** The picture of a made-up game: its name on two colours. */
function gamePicture(name, index) {
  const lines = name.split(' ').reduce((out, word) => {
    const last = out[out.length - 1];
    if (last && (last + word).length < 10) out[out.length - 1] = `${last} ${word}`;
    else out.push(word);
    return out;
  }, []);
  const size = Math.min(54, 250 / (Math.max(...lines.map((l) => l.length)) * 0.62));
  const svg = `<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 256 256"><defs><linearGradient id="g" x2="0.4" y2="1"><stop stop-color="${THUMB_SKIES[index % THUMB_SKIES.length]}"/><stop offset="1" stop-color="${THUMB_SUNS[(index * 5 + 2) % THUMB_SUNS.length]}"/></linearGradient></defs>`
    + `<rect width="256" height="256" fill="url(#g)"/><circle cx="${60 + ((index * 53) % 140)}" cy="70" r="${26 + ((index * 17) % 30)}" fill="${THUMB_SUNS[index % THUMB_SUNS.length]}"/>`
    + lines.map((l, i) => `<text x="128" y="${238 - (lines.length - 1 - i) * size}" font-family="Arial Black,Arial" font-weight="900" font-size="${size}" text-anchor="middle" fill="#fff">${l.replace('&', '&amp;')}</text>`).join('')
    + '</svg>';
  return `data:image/svg+xml,${encodeURIComponent(svg)}`;
}

const GAMES = ['Lumen Rally', 'Orbital Drift', 'The Last Lighthouse', 'Mossback', 'Paper Kingdoms II', 'Tide & Thunder', 'Neon Courier', 'Ashfall', 'Quiet Peaks', 'Gridlock 88', 'Hollow Garden', 'Starling'];

export const seedGames = (first = 0) => GAMES.slice(first).map((name, i) => ({
  id: `game${first + i}`,
  name,
  lastPlayed: Date.now() - (3 + i * i * 14) * HOUR,
  playedSec: ((i * 37) % 90) * 3600 + 780,
  picture: gamePicture(name, first + i),
}));

export function seedCaptures() {
  const folder = 'D:\\Captures\\Distalink\\';
  const items = [
    { daysAgo: 1, h: 22, m: 31, kind: 'screenshot', size: 6_412_330 },
    { daysAgo: 1, h: 22, m: 4, kind: 'video', size: 184_220_112 },
    { daysAgo: 1, h: 21, m: 40, kind: 'screenshot', size: 5_982_004 },
    { daysAgo: 8, h: 18, m: 37, kind: 'screenshot', size: 2_114_870 },
    { daysAgo: 11, h: 23, m: 12, kind: 'screenshot', size: 6_870_551 },
    { daysAgo: 11, h: 22, m: 58, kind: 'video', size: 92_660_480 },
  ];
  return items.map((it, i) => {
    const ts = at(it.daysAgo, it.h, it.m);
    const d = new Date(ts);
    const pad = (v) => String(v).padStart(2, '0');
    const stamp = `${d.getFullYear()}-${pad(d.getMonth() + 1)}-${pad(d.getDate())} ${pad(d.getHours())}.${pad(d.getMinutes())}.${pad((i * 13) % 60)}`;
    const name = `Distalink ${stamp}.${it.kind === 'video' ? 'mp4' : 'png'}`;
    return { file: folder + name, name, kind: it.kind, sizeBytes: it.size, createdAt: ts, thumbnail: thumbnail(i) };
  });
}

export function seedLogs(version, gpuName) {
  const t0 = Date.now() - 4200;
  const lines = [
    ['info', 'core', `Distalink ${version} starting`],
    ['info', 'core', 'protocol library chiaki-ng 1.10.1'],
    ['info', 'gpu', `adapter: ${gpuName}, Direct3D 11.1`],
    ['info', 'gpu', 'hardware decoding available: H.264, HEVC, HEVC Main10'],
    ['debug', 'audio', 'output device: default endpoint, 48000 Hz stereo'],
    ['info', 'input', 'controller 0: DualSense (USB), haptics and adaptive triggers available'],
    ['info', 'net', 'adapter Ethernet: 1000 Mb/s, 192.168.1.42'],
    ['info', 'net', 'adapter Wi-Fi: 866 Mb/s, 5 GHz, signal 78 %'],
    ['info', 'discovery', 'listening on UDP 9302 (PS5) and 987 (PS4)'],
    ['debug', 'settings', 'loaded 78 values, 8 built-in profiles'],
    ['warning', 'discovery', 'PS4 du bureau (192.168.1.51) did not answer'],
    ['info', 'ui', 'interface ready'],
  ];
  return lines.map(([level, source, message], i) => ({ time: t0 + i * 310, level, source, message }));
}
