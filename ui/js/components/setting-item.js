// One schema item rendered as a labelled control. Shared by the settings, the profile editor
// and the screens that hold settings of their own (captures, appearance, about): nothing
// here is specific to a setting, everything comes from the schema.
import { html, cx, useState, useEffect, useRef, useUid } from '../lib/preact.js';
import { t, tn, pick } from '../lib/i18n.js';
import { itemState, optionBlock, missingCapability, capabilityPending, unmetRequires, formatValue, describeRequires, getSections, getItem } from '../lib/schema.js';
import { comboFromEvent, isUsableCombo, sameCombo, splitCombo } from '../lib/hotkeys.js';
import { Badge, Button, IconButton, Kbd } from './ui.js';
import { Icon } from './icon.js';
import { Switch, Slider, Segmented, TextField } from './form.js';
import { Select } from './popover.js';
import { KeymapEditor, PadmapEditor } from './input-maps.js';
import { useApp, getState } from '../store.js';
import { run, setSetting, resetSetting } from '../lib/actions.js';
import { fmtNumber } from '../lib/format.js';
import { viewOptions, viewGroups, useAdvanced, setAdvanced } from '../lib/settings-view.js';

function decimalsOf(step) {
  const s = String(step == null ? 1 : step);
  const i = s.indexOf('.');
  return i === -1 ? 0 : s.length - i - 1;
}

function snap(item, v) {
  const d = decimalsOf(item.step);
  const n = Number(Number(v).toFixed(d));
  // 0 is a choice of its own ("automatic"): the values start again at `minNonZero`.
  return item.minNonZero && n > 0 && n < item.minNonZero ? item.minNonZero : n;
}

function capabilityName(path) {
  const key = `cap.${path}`;
  const label = t(key);
  return label === key ? path : label;
}

