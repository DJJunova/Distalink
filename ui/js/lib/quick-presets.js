// "Réglages express": one press for a whole set of settings about the picture and its motion.
// Nothing is remembered of the choice: the one in use is the one whose values are all in
// place, and none is once any of them is changed.
import { getItem, missingCapability, capabilityPending } from './schema.js';
import { setSetting } from './actions.js';

const COMMON = { 'display.direct': true, 'display.vsync': true, 'image.frameGenBridge': true, 'image.frameGenCadence': true, 'image.frameGenAdapt': true };

export const QUICK_PRESETS = [
  {
    id: 'latency',
    values: { ...COMMON, 'image.upscaler': 'auto', 'image.frameGen': 'off', 'display.smoothness': 'latency', 'display.reflex': true },
  },
  {
    id: 'balanced',
    values: { ...COMMON, 'image.upscaler': 'auto', 'image.frameGen': 'off', 'display.smoothness': 'auto', 'display.reflex': false },
  },
  {
    id: 'smooth',
    values: { ...COMMON, 'image.upscaler': 'auto', 'image.frameGen': 'auto', 'image.frameGenPriority': 'balanced', 'display.smoothness': 'auto', 'display.reflex': false },
  },
  {
    id: 'quality',
    values: { ...COMMON, 'image.upscaler': 'vsr_sdk', 'image.vsrQuality': 4, 'image.frameGen': 'auto', 'image.frameGenPriority': 'quality', 'display.smoothness': 'auto', 'display.reflex': false },
  },
];

/** Missing for good: what is still being looked for (the first seconds of this page) counts as there. */
function lacks(system, needs) {
  const path = missingCapability(system, needs);
  return !!path && !capabilityPending(system, path);
}

/** What a preset sets on this PC: a setting its hardware does not have is left alone, a choice it cannot make becomes the default one. */
function entries(preset, system) {
  const out = [];
  for (const [key, value] of Object.entries(preset.values)) {
    const item = getItem(key);
    if (!item || lacks(system, item.needs)) continue;
    const option = item.options && item.options.find((o) => o.value === value);
    out.push([key, option && lacks(system, option.needs) ? item.default : value]);
  }
  return out;
}

/** The preset whose values are all in place, or ''. */
export function currentPreset(settings, system) {
  const found = QUICK_PRESETS.find((p) => entries(p, system).every(([key, value]) => settings[key] === value));
  return found ? found.id : '';
}

export function applyPreset(id, settings, system) {
  const preset = QUICK_PRESETS.find((p) => p.id === id);
  if (!preset) return;
  for (const [key, value] of entries(preset, system)) if (settings[key] !== value) setSetting(key, value);
}
