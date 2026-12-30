// Inline stroke icons (24 x 24 grid, 2px round strokes). Drawn for this app: no icon font.
import { html } from '../lib/preact.js';

const I = {
  // navigation
  home: '<path d="M4 11.5 12 4l8 7.5"/><path d="M6 10v9h12v-9"/><path d="M10 19v-5h4v5"/>',
  console: '<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M8 20h8M12 16v4"/>',
  profiles: '<path d="M4 6h8M16 6h4M4 12h3M11 12h9M4 18h10M18 18h2"/><circle cx="14" cy="6" r="2"/><circle cx="9" cy="12" r="2"/><circle cx="16" cy="18" r="2"/>',
  gamepad: '<rect x="2" y="7" width="20" height="11" rx="5.5"/><path d="M7 11v3M5.5 12.5h3M15.5 11.5h.01M18 13.5h.01"/>',
  activity: '<path d="M3 12h4l3-8 4 16 3-8h4"/>',
  sparkles: '<path d="M10 4l1.6 4.4L16 10l-4.4 1.6L10 16l-1.6-4.4L4 10l4.4-1.6z"/><path d="M18 14l.8 2.2L21 17l-2.2.8L18 20l-.8-2.2L15 17l2.2-.8z"/>',
  camera: '<rect x="3" y="7" width="18" height="13" rx="2"/><circle cx="12" cy="13.5" r="3.5"/><path d="M8 7l1.5-3h5L16 7"/>',
  // (a toothed wheel: the former rays around a dot read as the sun of a theme switch)
  settings: '<path d="M9.93 5L10.23 2.46A9.7 9.7 0 0 1 13.77 2.46L14.07 5A7.3 7.3 0 0 1 15.48 5.58L17.49 4.01A9.7 9.7 0 0 1 19.99 6.51L18.42 8.52A7.3 7.3 0 0 1 19 9.93L21.54 10.23A9.7 9.7 0 0 1 21.54 13.77L19 14.07A7.3 7.3 0 0 1 18.42 15.48L19.99 17.49A9.7 9.7 0 0 1 17.49 19.99L15.48 18.42A7.3 7.3 0 0 1 14.07 19L13.77 21.54A9.7 9.7 0 0 1 10.23 21.54L9.93 19A7.3 7.3 0 0 1 8.52 18.42L6.51 19.99A9.7 9.7 0 0 1 4.01 17.49L5.58 15.48A7.3 7.3 0 0 1 5 14.07L2.46 13.77A9.7 9.7 0 0 1 2.46 10.23L5 9.93A7.3 7.3 0 0 1 5.58 8.52L4.01 6.51A9.7 9.7 0 0 1 6.51 4.01L8.52 5.58A7.3 7.3 0 0 1 9.93 5Z"/><circle cx="12" cy="12" r="3"/>',
  palette: '<path d="M12 3a9 9 0 1 0 0 18c1.4 0 2-1 2-2 0-1.6-1-2 0-3 .8-.8 2-.5 3.500-.5A3.5 3.5 0 0 0 21 12a9 9 0 0 0-9-9z"/><path d="M7.500 11.500h.01M10 7.500h.01M15 8h.01"/>',
  notes: '<path d="M6 3h8l5 5v13H6z"/><path d="M14 3v5h5M9 13h7M9 17h5"/>',
  info: '<circle cx="12" cy="12" r="9"/><path d="M12 11v6M12 7.500h.01"/>',
  search: '<circle cx="11" cy="11" r="7"/><path d="M20 20l-3.500-3.500"/>',
  broadcast: '<circle cx="12" cy="12" r="2"/><path d="M7.800 16.200a6 6 0 0 1 0-8.400M16.200 7.800a6 6 0 0 1 0 8.400M4.900 19.100a10 10 0 0 1 0-14.200M19.100 4.900a10 10 0 0 1 0 14.200"/>',
  power: '<path d="M12 3v9"/><path d="M6.300 6.300a8 8 0 1 0 11.400 0"/>',
  keyboard: '<rect x="2" y="6" width="20" height="12" rx="2"/><path d="M6 10h.01M10 10h.01M14 10h.01M18 10h.01M7 14h10"/>',
  volume: '<path d="M4 10v4h4l5 4V6L8 10z"/><path d="M16.500 9a4 4 0 0 1 0 6M19 6.500a8 8 0 0 1 0 11"/>',
  'volume-off': '<path d="M4 10v4h4l5 4V6L8 10z"/><path d="M17 9.500l4 5M21 9.500l-4 5"/>',

  // actions
  plus: '<path d="M12 5v14M5 12h14"/>',
  minus: '<path d="M5 12h14"/>',
  close: '<path d="M6 6l12 12M18 6 6 18"/>',
  check: '<path d="M5 12.500l4.500 4.500L19 7.500"/>',
  'chevron-down': '<path d="M6 9l6 6 6-6"/>',
  'chevron-up': '<path d="M6 15l6-6 6 6"/>',
  'chevron-right': '<path d="M9 6l6 6-6 6"/>',
  'chevron-left': '<path d="M15 6l-6 6 6 6"/>',
  'arrow-right': '<path d="M5 12h14M13 6l6 6-6 6"/>',
  'arrow-left': '<path d="M19 12H5M11 6l-6 6 6 6"/>',
  more: '<path d="M5 12h.01M12 12h.01M19 12h.01"/>',
  edit: '<path d="M4 20h4L19 9l-4-4L4 16z"/><path d="M13.500 6.500l4 4"/>',
  trash: '<path d="M4 7h16M9 7V4h6v3M6 7l1 13h10l1-13M10 11v5M14 11v5"/>',
  refresh: '<path d="M20 11a8 8 0 0 0-14.300-4.500L4 8"/><path d="M4 4v4h4"/><path d="M4 13a8 8 0 0 0 14.300 4.500L20 16"/><path d="M20 20v-4h-4"/>',
  reset: '<path d="M4 4v5h5"/><path d="M4.600 9A8 8 0 1 1 4 12"/>',
  copy: '<rect x="8" y="8" width="12" height="12" rx="2"/><path d="M16 8V6a2 2 0 0 0-2-2H6a2 2 0 0 0-2 2v8a2 2 0 0 0 2 2h2"/>',
  folder: '<path d="M3 7a2 2 0 0 1 2-2h4l2 2h8a2 2 0 0 1 2 2v8a2 2 0 0 1-2 2H5a2 2 0 0 1-2-2z"/>',
  external: '<path d="M14 5h5v5M19 5l-8 8"/><path d="M19 14v4a1 1 0 0 1-1 1H6a1 1 0 0 1-1-1V6a1 1 0 0 1 1-1h4"/>',
  download: '<path d="M12 4v11M7 11l5 5 5-5M5 20h14"/>',
  upload: '<path d="M12 16V5M7 9l5-5 5 5M5 20h14"/>',
  pin: '<path d="M9 4h6l-1 6 3 3H7l3-3z"/><path d="M12 13v7"/>',
  drag: '<path d="M9 6h.01M15 6h.01M9 12h.01M15 12h.01M9 18h.01M15 18h.01"/>',
  eye: '<path d="M2.500 12S6 5.500 12 5.500 21.500 12 21.500 12 18 18.500 12 18.500 2.500 12 2.500 12z"/><circle cx="12" cy="12" r="2.500"/>',
  'eye-off': '<path d="M4 4l16 16"/><path d="M9.900 5.800A9.700 9.700 0 0 1 12 5.500c6 0 9.500 6.500 9.500 6.500a15 15 0 0 1-2.700 3.500M14.500 14.600a3.500 3.500 0 0 1-5-5M6.300 7.700A15 15 0 0 0 2.500 12S6 18.500 12 18.500a9.300 9.300 0 0 0 3.200-.600"/>',
  filter: '<path d="M4 6h16M7 12h10M10 18h4"/>',
  play: '<path d="M7 4.500v15l12.500-7.500z"/>',
  layout: '<rect x="3" y="3" width="8" height="10" rx="2"/><rect x="13" y="3" width="8" height="6" rx="2"/><rect x="13" y="11" width="8" height="10" rx="2"/><rect x="3" y="15" width="8" height="6" rx="2"/>',
  link: '<path d="M10 14a4 4 0 0 0 5.700 0l3-3a4 4 0 0 0-5.700-5.700l-1 1"/><path d="M14 10a4 4 0 0 0-5.700 0l-3 3a4 4 0 0 0 5.700 5.700l1-1"/>',
  key: '<circle cx="8" cy="15" r="4"/><path d="M11 12l8-8M16 7l3 3M14 9l2 2"/>',
  lock: '<rect x="5" y="11" width="14" height="9" rx="2"/><path d="M8 11V8a4 4 0 0 1 8 0v3"/>',
  clock: '<circle cx="12" cy="12" r="9"/><path d="M12 7v5l3 2"/>',
  bug: '<rect x="8" y="7" width="8" height="12" rx="4"/><path d="M9 4l1.500 3M15 4l-1.500 3M4 10l4 1.500M20 10l-4 1.500M4 18l4-1.500M20 18l-4-1.500M3.500 14H8M16 14h4.500"/>',

  // status
  alert: '<path d="M12 4 2.500 20h19z"/><path d="M12 10v4.500M12 17.500h.01"/>',
  error: '<circle cx="12" cy="12" r="9"/><path d="M9 9l6 6M15 9l-6 6"/>',
  success: '<circle cx="12" cy="12" r="9"/><path d="M8 12.500l3 3 5-6"/>',
  bolt: '<path d="M13 3 5 13.500h6L10 21l8-10.500h-6z"/>',

  // network and devices
  wifi: '<path d="M2.500 9a14 14 0 0 1 19 0M5.500 12.500a9.500 9.500 0 0 1 13 0M8.500 16a5 5 0 0 1 7 0"/><path d="M12 19.500h.01"/>',
  ethernet: '<rect x="4" y="5" width="16" height="12" rx="2"/><path d="M8 17v3h8v-3M8 9v3M12 9v3M16 9v3"/>',
  globe: '<circle cx="12" cy="12" r="9"/><path d="M3 12h18M12 3a14 14 0 0 1 0 18M12 3a14 14 0 0 0 0 18"/>',
  usb: '<path d="M12 21V6M12 3l-2.500 3h5z"/><path d="M12 16l-5-3V9.500M12 13.500l5-2.500V8"/><circle cx="7" cy="8" r="1.500"/><path d="M15.500 5.500h3v3h-3z"/><circle cx="12" cy="21" r=".500"/>',
  bluetooth: '<path d="M7 7.500l10 9-5 4.500V3l5 4.500-10 9"/>',
  battery: '<rect x="2.500" y="7.500" width="16" height="9" rx="2"/><path d="M21.500 10.500v3M6 10.500v3M9.500 10.500v3"/>',
  chip: '<rect x="6" y="6" width="12" height="12" rx="2"/><rect x="9.500" y="9.500" width="5" height="5" rx="1"/><path d="M9 3v3M15 3v3M9 18v3M15 18v3M3 9h3M3 15h3M18 9h3M18 15h3"/>',
  monitor: '<rect x="3" y="4" width="18" height="12" rx="2"/><path d="M8 20h8M12 16v4"/>',
  tv: '<rect x="3" y="5" width="18" height="12" rx="2"/><path d="M7 21h10"/>',
  sofa: '<path d="M5 11V8a2 2 0 0 1 2-2h10a2 2 0 0 1 2 2v3"/><path d="M3 13a2 2 0 0 1 4 0v2h10v-2a2 2 0 0 1 4 0v5H3z"/><path d="M6 18v2M18 18v2"/>',
  bed: '<path d="M3 18V7M3 14h18v4M21 14v-2a3 3 0 0 0-3-3h-7v5"/><circle cx="7" cy="11" r="1.800"/><path d="M3 20v-2M21 20v-2"/>',
  desk: '<path d="M3 7h18M5 7v12M19 7v12M12 7v6h7M12 13v6"/>',
  star: '<path d="M12 3.500l2.600 5.400 5.900.800-4.300 4.100 1.100 5.800L12 16.800l-5.300 2.800 1.100-5.800L3.500 9.700l5.900-.800z"/>',
  mouse: '<rect x="6.500" y="3" width="11" height="18" rx="5.500"/><path d="M12 7v3"/>',
  hand: '<path d="M8 13V5.500a1.500 1.500 0 0 1 3 0V11M11 10.500v-6a1.500 1.500 0 0 1 3 0v6M14 11V6.500a1.500 1.500 0 0 1 3 0V15a6 6 0 0 1-6 6h-.500a5 5 0 0 1-4.200-2.300L3.500 14.500a1.500 1.500 0 0 1 2.500-1.600L8 15"/>',
  vibrate: '<rect x="8" y="5" width="8" height="14" rx="2"/><path d="M4 9v6M20 9v6M1.500 11v2M22.500 11v2"/>',
  target: '<circle cx="12" cy="12" r="8"/><circle cx="12" cy="12" r="3"/>',
  motion: '<path d="M12 3v4M12 17v4M3 12h4M17 12h4"/><circle cx="12" cy="12" r="3"/><path d="M5.500 5.500l2 2M16.500 16.500l2 2"/>',
  light: '<path d="M9 18h6M10 21h4M8.500 14.500a6 6 0 1 1 7 0c-.600.500-1 1.200-1 2H9.500c0-.800-.400-1.500-1-2z"/>',

  // stream
  mic: '<rect x="9" y="3" width="6" height="11" rx="3"/><path d="M5 11a7 7 0 0 0 14 0M12 18v3"/>',
  'mic-off': '<rect x="9" y="3" width="6" height="11" rx="3"/><path d="M5 11a7 7 0 0 0 14 0M12 18v3M4 4l16 16"/>',
  record: '<circle cx="12" cy="12" r="8"/><circle cx="12" cy="12" r="3" fill="currentColor"/>',
  stop: '<rect x="6" y="6" width="12" height="12" rx="2"/>',
  fullscreen: '<path d="M4 9V4h5M20 9V4h-5M4 15v5h5M20 15v5h-5"/>',
  'fullscreen-exit': '<path d="M9 4v5H4M15 4v5h5M9 20v-5H4M15 20v-5h5"/>',
  compare: '<rect x="3" y="5" width="18" height="14" rx="2"/><path d="M12 3v18"/><path d="M7 10l-2 2 2 2M17 10l2 2-2 2"/>',
  sharpen: '<path d="M12 4l8 15H4z"/>',
  moon: '<path d="M20 14.500A8 8 0 1 1 9.500 4a6.500 6.500 0 0 0 10.500 10.500z"/>',
  logout: '<path d="M10 4H5v16h5M15 8l4 4-4 4M19 12H10"/>',
  pshome: '<circle cx="12" cy="12" r="9"/><path d="M8 12.500 12 9l4 3.500M9.500 12v3.500h5V12"/>',
  text: '<path d="M5 6V4h14v2M12 4v16M9 20h6"/>',
  hdr: '<rect x="3" y="6" width="18" height="12" rx="2"/><path d="M7 9.500v5M7 12h3M10 9.500v5M14 9.500v5h1.500a2.500 2.500 0 0 0 0-5z"/>',

  // appearance
  sun: '<circle cx="12" cy="12" r="4"/><path d="M12 2.500v2M12 19.500v2M2.500 12h2M19.500 12h2M5.300 5.300l1.400 1.400M17.300 17.300l1.400 1.400M5.300 18.700l1.400-1.400M17.300 6.700l1.400-1.400"/>',
  auto: '<circle cx="12" cy="12" r="9"/><path d="M12 3v18" /><path d="M12 7.500a4.500 4.500 0 0 1 0 9" fill="currentColor"/>',
  sidebar: '<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M9 4v16"/>',
  topbar: '<rect x="3" y="4" width="18" height="16" rx="2"/><path d="M3 9h18"/>',
  image: '<rect x="3" y="5" width="18" height="14" rx="2"/><circle cx="8.500" cy="10" r="1.500"/><path d="M21 15.500l-5-5L6 19"/>',
  type: '<path d="M4 7V5h10v2M9 5v14M7 19h4"/><path d="M14 13v-1.500h7V13M17.500 11.500V19M16 19h3"/>',
  grid: '<rect x="4" y="4" width="7" height="7" rx="1.500"/><rect x="13" y="4" width="7" height="7" rx="1.500"/><rect x="4" y="13" width="7" height="7" rx="1.500"/><rect x="13" y="13" width="7" height="7" rx="1.500"/>',

  // the controller's buttons, by where they are (whatever is printed on them)
  'pad-bottom': '<circle cx="12" cy="4.8" r="2.3" opacity=".45"/><circle cx="4.8" cy="12" r="2.3" opacity=".45"/><circle cx="19.2" cy="12" r="2.3" opacity=".45"/><circle cx="12" cy="19.2" r="3" fill="currentColor"/>',
  'pad-right': '<circle cx="12" cy="4.8" r="2.3" opacity=".45"/><circle cx="4.8" cy="12" r="2.3" opacity=".45"/><circle cx="19.2" cy="12" r="3" fill="currentColor"/><circle cx="12" cy="19.2" r="2.3" opacity=".45"/>',
  'pad-left': '<circle cx="12" cy="4.8" r="2.3" opacity=".45"/><circle cx="4.8" cy="12" r="3" fill="currentColor"/><circle cx="19.2" cy="12" r="2.3" opacity=".45"/><circle cx="12" cy="19.2" r="2.3" opacity=".45"/>',
  'pad-top': '<circle cx="12" cy="4.8" r="3" fill="currentColor"/><circle cx="4.8" cy="12" r="2.3" opacity=".45"/><circle cx="19.2" cy="12" r="2.3" opacity=".45"/><circle cx="12" cy="19.2" r="2.3" opacity=".45"/>',
  'dpad': '<path d="M9 3.500h6V9h5.500v6H15v5.500H9V15H3.500V9H9z"/>',
  'frames': '<rect x="8" y="4" width="13" height="10" rx="2"/><path d="M5.500 7.500v8a2 2 0 0 0 2 2H18"/><path d="M3 11v8a2 2 0 0 0 2 2h10.500"/>',
  'layers': '<path d="M12 3.500 3 8.500l9 5 9-5z"/><path d="M3.500 13 12 17.800 20.500 13"/>',
  'headphones': '<path d="M4 15v-3a8 8 0 0 1 16 0v3"/><rect x="3" y="14" width="4.500" height="6.500" rx="2"/><rect x="16.500" y="14" width="4.500" height="6.500" rx="2"/>',
  'sliders': '<path d="M5 4v6M5 14v6M12 4v2M12 10v10M19 4v9M19 17v3"/><circle cx="5" cy="12" r="2"/><circle cx="12" cy="8" r="2"/><circle cx="19" cy="15" r="2"/>',
  'expand': '<path d="M14 4h6v6M20 4l-7 7M10 20H4v-6M4 20l7-7"/>',

  // window
  'win-min': '<path d="M5 12h14"/>',
  'win-max': '<rect x="6" y="6" width="12" height="12" rx="1.500"/>',
  'win-restore': '<rect x="5" y="8" width="11" height="11" rx="1.500"/><path d="M8.500 8V6.500A1.500 1.500 0 0 1 10 5h7.500A1.500 1.500 0 0 1 19 6.500V14a1.500 1.500 0 0 1-1.500 1.500H16"/>',
  'win-close': '<path d="M6 6l12 12M18 6 6 18"/>',
};

/** `size` is in px at 100 % interface scale (it follows the scale). */
export function Icon({ name, size = 18, class: cls, strokeWidth = 2 }) {
  const body = I[name] || I.info;
  const rem = `${size / 10}rem`;
  return html`<svg
    class=${cls ? `icon ${cls}` : 'icon'}
    viewBox="0 0 24 24"
    fill="none"
    stroke="currentColor"
    stroke-width=${strokeWidth}
    stroke-linecap="round"
    stroke-linejoin="round"
    aria-hidden="true"
    focusable="false"
    style=${`width:${rem};height:${rem};flex:none`}
    dangerouslySetInnerHTML=${{ __html: body }}
  />`;
}
