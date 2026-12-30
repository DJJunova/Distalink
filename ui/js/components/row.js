// One setting of the schema as a row: what it is, what it is for, and its control. Nothing here
// is about a setting in particular: everything comes from the schema.
import { html, cx, useState, useEffect, useRef, useUid } from '../lib/preact.js';
import { t, pick } from '../lib/i18n.js';
import { getItem, getSections, itemState, optionBlock, missingCapability, capabilityPending, unmetRequires, formatValue, describeRequires } from '../lib/schema.js';
import { comboFromEvent, isUsableCombo, sameCombo, splitCombo } from '../lib/hotkeys.js';
import { run, resetSetting } from '../lib/actions.js';
import { changeSetting, asksFirst } from '../lib/smoothness.js';
import { fmtNumber } from '../lib/format.js';
import { useStep } from '../lib/nav.js';
import { onAskedAgain } from '../lib/router.js';
import { useApp, getState } from '../store.js';
import { Badge, Button, IconButton, Kbd } from './ui.js';
import { Icon } from './icon.js';
import { Switch, Slider, Segmented, TextField } from './form.js';
import { Select } from './popover.js';
import { KeymapEditor, PadmapEditor } from './input-maps.js';

const decimalsOf = (step) => {
  const s = String(step == null ? 1 : step);
  const i = s.indexOf('.');
  return i === -1 ? 0 : s.length - i - 1;
};

export function snap(item, v) {
  const n = Number(Number(v).toFixed(decimalsOf(item.step)));
  // 0 is a choice of its own ("automatic"): the values start again at `minNonZero`.
  return item.minNonZero && n > 0 && n < item.minNonZero ? item.minNonZero : n;
}

function capabilityName(path) {
  const key = `cap.${path}`;
  const label = t(key);
  return label === key ? path : label;
}

// ------------------------------------------------------------------ one choice among several
/**
 * The value, the ones before and after it one press away, and all of them behind it.
 * listed: only from the list (a choice that has consequences is not made in passing; an option
 * that opens something, "asks", is passed over).
 */
export function Pick({ value, options, onChange, disabled = false, label, labelledBy, id, listed = false, place }) {
  const ref = useRef(null);
  const open = options.filter((o) => (!o.disabled && !o.asks) || o.value === value);
  const step = (dir) => {
    if (disabled || open.length < 2) return;
    const at = open.findIndex((o) => o.value === value);
    onChange(open[(at + dir + open.length) % open.length].value);
  };
  useStep(ref, step, !listed);
  const arrow = (dir) => listed ? null : html`<button type="button" class="pick-step" tabindex="-1" data-skip disabled=${disabled || open.length < 2} aria-label=${t(dir < 0 ? 'set.previous' : 'set.next')} onClick=${() => step(dir)}><${Icon} name=${dir < 0 ? 'chevron-left' : 'chevron-right'} size=${21} strokeWidth=${2.4} /></button>`;
  return html`<div class="pick" ref=${ref}>
    ${arrow(-1)}
    <${Select} id=${id} value=${value} options=${options} disabled=${disabled} onChange=${onChange} label=${label} labelledBy=${labelledBy} place=${place} bare />
    ${arrow(1)}
  </div>`;
}

/** The options of a choice as the controls take them: what this PC lacks is left out, except the value in place. */
export function choices(item, value, system, getValue) {
  const held = (o) => optionBlock(o, system, getValue) === 'needs' && capabilityPending(system, missingCapability(system, o.needs));
  return item.options.filter((o) => o.value === value || !optionBlock(o, system, getValue) || held(o)).map((o) => {
    const block = optionBlock(o, system, getValue);
    const missing = block === 'needs' ? missingCapability(system, o.needs) : null;
    const pending = capabilityPending(system, missing);
    return {
      value: o.value,
      label: pick(o.label),
      disabled: block !== null && !pending && o.value !== value,
      asks: asksFirst(item.key, o.value),
      badge: block === 'needs' && !pending ? t('settings.unavailable') : block === 'requires' ? t('settings.taken') : o.experimental ? t('common.experimental') : null,
      badgeTone: o.experimental && !block ? 'warn' : null,
      title: block === 'needs' && !pending ? t('settings.needs', { cap: capabilityName(missing) }) : block === 'requires' ? describeRequires(unmetRequires(o.requires, getValue)) : null,
    };
  });
}

