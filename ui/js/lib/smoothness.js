// What the settings pages add to the settings about smoothness and DLSS 5: a line under some of
// them, the installation of NVIDIA's engine (its files are NVIDIA's: the host fetches them from
// NVIDIA once the user has accepted its licence), and the file DLSS 5 needs (it comes with the
// games that use it: the user points at theirs).
import { t } from './i18n.js';
import { run, setSetting, resetSetting } from './actions.js';
import { askDialog, confirmDialog } from './dialogs.js';
import { getState } from '../store.js';
import { fmtNumber } from './format.js';
import { frameGenInfo, priorityInfo, vfgInfo, isOn } from './framegen.js';

const LICENCE_URL = 'https://www.nvidia.com/en-us/agreements/enterprise-software/nvidia-software-license-agreement/';
const TERMS_URL = 'https://www.nvidia.com/en-us/agreements/enterprise-software/product-specific-terms-for-ai-products/';

const kit = () => (getState().app && getState().app.vfg) || null;

/** Asks for NVIDIA's licence to be accepted, then has the host fetch the files. false: refused. */
export async function installVfg() {
  const vfg = kit();
  const total = fmtNumber(Math.round(((vfg && vfg.totalBytes) || 0) / 1000000));
  for (;;) {
    const answer = await askDialog({
      title: t('vfg.dialog.title'),
      text: t('vfg.dialog.text', { total }),
      bullets: [t('vfg.dialog.where'), t('vfg.dialog.licence'), t('vfg.dialog.remove')],
      focus: 3,
      choices: [
        { id: 'cancel', label: t('common.cancel') },
        { id: 'licence', label: t('vfg.dialog.readLicence') },
        { id: 'terms', label: t('vfg.dialog.readTerms') },
        { id: 'ok', label: t('vfg.dialog.accept'), variant: 'primary' },
      ],
    });
    // (the texts open in the browser, the question stays)
    if (answer === 'licence') await run('app.openExternal', { url: LICENCE_URL });
    else if (answer === 'terms') await run('app.openExternal', { url: TERMS_URL });
    else if (answer !== 'ok') return false;
    else break;
  }
  return (await run('vfg.install', { licenceAccepted: true })).ok;
}

export async function removeVfg() {
  const ok = await confirmDialog({ title: t('vfg.remove.title'), text: t('vfg.remove.text'), confirmLabel: t('vfg.remove') });
  if (ok) await run('vfg.remove');
}

const dlss5Kit = () => (getState().app && getState().app.dlss5) || null;

/** This choice asks for something first: a picture of the user's own, their file of DLSS 5, NVIDIA's licence. */
export function asksFirst(key, value) {
  const { scene } = getState().app;
  if (key === 'scene.background' && value === 'own') return !(scene && scene.ownAt);
  if (key === 'image.upscaler' && value === 'dlss5') return !!dlss5Kit() && !['ready', 'adding'].includes(dlss5Kit().state);
  // (accepted during a stream, NVIDIA's files wait for its end to be fetched)
  if (key === 'image.frameGenEngine' && value === 'nvidia') return !!kit() && !kit().waiting && !['ready', 'downloading'].includes(kit().state);
  return false;
}

/** Has the user point at DLSS 5's library. false: they did not. */
export async function pickDlss5() {
  const picked = await run('app.pickFolder', { file: 'nvngx_dlssnr.dll', title: t('dlss5.pick') });
  const path = picked.ok && picked.result ? picked.result.path : null;
  return !!path && (await run('dlss5.add', { path })).ok;
}

/** Says what DLSS 5 needs, then has the user point at it. false: refused. */
export async function installDlss5() {
  const answer = await askDialog({
    title: t('dlss5.dialog.title'),
    text: t('dlss5.dialog.text'),
    bullets: [t('dlss5.dialog.where'), t('dlss5.dialog.check'), t('dlss5.dialog.remove')],
    focus: 1,
    choices: [
      { id: 'cancel', label: t('common.cancel') },
      { id: 'ok', label: t('dlss5.choose'), variant: 'primary' },
    ],
  });
  return answer === 'ok' && pickDlss5();
}

export async function removeDlss5() {
  const ok = await confirmDialog({ title: t('dlss5.remove.title'), text: t('dlss5.remove.text'), confirmLabel: t('dlss5.remove') });
  if (ok) await run('dlss5.remove');
}

/** What is under the choice of the technology when it is DLSS 5: where its file stands. */
export function dlss5Info({ chosen, app, text }) {
  const kit = chosen && app ? app.dlss5 : null;
  if (!kit) return null;
  const refused = kit.error ? t(`dlss5.error.${kit.error}`) : '';
  if (kit.state === 'adding') return { text: t('dlss5.adding'), tone: 'info' };
  if (kit.state === 'ready') {
    return {
      text: [refused, `${text} ${t('dlss5.ready', { version: kit.version })}`].filter(Boolean).join(' '), tone: refused ? 'warn' : 'info',
      actions: [{ label: t('dlss5.replace'), run: pickDlss5 }, { label: t('dlss5.remove'), run: removeDlss5 }],
    };
  }
  return { text: [refused, t('dlss5.absent')].filter(Boolean).join(' '), tone: 'warn', actions: [{ label: t('dlss5.choose'), run: pickDlss5 }] };
}

/**
 * A setting changed from a page. Three choices need something first: NVIDIA's engine its files
 * (there, or on their way), DLSS 5 its own (the user's), a picture of the user's own that picture (the host asks for it, and
 * makes the choice itself once it has it).
 */
export async function changeSetting(key, value) {
  if (asksFirst(key, value)) {
    if (key === 'scene.background') return run('scene.choose');
    if (!(await (key === 'image.upscaler' ? installDlss5() : installVfg()))) return undefined;
  }
  return setSetting(key, value);
}

/** The lines under the settings, by key. fps: of the usual profile. */
export function smoothnessExtras({ settings, system, app, fps }) {
  const gen = {
    value: settings['image.frameGen'],
    refreshHz: system.display ? system.display.refreshHz : 0,
    fps,
    priority: settings['image.frameGenPriority'],
    cadence: settings['image.frameGenCadence'] !== false,
  };
  const able = !!(system.gpu && system.gpu.vfg);
  const engineShown = isOn(gen.value) && able;
  const engine = vfgInfo({
    engine: isOn(gen.value) ? settings['image.frameGenEngine'] : 'distalink',
    able,
    vfg: app && app.vfg,
    install: installVfg,
    cancel: () => run('vfg.cancel').then(() => resetSetting('image.frameGenEngine')),
    remove: removeVfg,
  });
  const main = frameGenInfo(gen);
  return {
    // (with generation off, or on a card that cannot run NVIDIA's engine, the engine's own line
    // is not shown: NVIDIA's files, if there are any, are told of here, and can be deleted)
    'image.frameGen': !engineShown && engine ? { ...main, text: `${main.text} ${engine.text}`.trim(), actions: engine.actions } : main,
    'image.frameGenPriority': priorityInfo(gen),
    'image.frameGenEngine': engine,
  };
}
