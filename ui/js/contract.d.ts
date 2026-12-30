/**
 * Distalink -- contract between the web interface (this folder) and the native
 * host (Distalink.exe). It is documentation and editor support only: nothing
 * imports it at runtime.
 *
 * Transport: WebView2 messages carrying JSON.
 *   UI -> host   { id: number, cmd: string, args?: object }
 *   host -> UI   { id: number, ok: true, result?: any }
 *                { id: number, ok: false, error: { code: string, message: string } }
 *   host -> UI   { event: string, data?: any }              (unsolicited)
 *
 * State model: the host owns the truth. `app.ready` returns the whole AppState;
 * afterwards the host sends `state` events whose data is a partial AppState
 * (each top-level key present REPLACES that slice). The UI never invents state.
 *
 * A command the host does not implement yet answers
 *   { ok: false, error: { code: "not_implemented", ... } }
 * and the UI must stay usable when that happens.
 *
 * Keyboard and pointer while a stream is shown:
 *  - The host reads the keyboard itself (game keys and the "hotkey.*" shortcuts) and keeps
 *    the keyboard focus away from the page, so the page receives no key events. It gets the
 *    focus back only while it has declared an interactive overlay with `ui.overlay`.
 *  - Shortcuts that concern the page arrive as "hotkey" events.
 *  - The pointer stays with the page (hover, clicks) unless the mouse is captured for the
 *    game (`stream.mouseCaptured`). Hiding the idle pointer ("display.hideCursorSec") is done
 *    by the page with CSS, and by the host while the page is out of the way.
 *
 * What is behind the page: the page is transparent, and paints no ground. The host draws the
 * last picture of the console (or another one) under it, and darkens it where the page says its
 * texts are (`scene.show`). During a stream it draws the game there.
 *
 * Controllers: while the page has the controllers (no stream, or an interactive overlay), what
 * they ask arrives as "pad" events; otherwise they belong to the game.
 */

// ----------------------------------------------------------------- state

export interface AppState {
  app: AppInfo;
  system: SystemInfo;
  /** Flat map "section.key" -> value, global scope. Keys are defined in data/settings.schema.json. */
  settings: Record<string, SettingValue>;
  /** Opaque values owned by the UI (its look, its history...). Persisted by the host, which only
   *  reads two of them: "host.frame" and "host.scene" (see `ui.set` and `scene.show`). */
  ui: Record<string, unknown>;
  profiles: Profile[];
  consoles: Console[];
  psn: PsnState;
  /** The Microsoft account that reaches the user's Xbox consoles. */
  xbox: XboxState;
  /** The games last played on each account, shown on the home. */
  games: GamesState;
  controllers: Controller[];
  stream: StreamState;
}

/** Most settings are a text, a number or a switch. Two are small maps of texts:
 *  "keyboard.bindings" { part of the controller: KeyboardEvent.code, "" for none } (always complete)
 *  and "input.remap" { button: what it sends } (only the buttons that were changed). */
export type SettingValue = string | number | boolean | null | Record<string, string>;

export interface XboxState {
  signedIn: boolean;
  gamertag: string;
  /** A sign-in in progress (device code: the user types userCode on verificationUri). */
  login: {
    phase: "idle" | "starting" | "code" | "signingIn" | "done" | "error";
    userCode?: string;
    verificationUri?: string;
    expiresAt?: number;
    error?: string;
  };
  /** Why Xbox Live last refused the account ("" when it did not). */
  error: string;
}

export interface AppInfo {
  /** native: the host draws what is behind the page. ownAt: when the user's own background
   *  picture was chosen (ms since 1970), 0 when there is none. */
  scene: { native: boolean; ownAt: number };
  name: string;            // "Distalink"
  version: string;         // "0.6.0"
  protocol: string;        // "chiaki-ng 1.10.1"
  firstRun: boolean;
  /** true when the interface runs without the native host (browser preview). */
  mock: boolean;
  language: "fr" | "en";
  /** The window is maximised (drives the maximise / restore button). */
  maximized: boolean;
  /** New versions, from the releases published on GitHub (shown in About). */
  update: UpdateState;
  /** The files of NVIDIA Video Frame Generation, fetched on demand (see "vfg.install").
   *  error: "network", "disk" or "verify" when the last download failed. waiting: accepted
   *  during a stream, they are fetched when it ends. */
  vfg?: { state: "absent" | "downloading" | "ready" | "error"; waiting?: boolean; receivedBytes: number; totalBytes: number; diskBytes: number; error: string | null };
  /** The library of DLSS 5, which the host fetches from NVIDIA by itself on a PC that can run it.
   *  version: of the one there, null as long as there is none. waiting: chosen during a stream, it
   *  is fetched when it ends. error, only while DLSS 5 is chosen: "network", "verify", "disk" when
   *  the download failed; "missing", "other" (not that library), "signature" (not signed by NVIDIA,
   *  or changed since), "old", "disk" about a file the user gave instead (see "dlss5.add"). */
  dlss5?: { state: "absent" | "downloading" | "adding" | "ready" | "error"; version: string | null; waiting: boolean; receivedBytes: number; totalBytes: number; diskBytes: number; error: string | null };
}