// ------------------------------------------------------------------ a shortcut of the keyboard
function HotkeyRecorder({ value, onChange, disabled, labelledBy, conflicts }) {
  const [recording, setRecording] = useState(false);
  const [problem, setProblem] = useState('');
  const ref = useRef(null);
  useEffect(() => {
    if (!recording) return undefined;
    const onKey = (e) => {
      e.preventDefault();
      e.stopPropagation();
      if (e.key === 'Escape') {
        setRecording(false);
        setProblem('');
        return;
      }
      const combo = comboFromEvent(e);
      if (!combo) return;
      if (!isUsableCombo(combo)) {
        setProblem(t('settings.hotkey.needModifier'));
        return;
      }
      const clash = conflicts ? conflicts(combo) : null;
      if (clash) {
        setProblem(t('settings.hotkey.conflict', { other: clash }));
        return;
      }
      setProblem('');
      setRecording(false);
      if (!sameCombo(combo, value)) onChange(combo);
    };
    const onBlur = () => setRecording(false);
    window.addEventListener('keydown', onKey, true);
    const el = ref.current;
    if (el) el.addEventListener('blur', onBlur);
    return () => {
      window.removeEventListener('keydown', onKey, true);
      if (el) el.removeEventListener('blur', onBlur);
    };
  }, [recording, value]);
  return html`<div class="hotkey">
    <button
      ref=${ref}
      type="button"
      class="btn hotkey-btn"
      disabled=${disabled}
      aria-labelledby=${labelledBy}
      aria-pressed=${recording ? 'true' : 'false'}
      onClick=${() => {
        setProblem('');
        setRecording(!recording);
      }}
    >${recording ? t('settings.hotkey.recording') : value ? html`<${Kbd} combo=${value} />` : t('settings.hotkeyNone')}</button>
    ${recording ? html`<span class="small muted">${t('settings.hotkey.hint')}</span>` : null}
    ${problem ? html`<span class="field-error" role="alert">${problem}</span>` : null}
  </div>`;
}

/** Label of the shortcut made of this key alone (F11, Home...), or null: such a key cannot also play. */
function singleKeyHotkey(code, getValue) {
  for (const section of getSections()) {
    for (const group of section.groups) {
      for (const other of group.items) {
        if (other.type !== 'hotkey') continue;
        const combo = getValue(other.key);
        if (typeof combo === 'string' && combo && !combo.includes('+') && combo.toLowerCase() === code.toLowerCase()) return pick(other.label);
      }
    }
  }
  return null;
}

/**
 * Returns the label of another shortcut already using `combo`, or null. A key alone (F5,
 * Home...) cannot also play: the shortcut would take it from the game, so a key of the game
 * ("keyboard.bindings") counts too, as the key editor does the other way round.
 */
function hotkeyConflict(combo, ownKey, getValue) {
  for (const section of getSections()) {
    for (const group of section.groups) {
      for (const other of group.items) {
        if (other.type === 'hotkey' && other.key !== ownKey && sameCombo(getValue(other.key), combo)) return pick(other.label);
      }
    }
  }
  const keys = getItem('keyboard.bindings');
  const bindings = getValue('keyboard.bindings');
  if (keys && bindings && typeof bindings === 'object' && splitCombo(combo).length === 1) {
    for (const action of Object.keys(bindings)) {
      const code = bindings[action];
      if (typeof code === 'string' && code && code.toLowerCase() === combo.toLowerCase()) return `${pick(keys.label)} · ${t(`bind.${action}`)}`;
    }
  }
  return null;
}