// ------------------------------------------------------------------ hotkey recorder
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
      class=${cx('btn', recording ? 'btn--solid' : 'btn--soft', 'hotkey-btn')}
      disabled=${disabled}
      aria-labelledby=${labelledBy}
      aria-pressed=${recording ? 'true' : 'false'}
      onClick=${() => {
        setProblem('');
        setRecording(!recording);
      }}
    >
      ${recording ? t('settings.hotkey.recording') : value ? html`<${Kbd} combo=${value} />` : t('settings.hotkeyNone')}
    </button>
    ${recording ? html`<span class="small muted">${t('settings.hotkey.hint')}</span>` : null}
    ${problem ? html`<span class="field-error" role="alert">${problem}</span>` : null}
  </div>`;
}

// ------------------------------------------------------------------ stream profile
/**
 * Choice among the stream profiles. "" stands for "no particular profile", unless the
 * setting is `required`: then there is always one (the default profile).
 */
function ProfileSelect({ id, value, onChange, disabled, labelledBy, required = false }) {
  const profiles = useApp((s) => s.profiles);
  const list = profiles.map((p) => ({
    value: p.id,
    label: p.name,
    sub: p.summary,
    badge: p.modified ? t('profiles.modified') : p.experimental ? t('common.experimental') : null,
    badgeTone: p.experimental && !p.modified ? 'warn' : null,
  }));
  const options = required ? list : [{ value: '', label: t('settings.profile.same') }, ...list];
  // A profile deleted since: the host falls back on the usual one, so does the display.
  const usual = profiles.find((p) => p.default) || profiles[0];
  const current = profiles.some((p) => p.id === value) ? value : required && usual ? usual.id : '';
  return html`<${Select} id=${id} value=${current} options=${options} disabled=${disabled} onChange=${onChange} labelledBy=${labelledBy} />`;
}

/**
 * The value of a slider as a field to type in (items with `entry`). A bitrate is typed
 * in Mb/s; an empty field is the item's "zero" choice (Automatic).
 */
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

/** Same value, also for the settings whose value is a small object (key and button maps). */
function sameValue(a, b) {
  if (a === b) return true;
  if (!a || !b || typeof a !== 'object' || typeof b !== 'object') return false;
  const keys = Object.keys(a);
  return keys.length === Object.keys(b).length && keys.every((k) => a[k] === b[k]);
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
export function hotkeyConflict(combo, ownKey, getValue) {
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

// ------------------------------------------------------------------ the item
/**
 * @param item      schema item
 * @param value     current value
 * @param onChange  (value) => void   asks for a change
 * @param onReset   () => void        optional: per-item reset to default
 * @param system    AppState.system (capabilities for `needs`)
 * @param getValue  (key) => value of another setting (for `requires`, shortcut conflicts)
 * @param readOnly  shows the value without allowing changes (built-in profiles)
 * @param showAdvanced  false: the options of a choice marked "advanced" are left out
 *                      (the current value always stays)
 * @param info      { text, tone: 'info' | 'warn', actions?: [{ label, run }] }: a line computed for
 *                  this setting, under its help, and the buttons that go with it
 */
export function SettingItem({ item, value, onChange, onReset, system, getValue, readOnly = false, highlight = false, showAdvanced = true, info = null }) {
  const id = useUid('set');
  const labelId = `${id}-l`;
  const helpId = `${id}-h`;
  const rowRef = useRef(null);
  const [preview, setPreview] = useState(null);
  const lastSent = useRef(0);
  const lastInput = useRef(0);
  const state = itemState(item, system, getValue);
  const disabled = readOnly || !state.editable;
  const isDefault = sameValue(value, item.default);
  const label = pick(item.label);
  const help = item.help ? pick(item.help) : '';

  useEffect(() => {
    // (a live value echoed during the gesture does not pull the figure back)
    if (Date.now() - lastInput.current >= 400) setPreview(null);
  }, [value]);

  useEffect(() => {
    if (!highlight || !rowRef.current) return undefined;
    // One frame later: the shell puts the page back at the top when the route changes,
    // and it does so after this effect.
    const frame = requestAnimationFrame(() => {
      const row = rowRef.current;
      if (!row) return;
      // A tall item (the key and button grids) is shown from its top.
      row.scrollIntoView({ block: row.offsetHeight > window.innerHeight * 0.6 ? 'start' : 'center' });
      const focusable = row.querySelector('button, input, [tabindex]');
      if (focusable) focusable.focus({ preventScroll: true });
    });
    return () => cancelAnimationFrame(frame);
  }, [highlight]);

  let control = null;
  let stacked = false;
  let deviceNote = '';

  if (item.type === 'bool') {
    control = html`<${Switch} id=${id} checked=${value === true} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} describedBy=${help ? helpId : null} />`;
  } else if (item.type === 'enum') {
    const options = viewOptions(item, value, showAdvanced, system, getValue).map((o) => {
      const block = optionBlock(o, system, getValue);
      const missing = block === 'needs' ? missingCapability(system, o.needs) : null;
      const pending = capabilityPending(system, missing);
      return {
        value: o.value,
        label: pick(o.label),
        disabled: block !== null && o.value !== value,
        badge: block === 'soon' ? t('common.soon') : pending ? null : block === 'needs' ? t('settings.unavailable') : block === 'requires' ? t('settings.taken') : o.experimental ? t('common.experimental') : null,
        badgeTone: o.experimental && !block ? 'warn' : null,
        title:
          block === 'needs'
            ? pending ? t('settings.graphicsDetecting') : t('settings.needs', { cap: capabilityName(missing) })
            : block === 'requires'
              ? describeRequires(unmetRequires(o.requires, getValue))
              : block === 'soon'
                ? t('common.soonNotice')
                : null,
      };
    });
    const total = options.reduce((a, o) => a + o.label.length, 0);
    if (options.length <= 4 && total <= 46) {
      control = html`<${Segmented} value=${value} options=${options} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} />`;
      stacked = total > 30;
    } else {
      control = html`<${Select} id=${id} value=${value} options=${options} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} />`;
    }
  } else if (item.type === 'int' || item.type === 'float') {
    const shown = preview === null ? value : preview;
    control = html`<div class="set-slider">
      <${Slider}
        id=${id}
        value=${typeof value === 'number' ? value : item.default}
        min=${item.min}
        max=${item.max}
        step=${item.step}
        disabled=${disabled}
        labelledBy=${labelId}
        valueText=${(v) => formatValue(item, snap(item, v))}
        onInput=${(v) => {
          const clean = snap(item, v);
          lastInput.current = Date.now();
          setPreview(clean);
          // Live settings follow the gesture (throttled); the others wait for the release.
          if (item.live && Date.now() - lastSent.current > 140) {
            lastSent.current = Date.now();
            onChange(clean);
          }
        }}
        onCommit=${(v) => {
          const clean = snap(item, v);
          if (clean !== value) onChange(clean);
        }}
      />
      ${item.entry
        ? html`<${NumberEntry}
            item=${item}
            shown=${shown}
            disabled=${disabled}
            labelledBy=${labelId}
            onCommit=${(clean) => {
              setPreview(clean);
              if (clean !== value) onChange(clean);
            }}
          />`
        : html`<output class="set-value tnum" for=${id}>${formatValue(item, shown)}</output>`}
    </div>`;
    // A wide range to set finely: the slider takes the whole width, under the text.
    stacked = item.entry === true;
  } else if (item.type === 'device') {
    // Choices come from the host; "" is the system default and is always offered first.
    const list = (system && system.devices && system.devices[item.deviceKind]) || [];
    const options = [{ value: '', label: t('settings.deviceDefault') }, ...list.map((d) => ({ value: d.id, label: d.name }))];
    const missing = !!value && !list.some((d) => d.id === value);
    if (missing) options.push({ value, label: t('settings.deviceMissing'), sub: String(value) });
    deviceNote = missing ? t('settings.deviceMissingNote') : !list.length ? t('settings.deviceNone') : '';
    control = html`<${Select} id=${id} value=${value || ''} options=${options} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} />`;
  } else if (item.type === 'path') {
    control = html`<div class="set-path">
      <${TextField}
        id=${id}
        value=${value || ''}
        placeholder=${item.placeholder ? pick(item.placeholder) : ''}
        disabled=${disabled}
        labelledBy=${labelId}
        mono
        onCommit=${(text) => onChange(text.trim())}
      />
      <${IconButton}
        icon="search"
        variant="soft"
        label=${t(item.file ? 'settings.browseFile' : 'settings.browse')}
        disabled=${disabled}
        onClick=${async () => {
          const res = await run('app.pickFolder', { title: pick(item.label), initial: value || '', ...(item.file ? { file: item.file } : {}) });
          if (res.ok && res.result && res.result.path) onChange(res.result.path);
        }}
      />
    </div>`;
    stacked = true;
  } else if (item.type === 'hotkey') {
    control = html`<${HotkeyRecorder}
      value=${value}
      disabled=${disabled}
      labelledBy=${labelId}
      onChange=${onChange}
      conflicts=${(combo) => hotkeyConflict(combo, item.key, getValue)}
    />`;
  } else if (item.type === 'profile') {
    control = html`<${ProfileSelect} id=${id} value=${value || ''} disabled=${disabled} onChange=${onChange} labelledBy=${labelId} required=${item.required === true} />`;
  } else if (item.type === 'keymap') {
    control = html`<${KeymapEditor}
      item=${item}
      value=${value}
      disabled=${disabled}
      labelledBy=${labelId}
      onChange=${onChange}
      hotkeyOf=${(code) => singleKeyHotkey(code, getValue)}
    />`;
    stacked = true;
  } else if (item.type === 'padmap') {
    control = html`<${PadmapEditor} item=${item} value=${value} disabled=${disabled} labelledBy=${labelId} onChange=${onChange} />`;
    stacked = true;
  }

  // What the reset button goes back to: a profile is named, not shown by its identifier.
  let defaultText = formatValue(item, item.default);
  if (item.type === 'profile' && item.default) {
    const named = (getState().profiles || []).find((p) => p.id === item.default);
    if (named) defaultText = named.name;
  }

  const notes = [];
  if (!state.soon && state.needsMissing) notes.push(capabilityPending(system, state.needsMissing)
    ? t('settings.graphicsDetecting') : t('settings.needs', { cap: capabilityName(state.needsMissing) }));
  if (!state.soon && !state.needsMissing && state.unmet.length) notes.push(describeRequires(state.unmet));
  if (deviceNote && !state.soon) notes.push(deviceNote);

  const TextTag = item.type === 'bool' ? 'label' : 'div';
  return html`<div
    ref=${rowRef}
    class=${cx('set-row', stacked && 'set-row--stacked', highlight && 'set-row--highlight')}
    data-key=${item.key}
    data-off=${!state.editable ? 'true' : null}
  >
    <${TextTag} class="set-text" for=${item.type === 'bool' ? id : null}>
      <span class="set-label">
        <span id=${labelId}>${label}</span>
        ${state.soon ? html`<${Badge} title=${t('common.soonNotice')}>${t('common.soon')}<//>` : null}
        ${state.experimental ? html`<${Badge} tone="warn">${t('common.experimental')}<//>` : null}
      </span>
      ${help ? html`<span class="set-help pretty" id=${helpId}>${help}</span>` : null}
      ${info && info.text ? html`<span class=${cx('set-info', info.tone === 'warn' && 'set-info--warn')} role="status">${info.text}</span>` : null}
      ${info && info.actions && !readOnly
        ? html`<span class="row row--wrap row--tight">${info.actions.map((a) => html`<${Button} key=${a.label} onClick=${a.run}>${a.label}<//>`)}</span>`
        : null}
      ${notes.map((n, i) => html`<span class="set-note" key=${i}>${n}</span>`)}
    <//>
    <div class="set-ctl">
      ${control}
      ${onReset && !isDefault && !readOnly && state.editable
        ? html`<${IconButton}
            icon="reset"
            class="set-reset"
            label=${t('settings.resetTo', { value: defaultText })}
            onClick=${onReset}
          />`
        : null}
    </div>
  </div>`;
}

/**
 * A group of items as a tile, with the group label as heading.
 * showAdvanced: see SettingItem. extras: { [key]: info } lines computed for some settings.
 */
export function SettingsGroup({ group, values, onChange, onReset, system, getValue, readOnly, focusKey, children, footer, showAdvanced = true, extras = null }) {
  return html`<section class="tile set-group" aria-label=${pick(group.label)}>
    <h3 class="label set-group-title">${pick(group.label)}</h3>
    ${group.description ? html`<p class="muted pretty set-group-note">${pick(group.description)}</p>` : null}
    ${children}
    <div class="set-list">
      ${group.items.map(
        (item) => html`<${SettingItem}
          key=${item.key}
          item=${item}
          value=${values[item.key] !== undefined ? values[item.key] : item.default}
          onChange=${(v) => onChange(item.key, v)}
          onReset=${onReset ? () => onReset(item.key) : null}
          system=${system}
          getValue=${getValue}
          readOnly=${readOnly}
          highlight=${focusKey === item.key}
          showAdvanced=${showAdvanced || focusKey === item.key}
          info=${extras ? extras[item.key] || null : null}
        />`,
      )}
      ${footer || null}
    </div>
  </section>`;
}

/** "12 réglages avancés masqués · Afficher": what the simple view leaves out of a page. */
export function HiddenSettings({ count }) {
  if (!count) return null;
  return html`<p class="set-more" role="note">
    <${Icon} name="settings" size=${16} />
    <span>${tn('settings.hidden', count)}</span>
    <button type="button" class="link link--inline" onClick=${() => setAdvanced(true)}>${t('settings.hidden.show')}</button>
  </p>`;
}

/** The switch between the two views, as a labelled control for a page header. */
export function AdvancedSwitch() {
  const advanced = useAdvanced();
  return html`<label class="set-advanced" title=${t('settings.advanced.help')}>
    <${Switch} checked=${advanced} onChange=${(on) => setAdvanced(on)} label=${t('settings.advanced')} />
    <span>${t('settings.advanced')}</span>
  </label>`;
}

/**
 * The groups of a schema section that a screen of its own shows (the schema gives the section
 * a `page`), in the view of the settings: global values, saved as soon as they change.
 * groupIds: only these groups. intros / footers: { [groupId]: element } shown before the
 * settings of a group, or at its end.
 */
export function PageSettings({ sectionId, focusKey = null, groupIds = null, intros = null, footers = null }) {
  const [settings, system] = useApp((s) => [s.settings, s.system]);
  const advanced = useAdvanced();
  const section = getSections().find((s) => s.id === sectionId);
  if (!section) return null;
  const getValue = (key) => settings[key];
  const groups = groupIds ? section.groups.filter((g) => groupIds.includes(g.id)) : section.groups;
  const view = viewGroups(groups, { advanced, reveal: focusKey, getValue, system });
  return html`${view.groups.map(
      (g) => html`<${SettingsGroup}
        key=${g.id}
        group=${g}
        values=${settings}
        onChange=${(key, value) => setSetting(key, value)}
        onReset=${(key) => resetSetting(key)}
        system=${system}
        getValue=${getValue}
        focusKey=${focusKey}
        showAdvanced=${advanced}
        footer=${footers ? footers[g.id] || null : null}
      >${intros ? intros[g.id] || null : null}<//>`,
    )}
    <${HiddenSettings} count=${view.hidden} />`;
}