/** Where the application stands with its updates. Nothing is downloaded during a stream and
 *  nothing installed during one; "system.updates" says whether a version found is downloaded
 *  and installed when the application closes ("install"), only announced ("notify"), or not
 *  looked for at all ("off"). */
export interface UpdateState {
  state: "idle" | "checking" | "upToDate" | "available" | "downloading" | "ready" | "error";
  /** This version. */
  current: string;
  /** This copy came from the installer and can install the next version over itself (false
   *  for a development build or a portable copy: the release page is offered instead). */
  canInstall: boolean;
  /** "ready" and "system.updates" is "install": installed when the application closes. */
  installAtExit: boolean;
  /** When GitHub was last asked (ms since 1970). */
  checkedAt?: number;
  /** The newer version found, its page, its release notes (markdown, shortened). */
  latest?: string;
  url?: string;
  notes?: string;
  publishedAt?: number;
  /** What will be downloaded, in bytes. */
  sizeBytes?: number;
  /** "downloading": 0..1. */
  progress?: number;
  /** "error": network | verify (a file did not match its published SHA-256, or none was
   *  published) | noAsset | disk; message: details for the log. */
  error?: string;
  message?: string;
}

/** The releases published on GitHub, newest first. */
export interface ReleaseNotesResult {
  /** publishedAt: ISO 8601; notes: the release's own text (markdown), as published. */
  releases: { version: string; name: string; publishedAt: string; url: string; notes: string }[];
  /** When GitHub last answered (ms since 1970, 0: never). */
  fetchedAt: number;
  /** GitHub was asked and did not answer: `releases` is the copy kept, possibly empty. */
  failed: boolean;
}

export interface SystemInfo {
  gpu: {
    name: string;
    vendor: "nvidia" | "amd" | "intel" | "other";
    /** RTX Video Super Resolution through the display driver. */
    vsrDriver: boolean;
    /** RTX Video SDK present: direct control of the quality level. */
    vsrSdk: boolean;
    rtxPending?: boolean; // Optional NVIDIA features have not been probed yet.
    upscalersPending?: boolean; // The same for FSR and XeSS (they are loaded apart, when first needed).
    rtxHdr: boolean;
    dlss: boolean;
    /** NVIDIA Reflex can be used: an NVIDIA card, the NVIDIA module, and a driver that has
     *  not refused it (it is asked the first time a stream wants it). */
    reflex?: boolean;
    /** A card NVIDIA Video Frame Generation runs on (its files are another matter: AppInfo.vfg). */
    vfg?: boolean;
    /** A card DLSS 5 runs on (its library is another matter: AppInfo.dlss5). */
    dlss5?: boolean;
    /** The optional NVIDIA module (nvidia/distalink_nvidia.dll next to the program), which
     *  vsrSdk, rtxHdr and dlss come from: "incompatible" when it is there but made for
     *  another version of Distalink. */
    nvidiaModule?: "missing" | "installed" | "incompatible";
    /** AMD FSR and Intel XeSS, by the optional module of Direct3D 12 upscalers
     *  (upscalers/distalink_upscalers.dll next to the program); what each really is on this
     *  card ("FSR 3.1.6", "FSR 4.1.2", "XeSS 2.0.2"), and the module's own state. */
    fsr?: boolean;
    xess?: boolean;
    fsrName?: string;
    xessName?: string;
    upscalersModule?: "missing" | "installed" | "incompatible";
    hevc: boolean;
    hevc10: boolean;
  };
  /** hdr: Windows drives this display in HDR mode. bits: bits per colour it receives (8, 10, 12).
   *  peakNits: the brightest level it says it can show, 0 when it does not say. */
  display: { width: number; height: number; refreshHz: number; hdr: boolean; bits: number; peakNits: number; scale: number };
  network: NetworkAdapter[];
  /** Choices for the settings whose type is "device", by deviceKind. The setting's value is
   *  the `id`; the empty string always means "system default" and is not listed here. */
  devices: { audioOutput: DeviceChoice[]; audioInput: DeviceChoice[]; gpu: DeviceChoice[] };
}

