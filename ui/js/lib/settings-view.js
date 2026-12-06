// The settings come in two views. The simple one, the default, shows a handful of settings in
// plain words; the complete one adds everything the schema marks "advanced" (an item, a whole
// group, or an option of a choice). The view is a preference of the interface: it changes
// what is shown, never a value.
import { usePref, setPref, getPref } from './prefs.js';
import { missingCapability, capabilityPending, optionBlock, unmetRequires } from './schema.js';

export const ADVANCED_KEY = 'settings.advanced';

/** Hook: true when the advanced settings are shown. */
export const useAdvanced = () => usePref(ADVANCED_KEY, false) === true;
export const isAdvancedOn = () => getPref(ADVANCED_KEY, false) === true;
export const setAdvanced = (on) => setPref(ADVANCED_KEY, on === true);

/** An item the simple view leaves out: marked so itself, or part of a group that is. */
export const isAdvancedItem = (item, group) => item.advanced === true || (!!group && group.advanced === true);

/**
 * What a list of groups shows in a view.
 *
 * @param groups  schema groups (possibly reduced to some of their items)
 * @param view    { advanced: boolean, reveal?: string, getValue?: (key) => value }
 *                reveal: the key of one setting to show whatever the view (a link led to it);
 *                getValue: lets the simple view leave out a setting that only matters with
 *                another one's value (the aim sensitivity while the mouse does not aim).
 * @returns {{ groups: object[], hidden: number }} the groups that still hold something, each
 *          with only what is shown, and the number of advanced settings left out.
 */
export function viewGroups(groups, view) {
  const { advanced = false, reveal = null, getValue = null, system = null } = view || {};
  const out = [];
  let hidden = 0;
  for (const group of groups) {
    const items = [];
    for (const item of group.items) {
      if (item.key === reveal) {
        items.push(item);
      } else if (item.status === 'soon' || (system && missingCapability(system, item.needs)) || unmetRequires(item.requires, getValue).length) {
        continue;
      } else if (!advanced && isAdvancedItem(item, group)) {
        hidden++;
      } else {
        items.push(item);
      }
    }
    if (items.length) out.push(items.length === group.items.length ? group : { ...group, items });
  }
  return { groups: out, hidden };
}

/** An option only held back because its technology has not been looked for yet on this PC (it may well be there). */
export function optionPending(option, system, getValue) {
  return optionBlock(option, system, getValue) === 'needs' && capabilityPending(system, missingCapability(system, option.needs));
}

/**
 * The options of a choice a view shows: all of them, or without the advanced ones (the current
 * value always stays). One that cannot be chosen on this PC is left out, except while its
 * technology is still to be looked for.
 */
export function viewOptions(item, value, advanced, system, getValue) {
  const options = item.options || [];
  const open = (o) => !optionBlock(o, system, getValue) || optionPending(o, system, getValue);
  return options.filter((o) => o.value === value || ((advanced || !o.advanced) && open(o)));
}
