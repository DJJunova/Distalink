// The games last played on the account of the console shown, beside the consoles: their official
// pictures, as PlayStation Network and Xbox Live give them (the host keeps them on this PC).
// Neither service can start a game from afar: choosing one goes to the console.
import { html, useEffect, useRef, useState } from '../lib/preact.js';
import { useApp } from '../store.js';
import { t } from '../lib/i18n.js';
import { fmtAgo, fmtDuration } from '../lib/format.js';
import { run } from '../lib/actions.js';
import { psnLogin } from './accounts.js';
import { Icon } from './icon.js';

const ACCOUNTS = { PS5: 'playstation', PS4: 'playstation', Xbox: 'xbox' };

function Game({ game, onGo, name }) {
  const [broken, setBroken] = useState(false);
  const time = game.playedSec >= 60 ? t('games.time', { duration: fmtDuration(game.playedSec) }) : '';
  return html`<button type="button" class="card card--game" title=${[game.name, time, t('games.go', { name })].filter(Boolean).join('\n')} onClick=${onGo}>
    <span class="card-pic">${game.picture && !broken
      ? html`<img src=${game.picture} alt="" width="256" height="256" decoding="async" loading="lazy" onError=${() => setBroken(true)} />`
      : html`<span class="game-none" aria-hidden="true">${[...game.name][0]}</span>`}</span>
    <span class="card-name truncate">${game.name}</span>
    <span class="card-sub truncate">${game.lastPlayed > 0 ? fmtAgo(game.lastPlayed) : ' '}</span>
  </button>`;
}

/** Sony's list of games takes the user's agreement once, on Sony's page. */
function Invite() {
  const signedIn = useApp((s) => s.psn.signedIn);
  const [busy, setBusy] = useState(false);
  const link = async () => {
    if (busy) return;
    setBusy(true);
    // (signing in to the account opens its list of games too)
    await (signedIn ? run('games.link') : psnLogin());
    setBusy(false);
  };
  return html`<div class="games games--none" data-region="games"><button type="button" class="card card--link" aria-disabled=${busy ? 'true' : null} title=${t('games.link.help')} onClick=${link}>
    <span class="card-pic">${busy ? html`<span class="spinner spinner--lg" />` : html`<${Icon} name="gamepad" size=${34} />`}</span>
    <span class="card-name truncate">${t('games.title')}</span>
    <span class="card-sub truncate">${t('games.link')}</span>
  </button></div>`;
}

/** The wheel moves the row sideways: there is nothing to scroll up or down there. */
function useSideways(ref, active) {
  useEffect(() => {
    const row = ref.current;
    if (!active || !row) return undefined;
    let target = null;
    const wheel = (e) => {
      if (e.ctrlKey || Math.abs(e.deltaY) <= Math.abs(e.deltaX)) return;
      const step = e.deltaMode === 1 ? e.deltaY * 40 : e.deltaY;
      const { motion } = document.documentElement.dataset;
      target = Math.max(0, Math.min(row.scrollWidth - row.clientWidth, (target === null ? row.scrollLeft : target) + step));
      row.scrollTo({ left: target, behavior: motion === 'reduced' || motion === 'none' ? 'instant' : 'smooth' });
    };
    const end = () => {
      target = null;
    };
    row.addEventListener('wheel', wheel, { passive: true });
    row.addEventListener('scrollend', end);
    return () => {
      row.removeEventListener('wheel', wheel);
      row.removeEventListener('scrollend', end);
    };
  }, [active]);
}

export function RecentGames({ cons, onGo }) {
  const games = useApp((s) => s.games);
  const ref = useRef(null);
  const account = games.shown ? ACCOUNTS[cons.kind] : null;
  const of = account ? games[account] : null;
  const list = of && of.linked ? of.list : [];
  useSideways(ref, list.length > 0);
  if (account === 'playstation' && !of.linked && cons.registered) return html`<${Invite} />`;
  if (!list.length) return null;
  return html`<section class="games" aria-label=${t('games.title')} data-region="games">
    <h2 class="games-head">${t('games.title')}</h2>
    <div class="games-row" ref=${ref}>${list.map((game) => html`<${Game} key=${game.id} game=${game} name=${cons.name} onGo=${() => onGo(cons)} />`)}</div>
  </section>`;
}