export interface DeviceChoice { id: string; name: string }

export interface NetworkAdapter {
  name: string;
  kind: "ethernet" | "wifi" | "other";
  linkMbps: number;
  ipv4: string;
  ssid?: string;
  /** Wi-Fi only. */
  band?: "2.4" | "5" | "6";
  signalPct?: number;
}

export interface Profile {
  id: string;
  name: string;
  builtin: boolean;
  /** Short line shown under the name, generated by the host: "1080p - 60 i/s - HEVC - 30 Mb/s". */
  summary: string;
  experimental: boolean;
  /** The profile of every console that has none of its own ("session.defaultProfile"): exactly one. */
  default: boolean;
  /** A built-in profile whose values are no longer the ones it came with ("profiles.reset" restores them). */
  modified: boolean;
  /** Values for the schema items whose scope is "profile". */
  values: Record<string, SettingValue>;
}

export type ConsoleStatus = "ready" | "standby" | "offline" | "unknown";

export interface Console {
  /** The picture of this console: at, when its last session left it (ms since 1970; 0: it is one
   *  of those that come with the interface); small, the address of a small version of it. */
  scene: { at: number; small: string };
  /** Stable id: the MAC address as 12 hex digits; "xbox-<serverId>" for an Xbox; "capture-..."
   *  for a capture card. */
  id: string;
  name: string;
  /** "xbox": a console of the Microsoft account, reached through Xbox Live (no pairing,
   *  no address; registered is always true, status comes from Xbox Live). */
  /** "capture": a capture card of this PC, for whatever is plugged into it by HDMI (no pairing, no
   *  address, nothing to ask of the console; status: "ready" when it is plugged in, else "offline"). */
  platform: "playstation" | "xbox" | "capture";
  kind: "PS5" | "PS4" | "Xbox" | "HDMI";
  model: string;                 // "PlayStation 5", "Xbox Series X"...
  /** Xbox only: remote play is turned off in the console's settings. */
  streamingOff?: boolean;
  /** Capture card only: what it is asked for. format: an id of CardOffer.formats, "" for the best.
   *  sound: "" for the card's own, "none", or an id of CardOffer.sounds. */
  card?: { format: string; sound: string; range: "auto" | "limited" | "full"; matrix: "auto" | "601" | "709" | "2020" };
  /** Paired with this PC: required before streaming. */
  registered: boolean;
  status: ConsoleStatus;
  /** Last known address, empty when never seen. */
  host: string;
  /** true when the address was typed by the user instead of discovered. */
  manual: boolean;
  firmware: string;
  runningApp: { name: string; titleId: string } | null;
  /** Epoch ms, 0 = never. */
  lastSeen: number;
  defaultProfileId: string | null;
  pinned: boolean;
  /** Set aside by the user: the interface keeps it out of every list (see store.js) and
   *  only offers to bring it back. The host remembers it across discoveries. */
  hidden: boolean;
  /** Linked through PSN, so it can be reached from outside the home network. */
  internetPlay: boolean;
  lastSession: SessionSummary | null;
}

export interface CardOffer {
  formats: Array<{ id: string; width: number; height: number; fps: number; pixels: string; hdr: boolean; compressed: boolean }>;
  /** The one taken when the format is "", and the one in use while it is played. */
  best: string | null;
  running: string | null;
  /** The sound inputs of Windows; the one that is part of the card ("" when none is), and
   *  whether the card gives its sound with its pictures instead. */
  sounds: DeviceChoice[];
  ownSound: string;
  soundWithPictures: boolean;
  problem: "missing" | "inUse" | "refused" | "failed" | null;
}

export interface SessionSummary {
  startedAt: number;       // epoch ms
  durationSec: number;
  profileName: string;
  avgLatencyMs: number;
  lossPct: number;
  avgBitrateMbps: number;
}