// ------------------------------------------------------------------ a number to type
/** A bitrate is typed in Mb/s; an empty field is the item's "zero" choice (Automatic). */
function NumberEntry({ item, shown, disabled, labelledBy, onCommit }) {
  const scale = item.unit === 'kb/s' ? 1000 : 1;
  const unit = item.unit === 'kb/s' ? t('unit.mbps') : item.unit || '';
  const [text, setText] = useState(null); // null: not being typed in
  const display = () => {
    if (typeof shown !== 'number' || (shown === 0 && item.zeroLabel)) return '';
    const v = shown / scale;
    return fmtNumber(v, Number.isInteger(v) ? 0 : decimalsOf(item.step / scale));
  };
  const commit = () => {
    if (text === null) return;
    const raw = text.trim().replace(/\s+/g, '').replace(',', '.');
    setText(null);
    if (raw === '') {
      if (item.zeroLabel && item.min <= 0) onCommit(0);
      return;
    }
    const n = Number(raw);
    if (!Number.isFinite(n)) return;
    let stepped = Math.round((n * scale) / item.step) * item.step;
    // Something above zero was typed: it is not the "zero" choice, however small.
    if (n > 0 && stepped <= 0) stepped = item.step;
    onCommit(snap(item, Math.min(item.max, Math.max(item.min, stepped))));
  };
  return html`<span class="set-entry">
    <input
      class="input set-entry-input tnum"
      type="text"
      inputmode="decimal"
      autocomplete="off"
      spellcheck=${false}
      maxlength="8"
      value=${text === null ? display() : text}
      placeholder=${item.zeroLabel ? pick(item.zeroLabel) : ''}
      disabled=${disabled}
      aria-labelledby=${labelledBy}
      onFocus=${(e) => e.target.select()}
      onInput=${(e) => setText(e.target.value)}
      onBlur=${commit}
      onKeyDown=${(e) => {
        if (e.key === 'Enter') {
          e.preventDefault();
          commit();
        } else if (e.key === 'Escape' && text !== null) {
          e.preventDefault();
          e.stopPropagation();
          setText(null);
        }
      }}
    />
    ${unit ? html`<span class="set-entry-unit" style=${text === null && display() === '' ? 'visibility:hidden' : null}>${unit}</span>` : null}
  </span>`;
}

/** A number with its slider: a live one follows the gesture, the others wait for its end. */
export function NumberRow({ item, value, onChange, disabled = false, labelledBy, id, children }) {
  const [preview, setPreview] = useState(null);
  const lastSent = useRef(0);
  const lastInput = useRef(0);
  useEffect(() => {
    // (a live value echoed during the gesture does not pull the figure back)
    if (Date.now() - lastInput.current >= 400) setPreview(null);
  }, [value]);
  const shown = preview === null ? value : preview;
  const slider = html`<${Slider}
    id=${id}
    value=${typeof value === 'number' ? value : item.default}
    min=${item.min}
    max=${item.max}
    step=${item.step}
    disabled=${disabled}
    labelledBy=${labelledBy}
    valueText=${(v) => formatValue(item, snap(item, v))}
    onInput=${(v) => {
      const clean = snap(item, v);
      lastInput.current = Date.now();
      setPreview(clean);
      if (item.live && Date.now() - lastSent.current > 90) {
        lastSent.current = Date.now();
        onChange(clean);
      }
    }}
    onCommit=${(v) => {
      const clean = snap(item, v);
      if (clean !== value) onChange(clean);
    }}
  />`;
  const commit = (clean) => {
    setPreview(clean);
    if (clean !== value) onChange(clean);
  };
  return children({ slider, shown, text: formatValue(item, shown), commit });
}

/** Same value, also for the settings whose value is a small object (key and button maps). */
function sameValue(a, b) {
  if (a === b) return true;
  if (!a || !b || typeof a !== 'object' || typeof b !== 'object') return false;
  const keys = Object.keys(a);
  return keys.length === Object.keys(b).length && keys.every((k) => a[k] === b[k]);
}

// ------------------------------------------------------------------ the control of a setting
/**
 * What a setting is changed with. under: it takes a width of its own beside the name.
 * room: how much text a row of choices side by side can hold (letters, three more for each choice).
 */
