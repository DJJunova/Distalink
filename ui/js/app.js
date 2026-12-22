// Root component: picks the full-window view from the stream phase and hosts the
// overlays shared by every view (toasts, dialogs, command palette, dev panel).
import { html, useEffect, useEvent } from './lib/preact.js';
import { useApp, useSession, setSession, sessionStore } from './store.js';
import { useLang } from './lib/i18n.js';
import { useTrack, viewFor } from './lib/stream-track.js';
import { syncOverlay } from './lib/overlay.js';
import { dialogStore } from './lib/dialogs.js';
import { useStoreValue } from './lib/mini-store.js';
import { isMock } from './bridge.js';
import { Toaster } from './components/toaster.js';
import { DialogHost } from './components/modal.js';
import { CommandPalette } from './components/palette.js';
import { DevPanel } from './components/dev-panel.js';
import { XboxLoginDialog } from './components/xbox.js';
import { WhatsNew } from './components/whats-new.js';
import { Shell } from './screens/shell.js';
import { ConnectView } from './screens/connect.js';
import { StreamView } from './screens/stream.js';

export function App() {
  const lang = useLang();
  const phase = useApp((s) => (s.stream ? s.stream.phase : 'idle'));
  const fullscreen = useApp((s) => !!s.stream && s.stream.fullscreen === true);
  const track = useTrack();
  const restarting = useSession((s) => s.restarting);
  const paletteOpen = useSession((s) => s.paletteOpen);
  const streamPanel = useSession((s) => s.streamPanel);
  const dialogs = useStoreValue(dialogStore);
  const view = viewFor(phase, track, restarting);
  const sessionActive = phase !== 'idle' || !!restarting;
  // Only the bare in-game layer hands the keyboard to the host; everything else needs it.
  const interactive = view !== 'stream' || streamPanel || dialogs.length > 0;

  useEffect(() => {
    document.documentElement.dataset.view = view;
    if (view !== 'shell') setSession({ paletteOpen: false });
  }, [view]);

  useEffect(() => {
    syncOverlay(interactive, sessionActive);
  }, [interactive, sessionActive]);

  // A picture that fills the screen is not a window to drag by its title bar.
  useEffect(() => {
    if (fullscreen) document.documentElement.dataset.fullscreen = 'true';
    else delete document.documentElement.dataset.fullscreen;
  }, [fullscreen]);

  useEvent('keydown', (e) => {
    const key = e.key.toLowerCase();
    if ((e.ctrlKey || e.metaKey) && !e.shiftKey && !e.altKey && key === 'k') {
      e.preventDefault();
      if (view === 'shell') setSession({ paletteOpen: !sessionStore.get().paletteOpen });
    } else if (e.ctrlKey && e.shiftKey && key === 'd' && isMock()) {
      e.preventDefault();
      setSession({ devOpen: !sessionStore.get().devOpen });
    }
  });

  return html`<div class="app-root" key=${lang}>
    ${view === 'shell' ? html`<${Shell} />` : null}
    ${view === 'connect' ? html`<${ConnectView} />` : null}
    ${view === 'stream' ? html`<${StreamView} />` : null}
    ${paletteOpen && view === 'shell' ? html`<${CommandPalette} />` : null}
    ${view === 'shell' ? html`<${WhatsNew} />` : null}
    <${DialogHost} />
    <${XboxLoginDialog} />
    <${Toaster} />
    <${DevPanel} />
  </div>`;
}