export interface GamesState {
  /** The user wants them ("home.games") and is not in streamer mode; both lists are empty otherwise. */
  shown: boolean;
  /** linked: PlayStation's list takes a sign-in of its own ("games.link"); Xbox's comes with the account. */
  playstation: GameList;
  xbox: GameList;
}

export interface GameList {
  linked: boolean;
  /** The service has answered at least once. */
  told: boolean;
  /** The last played first, twelve at most. */
  list: PlayedGame[];
}

export interface PlayedGame {
  id: string;
  name: string;
  lastPlayed: number;      // epoch ms, 0: not told
  playedSec: number;       // 0: not told (Xbox)
  /** The address of its official picture, kept on this PC; "": there is none. */
  picture: string;
}

export interface PsnState {
  /** Tokens are held. Back to false when Sony refuses the saved session (the host clears the
   *  tokens; hasAccountId stays true). */
  signedIn: boolean;
  /** An account id is known (enough for pairing on the home network). */
  hasAccountId: boolean;
  /** Epoch ms, 0 when not signed in: the access token's, renewed about every hour, not the end
   *  of the link (the interface shows no date). */
  tokenExpiresAt: number;
}

export interface Controller {
  id: number;
  name: string;
  kind: "dualsense" | "dualsense_edge" | "dualshock4" | "xbox" | "switch" | "generic";
  connection: "usb" | "bluetooth" | "unknown";
  /** 0..100, -1 unknown. */
  batteryPct: number;
  charging: boolean;
  features: { rumble: boolean; triggerEffects: boolean; touchpad: boolean; motion: boolean; haptics: boolean; led: boolean };
}

export type StreamPhase =
  | "idle" | "waking" | "connecting" | "pin" | "streaming" | "reconnecting" | "ending" | "error";

export interface StreamState {
  phase: StreamPhase;
  consoleId: string | null;
  profileId: string | null;
  startedAt: number;                     // epoch ms, 0 when idle
  /** Human readable, already translated; set when phase is "error". */
  error: { code: string; message: string; canRetry: boolean } | null;
  /** phase "pin": the previous code was refused. */
  pinIncorrect: boolean;
  /** phase "reconnecting": which attempt is running, out of how many. */
  reconnect: { attempt: number; max: number } | null;
  /** Side-by-side comparison of the received picture and the upscaled one. */
  compare: { enabled: boolean; split: number };
  /** What is really received, read from the bitstream. codec: "h264", "hevc", or how a capture
   *  card hands its pictures over ("NV12", "YUY2", "MJPEG", "P010"...). bits: its colour depth; hdr: shown as
   *  HDR (false for a PS5's HDR10 picture asked for its 10 bits alone, shown as SDR). */
  video: { width: number; height: number; fps: number; codec: string; hdr: boolean; bits: 8 | 10 } | null;
  /** model: DLSS only, the model in use ("K", "L", "M"), otherwise "". The label already says it. */
  upscaler: { id: string; label: string; model?: string; active: boolean; outWidth: number; outHeight: number };
  /** What the display receives: an HDR10 picture or an SDR one, 8 or 10 bits per colour.
   *  rtxHdr: that HDR picture is made from an SDR stream by RTX Video HDR. reflex: NVIDIA
   *  Reflex is in use for this stream ("display.reflex"). */
  output: { hdr: boolean; bits: 8 | 10; rtxHdr: boolean; reflex?: boolean };
  audio: { volume: number; muted: boolean };
  mic: { available: boolean; connected: boolean; muted: boolean };
  recording: { active: boolean; seconds: number; file: string | null };
  /** The console is showing its on-screen keyboard. */
  keyboard: { open: boolean; text: string };
  fullscreen: boolean;
  /** The mouse is captured for the game (the UI is not receiving pointer input). */
  mouseCaptured: boolean;
  /** The lookout ("Vigie", settings "watch.*"): set by `stream.watch` or its shortcut while the
   *  user does something else, it tells them when the controller rumbles, the picture changes
   *  for good or sound comes back, then stops (it also stops at the first button of the game).
   *  since: when it was set (epoch ms, 0 when not). watching: what it really watches right now
   *  (a picture that moves too much is given up two seconds after setting it). fired: what it
   *  last saw, until the user takes the game back or sets it again ("lost": the connection
   *  dropped while it was set; "ended": the console closed the session by itself). The host
   *  also tells the user through Windows (notification, taskbar, sound) when its window is
   *  not in front. */
  watch: {
    armed: boolean;
    since: number;
    watching: { rumble: boolean; picture: boolean; sound: boolean };
    fired: { reason: "rumble" | "picture" | "sound" | "lost" | "ended"; at: number } | null;
  };
  /** "card": a capture card. Its statistics have no latencyMs nor bitrateMbps (0). */
  via: "lan" | "internet" | "card";
  /** What this session carries ("session.media"): the console can be asked to keep the
   *  picture, the sound or both for itself. */
  media: { audio: boolean; video: boolean };
  /** What was asked of the console, which is free to send less (0: unknown). StreamStats
   *  carries what really arrives. */
  requested: { bitrateKbps: number };
}

