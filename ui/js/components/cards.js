// Capture cards: those plugged into this PC, to be added to the consoles, and what one is asked
// for (its format, its sound, its colours).
import { html, useEffect, useState } from '../lib/preact.js';
import { on } from '../bridge.js';
import { useApp } from '../store.js';
import { t, typo } from '../lib/i18n.js';
import { fmtFps, fmtResName } from '../lib/format.js';
import { run, updateConsole } from '../lib/actions.js';
import { Button, Spinner } from './ui.js';
import { Icon } from './icon.js';
import { Select } from './popover.js';

const Row = ({ id, name, help, children }) =>
  html`<div class="r r--under"><div class="r-text"><span class="r-name" id=${id}>${name}</span>${help ? html`<span class="r-help">${help}</span>` : null}</div><div class="r-ctl">${children}</div></div>`;

// ------------------------------------------------------------------ those plugged in
/**
 * What the PC could take a picture from. A webcam is one of them for Windows: only what looks
 * like a capture card is shown at first, the rest is a press away.
 * @param onPick (consoleId) => void: a card added, or one that already was
 */
export function PluggedCards({ onPick }) {
  const [list, setList] = useState(null);
  const [all, setAll] = useState(false);
  const [busy, setBusy] = useState('');
  // (a card added or gone changes the consoles: looked at again)
  const known = useApp((s) => s.consoles.filter((c) => c.platform === 'capture').map((c) => `${c.id}${c.status}`).join());
  useEffect(() => {
    let there = true;
    const look = () => run('cards.list', undefined, { silent: true }).then((res) => there && setList(res.ok ? res.result : []));
    look();
    const off = on('cards', look);
    return () => {
      there = false;
      off();
    };
  }, [known]);
  if (!list) return null;
  const cards = list.filter((d) => d.card);
  const others = list.filter((d) => !d.card);
  const shown = all ? list : cards;
  const pick = async (device) => {
    if (device.consoleId) {
      onPick(device.consoleId);
      return;
    }
    setBusy(device.id);
    const res = await run('cards.add', { id: device.id });
    setBusy('');
    if (res.ok) onPick(res.result.consoleId);
  };
  return html`<section class="stack">
    <p class="field-label">${t('cards.title')}</p>
    ${shown.length
      ? html`<div class="rows">${shown.map(
          (d) => html`<div class="r" key=${d.id}>
            <span class="r-icon"><${Icon} name=${d.card ? 'monitor' : 'camera'} size=${24} /></span>
            <div class="r-text"><span class="r-name">${d.name}</span><span class="cons-sub">${t(d.card ? 'cards.kind' : 'cards.other')}</span></div>
            <div class="r-ctl"><${Button} variant=${d.consoleId || !d.card ? 'soft' : 'primary'} icon=${d.consoleId ? 'check' : 'plus'} busy=${busy === d.id} onClick=${() => pick(d)}>${d.consoleId ? t('find.already') : t('common.add')}<//></div>
          </div>`,
        )}</div>`
      : null}
    <p class="field-help">${t(cards.length ? 'cards.help' : 'cards.none')}</p>
    ${others.length && !all ? html`<div><${Button} size="sm" variant="ghost" icon="camera" onClick=${() => setAll(true)}>${t('cards.showAll')}<//></div>` : null}
  </section>`;
}

// ------------------------------------------------------------------ what one offers
const NOTHING = { formats: [], sounds: [], problem: 'failed' };

/** What a card offers, asked of the host (which opens it for a moment when it is not in use). */
function useOffer(cons, live) {
  const [offer, setOffer] = useState(null);
  const [times, again] = useState(0);
  // (what is played says when the card has taken another format)
  const playing = useApp((s) => (live && s.stream.video ? `${s.stream.video.width}x${s.stream.video.height}@${s.stream.video.fps}${s.stream.video.codec}` : ''));
  useEffect(() => {
    let there = true;
    // (a driver that does not answer: the page does not wait for it for ever)
    const late = setTimeout(() => there && setOffer((o) => o || NOTHING), 10000);
    run('cards.offer', { consoleId: cons.id }, { silent: true }).then((res) => {
      clearTimeout(late);
      if (there) setOffer(res.ok ? res.result : NOTHING);
    });
    return () => {
      there = false;
      clearTimeout(late);
    };
  }, [cons.id, cons.status, live, playing, times]);
  // Something was wrong, another program had it for example: seen again when the user comes back.
  const wrong = !!offer && !!offer.problem;
  useEffect(() => {
    if (!wrong) return undefined;
    const back = () => again((n) => n + 1);
    window.addEventListener('focus', back);
    return () => window.removeEventListener('focus', back);
  }, [wrong]);
  return offer;
}

const formatName = (f) => `${f.width} × ${f.height} · ${fmtFps(f.fps)}`;
const shortName = (f) => `${fmtResName(f.height)}, ${fmtFps(f.fps)}`;
const pixelsName = (f) => (f.hdr ? t('cards.format.hdr') : f.compressed ? t('cards.format.compressed') : f.pixels);

/** short: where there is little room (the size in full is then on the line below). */
function formatChoices(offer, value, short = false) {
  const formats = offer ? offer.formats : [];
  const best = formats.find((f) => f.id === offer.best);
  const list = [{ value: '', label: best && !short ? t('cards.format.autoIs', { format: shortName(best) }) : t('cards.auto') }, ...formats.map((f) => ({ value: f.id, label: (short ? shortName : formatName)(f), sub: pixelsName(f), badge: f.hdr ? 'HDR' : null }))];
  // (chosen when the card was on a faster port, or not opened yet: still the choice)
  if (value && !list.some((o) => o.value === value)) list.push({ value, label: value.replace('x', ' × ').replace('@', ' · ').replace(/:.*/, ` ${t('unit.fps')}`), sub: value.split(':')[1] });
  return list;
}

const levelChoices = () => ['auto', 'limited', 'full'].map((value) => ({ value, label: t(value === 'auto' ? 'cards.auto' : `cards.levels.${value}`) }));
const matrixChoices = () => ['auto', '709', '601', '2020'].map((value) => ({ value, label: t(value === 'auto' ? 'cards.auto' : `cards.matrix.${value}`) }));

function soundChoices(offer, value) {
  const own = offer && (offer.ownSound || (offer.soundWithPictures ? t('cards.sound.with') : ''));
  const list = [
    { value: '', label: t('cards.sound.own'), sub: offer ? own || t('cards.sound.notFound') : null },
    ...(offer ? offer.sounds.map((s) => ({ value: s.id, label: s.name })) : []),
    { value: 'none', label: t('cards.sound.none') },
  ];
  if (value && !list.some((o) => o.value === value)) list.push({ value, label: t('cards.sound.gone') });
  return list;
}

/** The settings of a card, on its page. */
export function CardSettings({ cons }) {
  const live = useApp((s) => s.stream.consoleId === cons.id && s.stream.phase === 'streaming');
  const offer = useOffer(cons, live);
  const { card } = cons;
  const set = (patch) => updateConsole(cons.id, { card: patch });
  const problem = offer && offer.problem ? t(`cards.problem.${offer.problem}`) : '';
  return html`
    <${Row} id="c-format" name=${t('cards.format')} help=${offer ? problem || t('cards.format.help') : html`<${Spinner} /> ${t('cards.asking')}`}><${Select} value=${card.format} options=${formatChoices(offer, card.format)} labelledBy="c-format" onChange=${(format) => set({ format })} /><//>
    <${Row} id="c-sound" name=${t('cards.sound')} help=${t('cards.sound.help')}><${Select} value=${card.sound} options=${soundChoices(offer, card.sound)} labelledBy="c-sound" onChange=${(sound) => set({ sound })} /><//>
    <${Row} id="c-levels" name=${t('cards.levels')} help=${t('cards.levels.help')}><${Select} value=${card.range} options=${levelChoices()} labelledBy="c-levels" onChange=${(range) => set({ range })} /><//>
    <${Row} id="c-matrix" name=${t('cards.matrix')} help=${t('cards.matrix.help')}><${Select} value=${card.matrix} options=${matrixChoices()} labelledBy="c-matrix" onChange=${(matrix) => set({ matrix })} /><//>`;
}

/** The same in the menu over the game, line by line. `Line` and `Pick` are the menu's own. */
export function CardLines({ cons, Line, Pick }) {
  const offer = useOffer(cons, true);
  const { card } = cons;
  const set = (patch) => updateConsole(cons.id, { card: patch });
  const running = offer && offer.formats.find((f) => f.id === offer.running);
  const line = (key, name, value, options, onChange, sub) => html`<${Line} label=${name} sub=${sub}><${Pick} listed=${key === 'format' || key === 'sound'} place="top-start" label=${name} value=${value} options=${options} onChange=${onChange} /><//>`;
  return html`${line('format', t('cards.format'), card.format, formatChoices(offer, card.format, true), (format) => set({ format }), running ? `${formatName(running)}, ${pixelsName(running)}` : null)}
    ${line('sound', t('cards.sound'), card.sound, soundChoices(offer, card.sound), (sound) => set({ sound }))}
    ${line('levels', t('cards.levels'), card.range, levelChoices(), (range) => set({ range }), t('cards.levels.short'))}
    ${line('matrix', t('cards.matrix'), card.matrix, matrixChoices(), (matrix) => set({ matrix }))}
    <p class="ln-note">${typo(t('cards.padNote'))}</p>`;
}