function controlOf({ item, value, onChange, system, getValue, disabled, id, labelId, number, room = 30 }) {
  if (item.type === 'bool') return { control: html`<${Switch} id=${id} checked=${value === true} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} />` };
  if (item.type === 'enum') {
    const options = choices(item, value, system, getValue);
    const letters = options.reduce((a, o) => a + o.label.length + 3, 0);
    if (options.length <= 4 && letters <= room) return { control: html`<${Segmented} wide value=${value} options=${options} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} />`, under: true };
    return { control: html`<${Pick} id=${id} value=${value} options=${options} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} />`, under: true };
  }
  if (item.type === 'int' || item.type === 'float') {
    return {
      control: html`<${NumberRow} item=${item} value=${value} onChange=${onChange} disabled=${disabled} labelledBy=${labelId} id=${id}>${(parts) => number({ ...parts, id, labelId, disabled })}<//>`,
      under: true,
    };
  }
  if (item.type === 'device') {
    // Choices come from the host; "" is the system default and is always offered first.
    const list = (system && system.devices && system.devices[item.deviceKind]) || [];
    const options = [{ value: '', label: t('settings.deviceDefault') }, ...list.map((d) => ({ value: d.id, label: d.name }))];
    const missing = !!value && !list.some((d) => d.id === value);
    if (missing) options.push({ value, label: t('settings.deviceMissing'), sub: String(value) });
    return {
      control: html`<${Pick} id=${id} value=${value || ''} options=${options} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} />`,
      note: missing ? t('settings.deviceMissingNote') : !list.length ? t('settings.deviceNone') : '',
      under: true,
    };
  }
  if (item.type === 'path') {
    const browse = async () => {
      const res = await run('app.pickFolder', { title: pick(item.label), initial: value || '', ...(item.file ? { file: item.file } : {}) });
      if (res.ok && res.result && res.result.path) onChange(res.result.path);
    };
    return {
      control: html`<div class="set-path">
        <${TextField} id=${id} value=${value || ''} placeholder=${item.placeholder ? pick(item.placeholder) : ''} disabled=${disabled} labelledBy=${labelId} mono onCommit=${(text) => onChange(text.trim())} />
        <${IconButton} icon="folder" variant="soft" label=${t(item.file ? 'settings.browseFile' : 'settings.browse')} disabled=${disabled} onClick=${browse} />
      </div>`,
      under: true,
    };
  }
  if (item.type === 'hotkey') return { control: html`<${HotkeyRecorder} value=${value} disabled=${disabled} labelledBy=${labelId} onChange=${onChange} conflicts=${(combo) => hotkeyConflict(combo, item.key, getValue)} />` };
  if (item.type === 'profile') return { control: html`<${ProfilePick} value=${value || ''} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} required=${item.required === true} />`, under: true };
  if (item.type === 'keymap') return { control: html`<${KeymapEditor} item=${item} value=${value} disabled=${disabled} labelledBy=${labelId} onChange=${onChange} hotkeyOf=${(code) => singleKeyHotkey(code, getValue)} />`, whole: true };
  if (item.type === 'padmap') return { control: html`<${PadmapEditor} item=${item} value=${value} disabled=${disabled} labelledBy=${labelId} onChange=${onChange} />`, whole: true };
  return { control: null };
}

/** Puts forward what a link or a search led to. */
export function useFound(ref, found) {
  const [times, asked] = useState(0);
  useEffect(() => (found ? onAskedAgain(() => asked((n) => n + 1)) : undefined), [found]);
  useEffect(() => {
    if (!found || !ref.current) return undefined;
    // (one frame later: the panel puts itself back at its top when it changes)
    const frame = requestAnimationFrame(() => {
      const box = ref.current;
      if (!box) return;
      box.scrollIntoView({ block: box.offsetHeight > window.innerHeight * 0.6 ? 'start' : 'center' });
      const control = [...box.querySelectorAll('button, input')].find((el) => !el.closest('[data-skip]') && el.tabIndex >= 0);
      if (control) control.focus({ preventScroll: true });
    });
    return () => cancelAnimationFrame(frame);
  }, [found, times]);
}