/** Event "stream.stats", about 4 times per second while streaming. */
export interface StreamStats {
  fps: number;
  bitrateMbps: number;
  latencyMs: number;        // round trip to the console
  jitterMs: number;
  lossPct: number;
  framesLost: number;       // total since start
  framesDropped: number;    // dropped locally (late), total
  decodeMs: number;
  upscaleMs: number;
  renderMs: number;
  /** Frame generation ("image.frameGen"): pictures computed by the host between the console's.
   *  displayFps: pictures shown per second, generated ones included (equals `fps` when off).
   *  frameGen: pictures shown for each of the stream's, 1 when none; not always a whole number
   *  (2.4 on a 144 Hz display).
   *  frameGenDelayMs: the delay the generation adds, the time to compute included; 0 when off.
   *  frameGenEngine: "distalink" or "nvidia", "" when off. frameGenCarried, frameGenFrozen: of
   *  the refreshes, the shares given a picture made past the last one received, and nothing new.
   *  A host that does not generate pictures leaves them out: read as fps / 1 / 0. */
  displayFps?: number;
  frameGen?: number;
  frameGenDelayMs?: number;
  frameGenEngine?: "" | "distalink" | "nvidia";
  frameGenCarried?: number;
  frameGenFrozen?: number;
  /** From a picture's arrival to the refresh of the display that shows it (0: not known), and
   *  the share of the pictures shown just as long as they should be over the last second (below 0:
   *  not known). */
  displayDelayMs?: number;
  evenness?: number;
  /** Frame generation following the game ("image.frameGenCadence"): pictures per second the
   *  game itself produces, when the host found that the console sends each of them several
   *  times (a 30 per second game inside a 60 per second stream); 0 or absent otherwise. The
   *  generated pictures are then spread between two pictures of the game, and
   *  frameGenDelayMs says what that costs. */
  gameFps?: number;
  /** 0..100 overall health, with the same thresholds the host uses for its own decisions. */
  health: number;
  healthLabel: "excellent" | "good" | "unstable" | "poor";
}

// --------------------------------------------------------------- commands

export interface Commands {
  /** First call. Returns the complete state. */
  "app.ready": { args: void; result: AppState };
  "system.probeGraphics": { args: void; result: void };
  "app.window": { args: { action: "minimize" | "maximize" | "restore" | "close" | "toggleFullscreen" }; result: void };
  "app.openPath": { args: { kind: "logs" | "captures" | "data" }; result: void };
  "app.openExternal": { args: { url: string }; result: void };
  /** Shows the system's folder picker, or its file picker when `file` says of what kind
   *  ("*.cube"). `path` is null when the user cancelled. */
  "app.pickFolder": { args: { title?: string; initial?: string; file?: string }; result: { path: string | null } };
  /** NVIDIA Video Frame Generation: has its files fetched from NVIDIA (AppInfo.vfg tells how it
   *  goes), once the user has accepted NVIDIA's licence. Error: card (none that runs it). */
  "vfg.install": { args: { licenceAccepted: true }; result: void };
  "vfg.cancel": { args: void; result: void };
  /** Deletes them; "image.frameGenEngine" goes back to Distalink's own. */
  "vfg.remove": { args: void; result: void };
  /** DLSS 5: its library again, after a failure (AppInfo.dlss5 tells how it goes). Error: card
   *  (none that runs it). */
  "dlss5.fetch": { args: void; result: void };
  /** The library the user has instead (nvngx_dlssnr.dll): checked, and a copy kept. */
  "dlss5.add": { args: { path: string }; result: void };
  /** Deletes it, and it does not come back until DLSS 5 is chosen again; "image.upscaler" goes
   *  back to its default when it was "dlss5". */
  "dlss5.remove": { args: void; result: void };
  "app.quit": { args: void; result: void };
  /** Starts a sign-in to the Microsoft account (the code arrives in xbox.login). */
  "xbox.login": { args: void; result: void };
  "xbox.loginCancel": { args: void; result: void };
  /** Forgets the account; its consoles leave the list. Error: busy (an Xbox stream is on). */
  "xbox.logout": { args: void; result: void };
  /** Asks Xbox Live for the consoles' states again. */
  "xbox.refresh": { args: void; result: void };
  /** What this PC could take a picture from: capture cards first (`card`, a guess), then webcams
   *  and the like. Nothing is opened. consoleId: it is already among the consoles. */
  "cards.list": { args: void; result: Array<{ id: string; name: string; card: boolean; consoleId: string | null }> };
  "cards.add": { args: { id: string }; result: { consoleId: string } };
  /** What a card offers. It is opened for a moment for that, unless it is being played. */
  "cards.offer": { args: { consoleId: string }; result: CardOffer };
  /** Asks GitHub now (the answer arrives in app.update). With "system.updates" on "install",
   *  a version found starts downloading. */
  "app.update.check": { args: void; result: void };
  /** Installs the version found: downloads it if needed, then closes the application, which
   *  the installer starts again. Errors: busy (a stream is on), unsupported (canInstall false),
   *  invalid_state (nothing to install). */
  "app.update.install": { args: void; result: void };
  /** The patch notes. fetch "yes": GitHub is asked (unless it answered in the last ten
   *  minutes); "auto": the same, but only when automatic checks are allowed; "no": the copy
   *  kept from the last time. */
  "app.releaseNotes": { args: { fetch: "no" | "auto" | "yes" }; result: ReleaseNotesResult };

  "settings.set": { args: { key: string; value: SettingValue }; result: void };
  /** Without key: everything. */
  "settings.reset": { args: { key?: string }; result: void };
  /** Stores an opaque UI value (appearance, layout...).
   *  One key is also read by the host: "host.frame" = { background: "#RRGGBB", dark: boolean }.
   *  `background` is the page's ground colour: the host paints it behind the interface (visible
   *  for an instant while the window is resized), `dark` selects the dark window frame.
   *  Send it at start-up and whenever the theme changes. */
  "ui.set": { args: { key: string; value: unknown }; result: void };
  /** While streaming: true when a panel that needs the pointer is open (quick menu, dialog). */
  "ui.overlay": { args: {
    interactive: boolean;
    /** false: the page shows nothing. During a stream the host then hides it (no memory for its
     *  picture, no work) until it says otherwise or the pointer moves ("pointer"). Default true. */
    visible?: boolean;
    /** false: the pointer over the picture is hidden too, while the page is. Default true. */
    pointer?: boolean;
  }; result: void };

  // --- what is behind the page
  /** Which console's picture is behind the page, and how dark each edge is. Remembered with
   *  `home` ("host.scene"): the next start shows it before the page is there. */
  "scene.show": { args: { console: string; look: SceneLook; fade?: number; home?: boolean }; result: void };
  /** The user's own background picture: picked in a dialog, or given as a data: address, or removed.
   *  Once picked (or given with `use`) it becomes the one shown ("scene.background"). */
  "scene.choose": { args: { remove?: boolean; data?: string; use?: boolean }; result: { chosen: boolean } };
  /** The picture behind the page goes through all a stream's would: received at the left of
   *  `split` (a share of the window's width), shown at its right. Refused ("busy") during a stream. */
  "preview.start": { args: { split: number }; result: void };
  "preview.split": { args: { split: number }; result: void };
  "preview.stop": { args: void; result: void };

  /** id "" (or unknown): creates a custom profile from name and values. Otherwise updates
   *  that profile with the values given (the others are kept): name and values of a custom
   *  one, values only of a built-in one, which keeps its name. */
  "profiles.save": { args: { profile: Pick<Profile, "id" | "name"> & { values: Record<string, SettingValue> } }; result: { id: string } };
  "profiles.duplicate": { args: { id: string }; result: { id: string } };
  /** Custom profiles only. Deleting the default one puts "session.defaultProfile" back. */
  "profiles.delete": { args: { id: string }; result: void };
  /** Built-in profiles only: back to the values of the schema. */
  "profiles.reset": { args: { id: string }; result: void };