function ResetButton({ item, value, onReset }) {
  if (!onReset || sameValue(value, item.default)) return null;
  let text = formatValue(item, item.default);
  if (item.type === 'profile' && item.default) {
    const named = (getState().profiles || []).find((p) => p.id === item.default);
    if (named) text = named.name;
  }
  return html`<${IconButton} icon="reset" class="r-reset" data-skip label=${t('settings.resetTo', { value: text })} onClick=${onReset} />`;
}

/** Why it cannot be changed here, in words. (Nothing for the second or two the graphics card is
 *  being asked: a line that comes and goes would move the page under the user's hand.) */
function reasons(state, system) {
  if (state.needsMissing) return capabilityPending(system, state.needsMissing) ? [] : [t('settings.needs', { cap: capabilityName(state.needsMissing) })];
  return state.unmet.length ? [describeRequires(state.unmet)] : [];
}

const Actions = ({ list }) => html`<span class="row row--wrap row--tight">${list.map((a) => html`<${Button} key=${a.label} size="sm" onClick=${a.run}>${a.label}<//>`)}</span>`;

// ------------------------------------------------------------------ the row
/**
 * @param item       schema item
 * @param value      its value
 * @param onChange   (value) => void   asks for a change
 * @param onReset    () => void        back to the default (left out: no way back is offered)
 * @param getValue   (key) => value of another setting (for `requires`, shortcut conflicts)
 * @param found      it is what a link or a search led to: in view, and put forward
 * @param info       { text, tone, actions?: [{ label, run }], instead? }: a line worked out for it;
 *                   instead: in place of the explanation of the schema
 * @param roomy      its choices need more room than its name
 */