  "consoles.scan": { args: void; result: void };
  "consoles.addManual": { args: { host: string }; result: void };
  "consoles.update": { args: { id: string; patch: Partial<Pick<Console, "name" | "pinned" | "hidden" | "defaultProfileId">> & { host?: string; card?: Partial<Console["card"]> } }; result: void };
  "consoles.remove": { args: { id: string }; result: void };
  "consoles.wake": { args: { id: string }; result: void };
  /** Pairing. The 8 digit code comes from the console: Settings > System > Remote Play > Link Device. */
  "consoles.register": { args: { id?: string; host?: string; pin: string; consolePin?: string }; result: void };
  "consoles.registerCancel": { args: void; result: void };

  /** Opens Sony's sign-in page in a separate native window. Resolves when the window closes. */
  /** cancelled: the user closed the window. false after a failure, which the host reports
   *  itself (toast); absent from hosts that do not tell the two apart. */
  "psn.login": { args: void; result: { signedIn: boolean; cancelled?: boolean } };
  "psn.logout": { args: void; result: void };
  /** Opens the list of games of the PlayStation account, on Sony's page in a window of its own.
   *  "psn.login" does it too when Sony has nothing left to ask. */
  "games.link": { args: void; result: { linked: boolean; cancelled: boolean } };
  /** Manual alternative: the base64 account id (as shown by other Remote Play tools). */
  "psn.setAccountId": { args: { accountId: string }; result: void };

  /** profileId: only when the user asked for a particular profile. Left out, the host picks:
   *  through PSN the one of "session.internetProfile" when set, else the console's own, else
   *  the default one.
   *  wake: true wakes a console in rest mode first even when "session.wakeOnConnect" is off
   *  (the "wake and play" buttons); left out, that setting decides. */
  "stream.start": { args: { consoleId: string; profileId?: string; via?: "auto" | "lan" | "internet"; wake?: boolean }; result: void };
  "stream.stop": { args: { sleep?: boolean }; result: void };
  "stream.sendPin": { args: { pin: string }; result: void };
  "stream.button": { args: { button: "ps" | "share" | "options" | "touchpad"; action?: "tap" | "down" | "up" }; result: void };
  "stream.goHome": { args: void; result: void };
  "stream.keyboard": { args: { action: "set" | "accept" | "reject"; text?: string }; result: void };
  "stream.screenshot": { args: void; result: { file: string } };
  /** Recording, the replay buffer and the microphone are not built yet: the host answers
   *  "not_implemented" to these three, and the page has no control that calls them (the
   *  `recording` and `mic` slices of StreamState stay inactive). */
  "stream.record": { args: { action: "start" | "stop" }; result: void };
  "stream.replaySave": { args: void; result: { file: string } };
  "stream.mic": { args: { action: "toggle" | "mute" | "unmute" }; result: void };
  "stream.compare": { args: { enabled: boolean; split?: number }; result: void };
  /** Asked while the page holds an interactive overlay (the quick menu), the capture starts
   *  when that overlay closes. Error "unavailable" when the mouse has no role ("mouse.mode"). */
  "stream.captureMouse": { args: { enabled: boolean }; result: void };
  /** Without `muted`: toggles. The result is in StreamState.audio.muted. */
  "stream.mute": { args: { muted?: boolean }; result: void };
  /** Sets the lookout or calls it off (without `enabled`: toggles); the result is in
   *  StreamState.watch. Error "not_streaming" when there is no stream to watch. */
  "stream.watch": { args: { enabled?: boolean }; result: void };

  "controllers.rumbleTest": { args: { id: number }; result: void };
  /** While enabled the host sends "controllers.state" events. */
  "controllers.testMode": { args: { enabled: boolean }; result: void };

  "net.diagnose": { args: { consoleId?: string; host?: string }; result: void };

  "captures.list": { args: void; result: Capture[] };
  /** The address of a small version of a screenshot (640 x 360 at most), made the first time. */
  "captures.small": { args: { file: string }; result: { url: string } };
  "captures.reveal": { args: { file: string }; result: void };
  "captures.delete": { args: { file: string }; result: void };

  "logs.tail": { args: { lines?: number }; result: LogLine[] };
}

export interface Capture {
  file: string;
  name: string;
  kind: "screenshot" | "video";
  sizeBytes: number;
  createdAt: number;
  /** Small preview as a URL the page can load, or null. */
  thumbnail: string | null;
}

/** Shades over the picture behind the page, from each edge of the window: how dark it is at the
 *  edge, how dark at a first distance, that distance, and the distance where it ends (0 to 1). */
export interface SceneLook {
  left: [number, number, number, number];
  right: [number, number, number, number];
  top: [number, number, number, number];
  bottom: [number, number, number, number];
  /** Dark all over (0 to 1), soft (0 to 1), its colours (1: all of them). */
  veil?: number;
  blur?: number;
  colour?: number;
}

export interface LogLine { time: number; level: "error" | "warning" | "info" | "debug"; source: string; message: string }

// ----------------------------------------------------------------- events

export interface Events {
  /** Partial AppState: every top-level key present replaces that slice. */
  "state": Partial<AppState>;
  "stream.stats": StreamStats;
  /** The vibrations to show at the edges of the picture ("input.visualRumble"): what the
   *  console asks of the controller's two motors, 0 to 1 (left: the heavy one), sent each time
   *  it changes while there is a reason to show it (the setting, and with "auto" no controller
   *  in the player's hands rendering it). { left: 0, right: 0 } ends them. */
  "stream.rumble": { left: number; right: number };
  /** A capture card was plugged in or taken away: "cards.list" has changed. */
  "cards": Record<string, never>;
  /** Short message to show to the user. `message` is already translated. */
  "toast": { level: "info" | "success" | "warning" | "error"; message: string; action?: { label: string; cmd: keyof Commands; args?: object } };
  /** A keyboard shortcut handled by the host that concerns the interface. */
  "hotkey": { action: "quickMenu" | "hud" | "escape" };
  /** What a controller asks of the interface. again: the button is still held (directions repeat
   *  faster and faster, "back" once). "scroll" is the right stick, from -1 to 1. */
  "pad":
    | { action: "up" | "down" | "left" | "right" | "accept" | "back" | "extra" | "more" | "previous" | "next" | "pageUp" | "pageDown" | "menu"; again: boolean }
    | { action: "scroll"; amount: number };
  /** The pointer moved over the picture, or the main button was pressed on it, while the page
   *  was hidden: the host has just shown it. */
  "pointer": { pressed: boolean };
  /** The cost of the enlargement chosen, on the picture of `preview.start`. */
  "preview":
    | { measuring: true }
    | { measuring: false; upscaler: string; upscaleMs: number; sourceWidth: number; sourceHeight: number; outWidth: number; outHeight: number };
  "controllers.state": ControllerSnapshot;
  "regist.state": { state: "running" | "success" | "failed" | "canceled"; message?: string; consoleId?: string };
  "net.diag": NetDiagnostic;
  "log": LogLine;
}

export interface ControllerSnapshot {
  id: number;
  /** PSR_BUTTON_* bit mask: cross=1, circle=2, square=4, triangle=8, left=16, right=32, up=64, down=128,
   *  L1=256, R1=512, L3=1024, R3=2048, options=4096, share=8192, touchpad=16384, ps=32768. */
  buttons: number;
  l2: number; r2: number;                     // 0..255
  lx: number; ly: number; rx: number; ry: number;   // -1..1
  touches: { x: number; y: number }[];       // 0..1
  gyro: [number, number, number];
  accel: [number, number, number];
}

export interface NetDiagnostic {
  phase: "running" | "done" | "failed";
  progress: number;          // 0..1
  step: string;              // translated label of the current step
  result?: {
    /** Something answered: the console's Remote Play service, or at least a ping. */
    reachable: boolean;
    /** "ping": latency, jitter and samples are network round trips. "discovery": the console
     *  did not answer pings, only the loss is known (latencyMs and jitterMs are null, samples
     *  is empty). */
    method: "ping" | "discovery";
    latencyMs: number | null; jitterMs: number | null; lossPct: number;
    link: string;            // "Ethernet 1 Gb/s", "Wi-Fi 5 GHz 866 Mb/s"
    mtu: number;
    verdict: "excellent" | "good" | "unstable" | "poor";
    advice: string[];        // translated, most important first
    samples: number[];       // round trips in ms, for a small chart
  };
}