export function SettingRow({ item, value, onChange, onReset, system, getValue, found = false, info = null, roomy = false }) {
  const id = useUid('set');
  const labelId = `${id}-l`;
  const ref = useRef(null);
  useFound(ref, found);
  const state = itemState(item, system, getValue);
  const disabled = !state.editable;
  const { control, under, whole, note } = controlOf({
    item, value, onChange, system, getValue, disabled, id, labelId, room: roomy ? 52 : 30,
    number: ({ slider, shown, text, commit }) => html`${slider}${item.entry
      ? html`<${NumberEntry} item=${item} shown=${shown} disabled=${disabled} labelledBy=${labelId} onCommit=${commit} />`
      : html`<output class="r-value" for=${id}>${text}</output>`}`,
  });
  const notes = reasons(state, system);
  if (note) notes.push(note);
  const help = item.help && !(info && info.instead) ? pick(item.help) : '';
  const Text = item.type === 'bool' ? 'label' : 'div';
  return html`<div ref=${ref} class=${cx('r', under && 'r--under', roomy && 'r--roomy', whole && 'r--whole', found && 'r--found')} data-key=${item.key} data-off=${disabled ? 'true' : null}>
    <${Text} class="r-text" for=${item.type === 'bool' ? id : null}>
      <span class="r-name"><span id=${labelId}>${pick(item.label)}</span>${state.experimental ? html` <${Badge} tone="warn">${t('common.experimental')}<//>` : null}</span>
      ${help ? html`<span class="r-help">${help}</span>` : null}
      ${notes.map((n, i) => html`<span class="r-info r-info--warn" key=${i}>${n}</span>`)}
      ${info && info.text ? html`<span class=${cx(info.instead && info.tone !== 'warn' ? 'r-help' : 'r-info', info.tone === 'warn' && 'r-info--warn')} role="status">${info.text}</span>` : null}
      ${info && info.actions ? html`<span class="r-acts"><${Actions} list=${info.actions} /></span>` : null}
    <//>
    <div class="r-ctl">${control}${disabled ? null : html`<${ResetButton} item=${item} value=${value} onReset=${onReset} />`}</div>
  </div>`;
}

// ------------------------------------------------------------------ the block
/**
 * One of the first settings of a panel: its name with what it gives at the end of the line, its
 * control over the whole width, what it means under it. For the settings of the application.
 */
export function SettingBlock({ name, end = null, text = '', info = null, focus = null, label = null }) {
  const [value, system, settings] = useApp((s) => [s.settings[name], s.system, s.settings]);
  const id = useUid('set');
  const labelId = `${id}-l`;
  const ref = useRef(null);
  const found = focus === name;
  useFound(ref, found);
  const [typed, setTyped] = useState('');
  const getValue = (key) => settings[key];
  const item = getItem(name);
  if (!item || (!found && !relevant(item, system, getValue))) return null;
  const state = itemState(item, system, getValue);
  const disabled = !state.editable;
  const { control } = controlOf({
    room: 64, item, value, onChange: (v) => changeSetting(name, v), system, getValue, disabled, id, labelId,
    number: ({ slider, text: shown }) => html`<${Told} text=${shown} tell=${setTyped} />${slider}`,
  });
  const said = (info && info.text) || text;
  return html`<section class=${cx('g', found && 'g--found')} ref=${ref} data-key=${name}>
    <div class="g-head"><span id=${labelId}>${label || pick(item.label)}</span><em>${end || typed}${disabled ? null : html`<${ResetButton} item=${item} value=${value} onReset=${() => resetSetting(name)} />`}</em></div>
    ${control}
    ${reasons(state, system).map((n, i) => html`<p class="g-text g-text--warn" key=${i}>${n}</p>`)}
    ${said ? html`<p class=${cx('g-text', info && info.tone === 'warn' && 'g-text--warn')} role="status">${said}</p>` : null}
    ${info && info.actions ? html`<${Actions} list=${info.actions} />` : null}
  </section>`;
}

/** (the figure of a slider is shown elsewhere than beside it) */
function Told({ text, tell }) {
  useEffect(() => tell(text), [text]);
  return null;
}

/** The profiles. "" stands for "no particular profile", unless there is always one. */
export function ProfilePick({ value, onChange, disabled, labelledBy, label, required = false, none }) {
  const profiles = useApp((s) => s.profiles);
  const list = profiles.map((p) => ({ value: p.id, label: p.name, sub: p.summary, badge: p.experimental ? t('common.experimental') : null, badgeTone: 'warn' }));
  const options = required ? list : [{ value: '', label: none || t('settings.profile.same') }, ...list];
  // A profile deleted since: the host falls back on the usual one, so does what is shown.
  const usual = profiles.find((p) => p.default) || profiles[0];
  const current = profiles.some((p) => p.id === value) ? value : required && usual ? usual.id : '';
  return html`<${Pick} value=${current} options=${options} disabled=${disabled} onChange=${onChange} labelledBy=${labelledBy} label=${label} />`;
}

/** Whether a setting has anything to say on this PC, with the others as they are. */
export function relevant(item, system, getValue) {
  return !!item && item.status !== 'soon' && (!missingCapability(system, item.needs) || capabilityPending(system, missingCapability(system, item.needs))) && !unmetRequires(item.requires, getValue).length;
}

/**
 * Settings of the application as a list of rows, by their keys. What does not matter with the
 * others as they are is left out, except what a link led to. extras: { [key]: info }, roomy: keys.
 */
export function SettingRows({ keys, focus = null, extras = null, before = null, after = null, title = null, roomy = [] }) {
  const [settings, system] = useApp((s) => [s.settings, s.system]);
  const getValue = (key) => settings[key];
  const items = keys.map(getItem).filter((item) => item && (item.key === focus || relevant(item, system, getValue)));
  if (!items.length && !before && !after) return null;
  const rows = html`<div class="rows">
    ${before}
    ${items.map(
      (item) => html`<${SettingRow}
        key=${item.key}
        item=${item}
        value=${settings[item.key]}
        onChange=${(v) => changeSetting(item.key, v)}
        onReset=${() => resetSetting(item.key)}
        system=${system}
        getValue=${getValue}
        found=${focus === item.key}
        info=${extras ? extras[item.key] || null : null}
        roomy=${roomy.includes(item.key)}
      />`,
    )}
    ${after}
  </div>`;
  return title ? html`<section class="g"><h2 class="g-head">${title}</h2>${rows}</section>` : rows;
}
